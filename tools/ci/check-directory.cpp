// SPDX-License-Identifier: GPL-3.0-or-later
// Feed constructed directory records through the exact PS5 parser used by
// Eden, the launcher and the save lister. No console syscall is needed.
#define PE_RUNTIME_NATIVE_FS_TEST 1
#include "native_directory.h"
#include "prosperoeden/pe/ui/runtime_filesystem.hpp"
#include "storage_io.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace {
std::vector<std::string> reads;
std::size_t next = 0;

std::string Record(const std::string& name, unsigned char type) {
    constexpr auto at = offsetof(dirent, d_name);
    const auto length = static_cast<std::uint16_t>(at + name.size() + 1);
    std::string record(length, '\0');
    std::memcpy(record.data() + offsetof(dirent, d_reclen), &length, sizeof(length));
    record[offsetof(dirent, d_type)] = static_cast<char>(type);
    record.replace(at, name.size(), name);
    return record;
}
} // namespace

extern "C" int sceKernelGetdents(int, char* buffer, int capacity) {
    if (next == reads.size()) return 0;
    const auto& bytes = reads[next++];
    if (bytes.empty()) return -1;
    if (bytes.size() <= static_cast<std::size_t>(capacity)) std::memcpy(buffer, bytes.data(), bytes.size());
    return static_cast<int>(bytes.size());
}

void CheckDirectory() {
    const std::string path = "entries";
    pe::ui::runtime_fs::directories(path + "/a");
    pe::ui::runtime_fs::directories(path + "/b");
    pe::ui::runtime_fs::directories(path + "/b");
    std::filesystem::create_directory_symlink(path, "linked-entries");
    try {
        pe::ui::runtime_fs::directories("linked-entries/state");
        assert(false);
    } catch (const std::exception&) {
        assert(!std::filesystem::exists(path + "/state"));
    }
    std::string data;
    assert(Eden::Storage::Replace(path + "/a/state", std::string(4097, 'x')));
    assert(Eden::Storage::ReadAsset(path + "/a/state", data, 4097) && data.size() == 4097);
    assert(!Eden::Storage::ReadAsset(path + "/a/state", data, 4096) && data.empty());
    const auto first = Record(".", DT_DIR) + Record("..", DT_DIR) + Record("b", DT_DIR);
    reads = {first, Record("a", DT_DIR)};
    std::vector<std::string> names;
    assert(Eden::ListNativeNames(path, &names));
    assert(names == std::vector<std::string>({"b", "a"}));
    next = 0;
    const auto sorted = pe::ui::runtime_fs::entries(path);
    assert(sorted == std::vector<std::string>({"a", "b"}));
    next = 0;
    std::error_code ec;
    const auto entries = Eden::ReadNativeDirectory(path, ec);
    assert(!ec && entries.size() == 2 && entries[0].is_directory());

    auto unterminated = Record("name", DT_REG);
    unterminated.back() = 'x';
    for (const auto& bad : {std::string{}, std::string(65537, 'x'), std::string("short"),
                            std::string(sizeof(dirent), '\0'), Record("a/b", DT_REG),
                            Record("", DT_REG), unterminated, Record("late", DT_DIR).substr(0, offsetof(dirent, d_name) + 1)}) {
        reads = {first, bad};
        next = 0;
        assert(!Eden::ListNativeNames(path, &names) && names.empty());
        next = 0;
        assert(Eden::ReadNativeDirectory(path, ec).empty() && ec);
        next = 0;
        bool failed = false;
        try {
            (void)pe::ui::runtime_fs::entries(path);
        } catch (const std::system_error&) {
            failed = true;
        }
        assert(failed);
    }
}
