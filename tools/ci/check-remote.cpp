// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual list worker and menu snapshots. A local source can
// change its artwork, fail, or hold a request open until the menu closes.
#include "remote/backends.h"
#include "remote/remote.h"
#include "storage_io.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <thread>

namespace Eden::Remote {
namespace {
using namespace std::chrono_literals;
enum class Reply { first, changed, interrupted, failed };
std::atomic<Reply> reply{Reply::first};
std::atomic<bool> waiting{};
std::atomic<int> pictures{};

void Await(const auto& condition) {
    const auto end = std::chrono::steady_clock::now() + 10s;
    while (!condition()) {
        assert(std::chrono::steady_clock::now() < end);
        std::this_thread::sleep_for(1ms);
    }
}

class TestSource final : public Source {
public:
    std::string address() const override { return "local"; }
    bool list(std::vector<SourceGame>* games, std::string*, const Stopped& stopped) override {
        const auto mode = reply.load();
        if (mode == Reply::failed) throw std::runtime_error("test list unavailable");
        if (mode == Reply::interrupted) {
            waiting = true;
            Await(stopped);
            waiting = false;
            return false;
        }
        auto& game = games->emplace_back();
        game.id = "1";
        game.name = mode == Reply::first ? "First" : "Second";
        game.cover = game.name + ".png";
        game.files.push_back({"1", "Sample.nsp", 12, FileKind::game});
        return true;
    }
    bool cover(const std::string& location, std::string* bytes, const Stopped&) override {
        ++pictures;
        *bytes = location;
        return true;
    }
    bool fetch(const SourceFile&, std::uint64_t, Receiver&, std::string*) override {
        assert(false);
        return false;
    }
};

bool WritePicture(const std::string& data, const std::string& path) {
    return Storage::Replace(path, data);
}

bool HasPicture(const std::string& name) {
    const auto catalog = Library();
    const auto* game = catalog->BySource("test", "1").second;
    return game && game->name == name && !game->cover.empty() &&
           Storage::ReadOrEmpty(game->cover) == name + ".png";
}

bool ListDirectory(const std::string& path, std::vector<std::string>* names) {
    assert(!std::filesystem::is_symlink(path));
    for (const auto& entry : std::filesystem::directory_iterator(path))
        names->push_back(entry.path().filename().string());
    return true;
}

void CheckCleanup(const Paths& paths) {
    namespace fs = std::filesystem;
    fs::create_directories(paths.config);
    fs::create_directories(paths.roms + "/Book");
    fs::create_directories(paths.downloads + "/sample/hold");
    fs::create_directories(paths.downloads + "/sample/abandoned");
    fs::create_directory_symlink(fs::absolute(paths.roms), paths.downloads + "/link");
    fs::create_directory_symlink(fs::absolute(paths.roms + "/Book"), paths.downloads + "/sample/link");
    const auto queue = paths.config + "/queue.json";
    const auto keep = paths.roms + "/Book/Book.nsp";
    const auto pending = paths.downloads + "/sample/hold/Game.nsp";
    const auto old = paths.downloads + "/sample/abandoned/Game.xci";
    assert(Storage::Replace(keep, "original") && Storage::Replace(pending, "partial"));
    assert(Storage::Replace(old, "abandoned") && Storage::Replace(old + ".txt", "note"));
    assert(Storage::Replace(queue, "["));
    Start(paths, WritePicture, ListDirectory);
    assert(!Current().configured && Library()->Titles().empty() && !Current().error.empty());
    assert(fs::exists(old) && fs::exists(pending));
    Stop();
    assert(Storage::Replace(queue, R"([{"source":"sample","id":"hold"}])"));
    Start(paths, WritePicture, ListDirectory);
    assert(Current().error.empty() && Downloads().size() == 1);
    assert(!fs::exists(old) && Storage::ReadOrEmpty(old + ".txt") == "note");
    assert(Storage::ReadOrEmpty(pending) == "partial" && Storage::ReadOrEmpty(keep) == "original");
    assert(Cancel("sample", "hold") && Downloads().empty());
    Stop();
}
} // namespace

std::unique_ptr<Source> MakeSource(const std::string& type, const nlohmann::json&, std::string*) {
    assert(type == "test");
    return std::make_unique<TestSource>();
}

void CheckRemote() {
    const Paths paths{"test-net/config", "test-net/covers", "test-net/roms", "test-net/updates", "test-net/stage"};
    CheckCleanup(paths);
    assert(Storage::Replace(paths.config + "/sources.json", R"({"sources":[{"name":"Test","type":"test"}]})"));
    Start(paths, WritePicture, nullptr);
    Await([] { return HasPicture("First"); });
    const auto first = Library();
    assert(first == Library() && pictures == 1);
    assert(std::filesystem::is_regular_file(paths.config + "/test/catalog.json"));
    Refresh();
    Await([] { return !Current().sources.at(0).refreshing; });
    assert(first == Library());
    reply = Reply::failed;
    Refresh();
    Await([] { return !Current().sources.at(0).error.empty(); });
    assert(!Current().sources.at(0).online && first == Library());
    reply = Reply::interrupted;
    Refresh();
    Await([] { return waiting.load(); });
    assert(first == Library());
    Stop();
    assert(!waiting);
    reply = Reply::changed;
    Start(paths, WritePicture, nullptr);
    Await([] { return HasPicture("Second"); });
    assert(pictures == 2 && Current().sources.at(0).online);
    assert(first->BySource("test", "1").second->name == "First");
    Stop();
    std::puts("Remote: snapshots, unchanged lists, refresh failure, cancellation and resume PASS");
}
} // namespace Eden::Remote
