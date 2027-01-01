// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <unordered_map>
#include "dynarmic/native_prefix.h"
#include "jit_list.h"
#include "prosperoeden/version.h"

extern "C" void* eden_static_open(const void* table);
extern "C" void eden_static_close(void* handle);
extern "C" unsigned eden_static_observed(void*, unsigned, unsigned long long*, unsigned);
extern "C" int eden_static_block(void*, unsigned long long, std::vector<unsigned long long>*, EdenNative::Request*);

namespace Eden::StaticCompile {
using Value = JitList::Value;
using Handle = std::unique_ptr<void, decltype(&eden_static_close)>;
constexpr std::size_t limit = EdenNative::candidate_limit;
struct Record {
    Value offset; // ASLR-independent location descriptor including FPCR
    EdenNative::Prefix prefix;
};
static_assert(sizeof(Record) == 112);

struct Image {
    Value program{}, base{}, main{};
    JitList::BuildId build{};
    std::string options;
    std::vector<std::pair<Value, Value>> text;

    bool Executable(Value descriptor) const {
        // Dynarmic packs FPCR bits 19 and 22..26 above the low 56 address bits.
        constexpr Value modes = Value{0x07c80000} << 37;
        if (descriptor & (~(JitList::kAddressMask | modes) | 3)) return false;
        const Value pc = descriptor & JitList::kAddressMask;
        for (auto [start, end] : text)
            if (pc >= start && pc < end) return true;
        return false;
    }
};

inline std::string Header(const Image& image) {
    std::string header = "PEA64-1/";
    header += kAppVersion;
    header.append(reinterpret_cast<const char*>(&image.program), sizeof(image.program));
    header.append(reinterpret_cast<const char*>(image.build.data()), image.build.size());
    const Value size = image.options.size();
    header.append(reinterpret_cast<const char*>(&size), sizeof(size));
    header += image.options;
    return header;
}

inline std::vector<Record> Load(const std::string& path, const std::string& header) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return {};
    struct stat info{};
    if (::fstat(fd, &info) || !S_ISREG(info.st_mode)) {
        ::close(fd);
        return {};
    }
    std::unique_ptr<std::FILE, decltype(&std::fclose)> file(::fdopen(fd, "rb"), std::fclose);
    if (!file) {
        ::close(fd);
        return {};
    }
    std::string saved(header.size(), '\0');
    std::uint32_t count{};
    if (std::fread(saved.data(), 1, saved.size(), file.get()) != saved.size() || saved != header ||
        std::fread(&count, sizeof(count), 1, file.get()) != 1 || !count || count > limit)
        return {};
    std::vector<Record> records(count);
    if (std::fread(records.data(), sizeof(Record), count, file.get()) != count ||
        std::fgetc(file.get()) != EOF || std::ferror(file.get())) return {};
    return records;
}

inline bool Save(const std::string& path, const std::string& header, const std::vector<Record>& records) {
    const auto count = static_cast<std::uint32_t>(records.size());
    return Storage::ReplaceWith(path, [&](std::FILE* file) {
        return std::fwrite(header.data(), 1, header.size(), file) == header.size() &&
               std::fwrite(&count, sizeof(count), 1, file) == 1 &&
               (count == 0 || std::fwrite(records.data(), sizeof(Record), count, file) == count);
    });
}

// All I/O, graph walking and compilation run off the launch thread. Keep the
// handle and buffers on this worker and stop before the application JITs go.
inline void Run(std::stop_token stop, Handle handle, Image image) {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    Performance::RegisterWorker("StaticCompile");
    const auto start = Clock::now();
    const std::string folder = UserDir() + "/cache/jit";
    char name[40];
    std::snprintf(name, sizeof(name), "/%016llX.native", image.program);
    const std::string path = folder + name;
    const auto header = Header(image);
    const auto saved = Load(path, header);
    std::unordered_map<Value, const EdenNative::Prefix*> cached;
    std::unordered_set<Value> seen;
    std::vector<Value> work, edges;
    std::vector<Record> next;
    work.reserve(limit);
    edges.reserve(4);
    const auto enqueue = [&](Value descriptor) {
        if (work.size() < limit && image.Executable(descriptor) && seen.insert(descriptor).second)
            work.push_back(descriptor);
    };
    enqueue(image.base);
    enqueue(image.main);
    for (const auto& record : saved) {
        if ((record.offset & JitList::kAddressMask) >= JitList::kSpan) continue;
        const Value descriptor = JitList::Decode(record.offset, image.base);
        if (!image.Executable(descriptor)) continue;
        cached.emplace(descriptor, &record.prefix);
        enqueue(descriptor);
    }
    const auto persisted_end = work.size();
    unsigned cursor = 0;
    std::size_t compiled = 0, reused = 0, rejected = 0, at = 0;
    bool dirty = saved.size() != cached.size();
    const char* reason = "complete";
    bool writable = true;
    while (at < limit) {
        if (stop.stop_requested()) return;
        if (Clock::now() - start > 3s) {
            reason = "budget";
            break;
        }
        if (at == work.size() || at % 64 == 0) {
            unsigned long long recent[64];
            const unsigned n = eden_static_observed(handle.get(), cursor, recent, 64);
            cursor += n;
            for (unsigned i = 0; i < n; ++i) enqueue(recent[i]);
            if (at == work.size()) {
                if (n) continue;
                if (Clock::now() - start > 1s) break;
                std::this_thread::sleep_for(5ms);
                continue;
            }
        }
        const Value descriptor = work[at];
        EdenNative::Request request;
        if (const auto it = cached.find(descriptor); it != cached.end()) {
            request.prefix = *it->second;
            request.loaded = true;
        }
        edges.clear();
        const int result = eden_static_block(handle.get(), descriptor, &edges, &request);
        if (result == 2) {
            std::this_thread::sleep_for(1ms);
            continue;
        }
        if (result < 0) {
            reason = "reserve";
            break;
        }
        ++at;
        compiled += result == 1;
        if (!request.prepared) {
            if (request.loaded) {
                writable = false;
                reason = "unavailable";
                break;
            }
            for (const Value edge : edges) enqueue(edge);
            continue;
        }
        reused += request.published && request.matched;
        rejected += request.loaded && !request.matched;
        dirty |= request.loaded != request.matched;
        const Value offset = descriptor - image.base;
        if (request.prefix.count && (offset & JitList::kAddressMask) < JitList::kSpan) {
            next.push_back({offset, request.prefix});
            dirty |= !request.loaded;
        }
        for (const Value edge : edges) enqueue(edge);
        if (at % 64 == 0) std::this_thread::sleep_for(1ms);
    }
    if (at == limit) reason = "limit";
    handle.reset();
    bool written = false;
    // A cancelled or partial walk must never evict a previously usable cache.
    if (writable && !stop.stop_requested() && dirty && at >= persisted_end && (!next.empty() || !saved.empty())) {
        (void)mkdir((UserDir() + "/cache").c_str(), 0777);
        (void)mkdir(folder.c_str(), 0777);
        written = Save(path, header, next);
    }
    std::printf("EDEN_STATIC_COMPILE loaded=%zu visited=%zu compiled=%zu reused=%zu rejected=%zu "
                "prefixes=%zu written=%d reason=%s ms=%lld\n",
                saved.size(), at, compiled, reused, rejected, next.size(), written, reason,
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    Clock::now() - start).count()));
}
} // namespace Eden::StaticCompile
