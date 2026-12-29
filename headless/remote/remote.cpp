// SPDX-License-Identifier: GPL-3.0-or-later
// Download sources; see remote.h. Nothing here knows a backend: they are made by MakeSource
// (backends.h) and used through Source (source.h).
#include "remote.h"

#include "backends.h"
#include "download_files.h"
#include "download_queue.h"
#include "storage_io.h"
#include "file_names.h"
#include "ftp.h"
#include "json_fields.h"
#include "stream_check.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/vfs.h>
#else
#include <sys/param.h>
#include <sys/mount.h>
#endif

#include <nlohmann/json.hpp>

namespace Eden::Remote {
namespace {

using Json = nlohmann::json;
using FileNames::Lower;
using Catalog::PathComponent;
using JsonFields::Text;
using Clock = std::chrono::steady_clock;

// A list is read again when the menu opens this long after the last time.
constexpr auto kRefreshAge = std::chrono::minutes(15);
// Room left free on the drive besides a download.
constexpr std::uint64_t kSpare = 256ull << 20;
// A download that goes on fetches its last bytes again: after a power cut, the end of a file may
// not hold what was written there.
constexpr std::uint64_t kRewind = 4u << 20;

using DownloadQueue::Entry;
using GameList = std::vector<Game>;

struct SourceState {
    std::string key;
    std::string name;
    std::string signature;           // its entry in sources.json, to see a change
    std::shared_ptr<Source> source;  // nullptr when the entry is not usable
    std::string error;
    bool refresh_wanted = false;
    bool refreshing = false;
    bool online = false;
    bool listed_once = false;        // its list was read since the app opened
    bool cache_dirty = false;        // list worker retries a failed write at the next refresh
    Clock::time_point listed_at{};
    // Only the list worker publishes replacements. Readers retain their
    // snapshot while copying or indexing the games outside the worker lock.
    std::shared_ptr<const GameList> games = std::make_shared<const GameList>();
};

// A cancelled game's files in .remote-downloads/, to be deleted.
struct Discard {
    std::string source;
    std::string id;
    std::vector<std::string> names;
};

struct Shared {
    std::mutex lock;
    std::condition_variable wake;
    Paths paths;
    CoverWriter writer = nullptr;
    FolderLister lister = nullptr;
    bool configured = false;
    std::string error; // about sources.json
    std::vector<std::shared_ptr<SourceState>> sources;
    DownloadQueue::Entries queue;
    std::string queue_error;
    // Deleted by the download thread without the lock (a file of gigabytes takes a while), and
    // before it begins another download: one of the same game finds nothing of the old one.
    std::vector<Discard> discards;
    FtpServer ftp; // where the downloads are written (sources.json's "ftp_port" and sign-in)
    std::uint64_t serials = 0;
    bool threads = false;
    bool queue_read = false;
    bool queue_saved = false;
    std::uint64_t generation = 1;
    std::mutex catalog_build;
    std::shared_ptr<const Catalog::Index> catalog;
    bool transferring = false; // the download thread is in a transfer
    bool listing = false;      // the list thread is
    bool halt = true;
    // A blocked request can outlive Stop's bounded wait and the next Start.
    std::atomic<std::uint64_t> session{0};
    std::atomic<std::uint64_t> cancel{0};
    std::atomic<std::uint64_t> current{0};
    std::atomic<std::uint64_t> current_done{0};
    std::atomic<std::uint64_t> current_rate{0}; // bytes a second, smoothed; 0 until a second went by
    std::uint64_t transfer_session = 0; // owned by DownloadThread

    bool TransferStopped() const {
        const auto cancelled = cancel.load();
        return session.load() != transfer_session || (cancelled && cancelled == current.load());
    }
};

Shared& State_() {
    static Shared* shared = new Shared; // lives as long as the process: its threads use it
    return *shared;
}

void Log(const std::string& line) { std::fprintf(stderr, "[remote] %s\n", line.c_str()); }

std::int64_t FileSize(const std::string& path) {
    struct stat info {};
    if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) return -1;
    return static_cast<std::int64_t>(info.st_size);
}

// A folder and the ones above it that are missing.
void MakeFolders(const std::string& path) {
    for (std::size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1))
        (void)mkdir(path.substr(0, slash).c_str(), 0777);
    (void)mkdir(path.c_str(), 0777);
}

// Unknown on the console: statfs is only in libkernel_sys, which a title does not import, and
// the SDK's libc.a has it as a raw system call, which ends the process. A full drive still stops
// the download when a write fails, before anything reaches roms/.
bool FreeSpace([[maybe_unused]] const std::string& path, [[maybe_unused]] std::uint64_t* bytes) {
#if defined(__PROSPERO__)
    return false;
#else
    struct statfs info {};
    if (statfs(path.c_str(), &info) != 0) return false;
    *bytes = static_cast<std::uint64_t>(info.f_bavail) * static_cast<std::uint64_t>(info.f_bsize);
    return true;
#endif
}

std::string Size(std::uint64_t bytes) {
    char text[32];
    if (bytes >= (1ull << 30)) std::snprintf(text, sizeof(text), "%.1f GB", static_cast<double>(bytes) / 1073741824.0);
    else std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / 1048576.0);
    return text;
}

std::string CoverPath(const Paths& paths, const Game& game) {
    return paths.covers + "/remote-" + PathComponent(game.source) + "-" + PathComponent(game.id) + ".tga";
}

std::shared_ptr<SourceState> FindSource(const Shared& s, const std::string& key) {
    for (const auto& state : s.sources)
        if (state->key == key) return state;
    return nullptr;
}

const Game* FindGame(const Shared& s, const std::string& source, const std::string& id) {
    if (s.catalog) return s.catalog->BySource(source, id).second;
    if (const auto state = FindSource(s, source))
        for (const Game& game : *state->games)
            if (game.id == id) return &game;
    return nullptr;
}

// ---- the kept lists and queue ----

bool SaveQueue(Shared& s, DownloadQueue::Entries next) {
    if (!s.queue_read) return false;
    if (!DownloadQueue::Commit(s.paths.config + "/queue.json", s.queue, std::move(next))) {
        s.queue_error = "Cannot write queue.json. The download queue is unchanged.";
        Log(s.queue_error);
        return false;
    }
    s.queue_saved = true;
    s.queue_error.clear();
    return true;
}

bool RemoveQueued(Shared& s, std::uint64_t serial) {
    auto next = s.queue;
    std::erase_if(next, [serial](const Entry& entry) { return entry.serial == serial; });
    return SaveQueue(s, std::move(next));
}

// ---- sources.json ----

// The sources of sources.json, keeping those whose entry did not change (with their lists).
void ReadSources(Shared& s) {
    std::vector<std::shared_ptr<SourceState>> sources;
    s.configured = false;
    s.error.clear();
    std::ifstream in(s.paths.config + "/sources.json");
    if (in) {
        const Json json = Json::parse(in, nullptr, false);
        const auto list = json.is_object() ? json.find("sources") : json.end();
        if (!json.is_object() || list == json.end() || !list->is_array()) {
            s.error = "sources.json is not valid: it needs a \"sources\" list";
        } else {
            // The console's FTP server, which writes the downloads (ftp.h).
            s.ftp = FtpServer{};
            const auto port = JsonFields::Number(json, "ftp_port");
            if (port > 0 && port < 65536) s.ftp.port = static_cast<int>(port);
            if (const std::string user = Text(json, "ftp_user"); !user.empty()) s.ftp.user = user;
            if (const std::string password = Text(json, "ftp_password"); !password.empty()) s.ftp.password = password;
            for (const Json& entry : *list) {
                if (!entry.is_object()) continue;
                const std::string type = Lower(Text(entry, "type"));
                std::string name = Text(entry, "name");
                if (name.empty()) name = type.empty() ? "?" : type;
                // Names tell the sources apart in the menu: a second "Home" is "Home (2)".
                const std::string named = name;
                for (int n = 2; std::any_of(sources.begin(), sources.end(), [&](const auto& other) { return other->name == name; }); ++n)
                    name = named + " (" + std::to_string(n) + ")";
                // Its key: from its name, told apart from another one of the same name.
                std::string key = Lower(PathComponent(name));
                for (int n = 2; std::any_of(sources.begin(), sources.end(), [&](const auto& other) { return other->key == key; }); ++n)
                    key = Lower(PathComponent(name)) + "-" + std::to_string(n);
                auto state = std::make_shared<SourceState>();
                state->key = key;
                state->name = name;
                state->signature = std::to_string(std::hash<std::string>{}(entry.dump()));
                if (const auto before = FindSource(s, key); before && before->signature == state->signature) {
                    sources.push_back(before);
                    continue;
                }
                std::string error;
                state->source = MakeSource(type, entry, &error);
                state->error = error;
                auto saved = Catalog::LoadCache(s.paths.config + "/" + key + "/catalog.json", state->signature, key);
                for (auto& game : saved) {
                    auto cover = CoverPath(s.paths, game);
                    if (FileSize(cover) > 0) game.cover = std::move(cover);
                }
                state->games = std::make_shared<const GameList>(std::move(saved));
                if (!state->source) Log("source " + name + ": " + error);
                sources.push_back(std::move(state));
            }
            s.configured = !sources.empty();
        }
    }
    if (sources.size() != s.sources.size() ||
        !std::equal(sources.begin(), sources.end(), s.sources.begin())) {
        ++s.generation;
        s.catalog.reset();
    }
    s.sources = std::move(sources);
}

// ---- downloading ----

// The bytes of a download, to its file in .remote-downloads/ through the console's FTP server
// (ftp.h): the app does not write it itself. Its contents are checked as they go by (StreamCheck).

class FileReceiver final : public Receiver {
  public:
    FileReceiver(FtpUpload& upload, const FtpServer& server, std::string path, std::uint64_t base, std::uint64_t start,
                 StreamCheck& check)
        : upload_(upload), server_(server), path_(std::move(path)), base_(base), start_(start), check_(check) {}

    // The file's size as its source gave it (0: not known): a server that sends more is stopped,
    // rather than left to fill the drive.
    void limit(std::uint64_t size) { limit_ = size; }

    bool begin(bool from_start) override {
        // The whole file, although a part was asked for: it is written again from its start.
        if (from_start && start_ > 0) {
            start_ = 0;
            check_.Restart();
            if (!upload_.Open(server_, path_, 0, &error_)) return false;
        }
        return true;
    }
    bool take(const void* data, std::size_t size) override {
        if (limit_ > 0 && start_ + written_ + size > limit_) {
            error_ = "The server sent more than the file's size";
            return false;
        }
        check_.Feed(start_ + written_, data, size);
        if (!upload_.Send(data, size)) {
            // Its reason, a full drive above all, is on the control connection.
            const std::string reason = upload_.Reason();
            error_ = "The console's FTP server could not write the file" + (reason.empty() ? std::string{} : ": " + reason);
            return false;
        }
        written_ += size;
        State_().current_done.store(base_ + start_ + written_);
        const Clock::time_point now = Clock::now();
        // The speed: measured each second, smoothed so that it does not jump.
        const double seconds = std::chrono::duration<double>(now - sampled_).count();
        if (seconds >= 1.0) {
            const double measured = static_cast<double>(written_ - sampled_bytes_) / seconds;
            const double before = static_cast<double>(State_().current_rate.load());
            State_().current_rate.store(static_cast<std::uint64_t>(before > 0.0 ? before * 0.7 + measured * 0.3 : measured));
            sampled_ = now;
            sampled_bytes_ = written_;
        }
        return true;
    }
    bool stopped() override { return State_().TransferStopped(); }
    // Why the server did not take the file; empty when it did.
    const std::string& error() const { return error_; }

  private:
    FtpUpload& upload_;
    const FtpServer& server_;
    std::string path_;
    std::uint64_t base_;  // the game's bytes before this file
    std::uint64_t start_; // where in the file the transfer began
    StreamCheck& check_;
    std::uint64_t written_ = 0;
    std::uint64_t limit_ = 0;
    std::string error_;
    Clock::time_point sampled_ = Clock::now(); // when the speed was last measured
    std::uint64_t sampled_bytes_ = 0;          // written_ then
};

enum class Outcome { done, stopped, failed };

// The queue entry being downloaded shows the step it is in.
void ShowState(State state) {
    Shared& s = State_();
    const std::lock_guard lock(s.lock);
    for (Entry& entry : s.queue)
        if (entry.serial == s.current.load()) entry.state = state;
}

// A download that goes on from where it was: what its file has before `start`, read from the drive
// for the check of its contents (the queue shows it as verifying meanwhile).
// A read failure must not let the server append data after an unchecked gap.
Outcome FeedFromDrive(StreamCheck& check, const std::string& path, std::uint64_t base, std::uint64_t start) {
    Shared& s = State_();
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return Outcome::failed;
    ShowState(State::verifying);
    std::vector<char> buffer(1u << 20);
    Outcome result = Outcome::done;
    for (std::uint64_t done = 0; done < start;) {
        if (s.TransferStopped()) {
            result = Outcome::stopped;
            break;
        }
        const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), start - done));
        const std::size_t got = std::fread(buffer.data(), 1, want, file);
        if (got == 0) {
            result = Outcome::failed;
            break;
        }
        check.Feed(done, buffer.data(), got);
        done += got;
        s.current_done.store(base + done);
    }
    std::fclose(file);
    ShowState(State::downloading);
    return result;
}

Outcome DownloadPart(Source& source, const Paths& paths, const FtpServer& ftp, const Game& game,
                     const DownloadFiles::File& file, std::uint64_t base, std::string* error) {
    const auto& part = file.source;
    std::error_code ec;
    const auto present = file.InstalledSize(ec);
    if (ec) {
        *error = "Cannot inspect " + part.name;
        return Outcome::failed;
    }
    // A file placed by the player or an earlier download is never overwritten.
    if (present >= 0) {
        if (part.size > 0 && static_cast<std::uint64_t>(present) != part.size)
            Log("download of " + game.name + ": " + part.name + " is on the console with another size; it is kept");
        return Outcome::done;
    }
    const auto& staged = file.staged;
    const auto measured = DownloadFiles::Size(staged, ec);
    const bool too_large = part.size && measured > 0 && static_cast<std::uint64_t>(measured) > part.size;
    if (ec || (too_large && std::remove(staged.c_str()) != 0)) {
        *error = "Cannot prepare " + staged;
        return Outcome::failed;
    }
    const auto existing = measured < 0 || too_large ? 0 : static_cast<std::uint64_t>(measured);
    const std::uint64_t start = existing > kRewind ? existing - kRewind : 0;
    std::uint64_t space = 0;
    if (part.size > 0 && FreeSpace(paths.roms, &space) && space < part.size - start + kSpare) {
        *error = "Not enough free space: " + Size(part.size - start + kSpare) + " needed, " + Size(space) + " free";
        return Outcome::failed;
    }
    // Going on: written over from `start` (the rewound bytes come again), else a new file.
    StreamCheck check(part.name);
    if (start > 0) {
        const auto result = FeedFromDrive(check, staged, base, start);
        if (result == Outcome::failed) *error = "Cannot read the partial download " + part.name;
        if (result != Outcome::done) return result;
    }
    FtpUpload upload;
    if (!upload.Open(ftp, staged, start, error)) return Outcome::failed;
    State_().current_done.store(base + start);
    FileReceiver receiver(upload, ftp, staged, base, start, check);
    receiver.limit(part.size);
    const bool fetched = source.fetch(part, start, receiver, error);
    // Stopped or failed: what the server has of the file stays, to go on from.
    if (receiver.stopped()) return Outcome::stopped;
    if (!receiver.error().empty()) {
        *error = receiver.error();
        return Outcome::failed;
    }
    if (!fetched) return Outcome::failed;
    if (!upload.Finish(error)) return Outcome::failed;
    const std::int64_t have = FileSize(staged);
    if (have <= 0 || (part.size > 0 && static_cast<std::uint64_t>(have) != part.size)) {
        *error = "The download is incomplete (" + Size(static_cast<std::uint64_t>(std::max<std::int64_t>(have, 0))) +
                 " of " + Size(part.size) + ")";
        return Outcome::failed;
    }
    // A damaged file is deleted, so that trying again downloads it again.
    switch (check.Result()) {
    case Verified::damaged:
        (void)std::remove(staged.c_str());
        *error = "The downloaded file " + part.name + " is damaged; trying again downloads it again";
        return Outcome::failed;
    case Verified::intact:
        Log("download of " + game.name + ": " + part.name + " checked (" + std::to_string(check.Contents()) + " contents)");
        break;
    default:
        Log("download of " + game.name + ": " + part.name + " could not be checked");
    }
    return Outcome::done;
}

// A game's folder in .remote-downloads/ with the files named, then the folders above it once
// they are empty.
void RemoveStaged(const Paths& paths, const std::string& source, const std::string& id,
                  const std::vector<std::string>& names) {
    const std::string folder = DownloadFiles::Staging(paths, source, id);
    for (const std::string& name : names) (void)std::remove((folder + "/" + name).c_str());
    (void)rmdir(folder.c_str());
    (void)rmdir((paths.downloads + "/" + PathComponent(source)).c_str());
    (void)rmdir(paths.downloads.c_str());
}

// What a cancelled download leaves: its folder in .remote-downloads/. Nothing of it is in roms/
// yet (DownloadFiles::Batch::Publish), so nothing there is touched. The download thread deletes it.
void DiscardParts(Shared& s, const std::string& source, const std::string& id, const Game* game) {
    Discard discard{source, id, {}};
    if (game != nullptr)
        for (const Part& part : game->parts) discard.names.push_back(part.name);
    s.discards.push_back(std::move(discard));
    s.wake.notify_all();
}

// Unfinished downloads of games that are no longer in the queue (cancelled while one was still
// writing, for example). Only a successfully loaded or saved queue authorizes cleanup.
void RemoveLeftovers(const Shared& s) {
    if (s.lister == nullptr) return;
    const auto names = [&](const std::string& folder) {
        std::vector<std::string> list;
        if (!s.lister(folder, &list)) list.clear();
        std::erase_if(list, [](const std::string& name) {
            return name.empty() || name == "." || name == ".." || name.find('/') != name.npos;
        });
        return list;
    };
    const auto remove = [&](const std::string& path) {
        // A folder (with the files in it) or a file.
        for (const std::string& name : names(path)) (void)std::remove((path + "/" + name).c_str());
        if (rmdir(path.c_str()) != 0) (void)std::remove(path.c_str());
    };
    for (const std::string& source : names(s.paths.downloads)) {
        const std::string folder = s.paths.downloads + "/" + source;
        for (const std::string& game : names(folder))
            if (std::none_of(s.queue.begin(), s.queue.end(),
                             [&](const Entry& e) { return PathComponent(e.source) == source && PathComponent(e.id) == game; }))
                remove(folder + "/" + game);
        if (rmdir(folder.c_str()) != 0 && FileSize(folder) >= 0) remove(folder);
    }
    (void)rmdir(s.paths.downloads.c_str());
}

// ---- the threads ----

// Carry forward only the covers that still belong to this game's current
// artwork. Readers of the previous snapshot may still be displaying them.
std::shared_ptr<const GameList> ReadList(const SourceState& state, const GameList& previous,
                                         const Stopped& stopped, std::vector<std::string>& obsolete,
                                         std::string* error) {
    std::vector<SourceGame> listed;
    if (!state.source->list(&listed, error, stopped) || stopped()) return {};
    std::unordered_map<std::string_view, const Game*> old;
    old.reserve(previous.size());
    for (const auto& game : previous) old.emplace(game.id, &game);
    auto games = std::make_shared<GameList>();
    games->reserve(listed.size());
    for (const auto& item : listed) {
        if (stopped()) return {};
        Game game;
        if (!AsGame(state.key, item, &game)) continue;
        if (const auto it = old.find(game.id); it != old.end()) {
            const auto& before = *it->second;
            if (before.cover_source == game.cover_source) game.cover = before.cover;
            else if (!before.cover.empty()) obsolete.push_back(before.cover);
        }
        games->push_back(std::move(game));
    }
    return games;
}

// Publish once for the batch. A failed cover does not discard a successful
// game list, and a refresh with no new cover needs no second copy.
std::shared_ptr<const GameList> FetchCovers(const Paths& paths, Source& source, const GameList& games,
                                            CoverWriter writer, const Stopped& stopped) {
    if (!writer) return {};
    std::shared_ptr<GameList> updated;
    for (std::size_t i = 0; i < games.size(); ++i) {
        const auto& game = games[i];
        if (stopped()) break;
        if (game.cover_source.empty() || !game.cover.empty()) continue;
        std::string picture;
        if (!source.cover(game.cover_source, &picture, stopped) || stopped()) continue;
        auto path = CoverPath(paths, game);
        if (!writer(picture, path)) {
            Log("the cover of " + game.name + " cannot be read");
            continue;
        }
        if (!updated) updated = std::make_shared<GameList>(games);
        (*updated)[i].cover = std::move(path);
    }
    return updated;
}

// With s.lock held. A generation names all the sources and their covers.
void Publish(Shared& s, SourceState& state, std::shared_ptr<const GameList> games) {
    state.games = std::move(games);
    ++s.generation;
    s.catalog.reset();
}

void ListThread() {
    Shared& s = State_();
    for (;;) {
        std::shared_ptr<SourceState> state;
        std::shared_ptr<const GameList> previous;
        Paths paths;
        CoverWriter writer;
        std::uint64_t session;
        {
            std::unique_lock lock(s.lock);
            s.wake.wait(lock, [&] {
                if (s.halt) return false;
                for (const auto& candidate : s.sources) {
                    if (!candidate->refresh_wanted || !candidate->source) continue;
                    state = candidate;
                    return true;
                }
                return false;
            });
            state->refresh_wanted = false;
            state->refreshing = true;
            s.listing = true;
            paths = s.paths;
            writer = s.writer;
            session = s.session.load();
            previous = state->games;
        }
        const Stopped stopped = [&s, session] { return s.session.load() != session; };
        std::string error;
        std::shared_ptr<const GameList> games;
        std::shared_ptr<const GameList> with_covers;
        try {
            std::vector<std::string> obsolete;
            games = ReadList(*state, *previous, stopped, obsolete, &error);
            if (games) {
                const bool changed = *games != *previous;
                {
                    const std::lock_guard lock(s.lock);
                    state->refreshing = false;
                    if (stopped() || FindSource(s, state->key) != state) {
                        s.listing = false;
                        state->refresh_wanted = true;
                        s.wake.notify_all();
                        continue;
                    }
                    if (changed) Publish(s, *state, games);
                    state->online = true;
                    state->error.clear();
                    state->listed_once = true;
                    state->listed_at = Clock::now();
                    s.wake.notify_all(); // queued downloads can start now
                }
                if (!changed) games = previous;
                previous.reset();
                if (changed) state->cache_dirty = true;
                for (const auto& path : obsolete) (void)std::remove(path.c_str());
                if (state->cache_dirty) {
                    const auto folder = paths.config + "/" + state->key;
                    MakeFolders(folder);
                    state->cache_dirty = !Catalog::SaveCache(folder + "/catalog.json", state->signature, *games);
                    if (state->cache_dirty)
                        Log("could not write the game list of " + state->name);
                }
                with_covers = FetchCovers(paths, *state->source, *games, writer, stopped);
            }
        } catch (const std::exception& problem) {
            error = std::string("Could not refresh the game list: ") + problem.what();
        }

        const std::lock_guard lock(s.lock);
        s.listing = false;
        state->refreshing = false;
        if (stopped()) {
            state->refresh_wanted = true;
        } else if (FindSource(s, state->key) == state) {
            if (with_covers) Publish(s, *state, std::move(with_covers));
            if (!games) state->online = false;
            if (!error.empty()) {
                state->error = error;
                Log(state->name + ": " + error);
            }
        }
        s.wake.notify_all();
    }
}

void DownloadThread() {
    Shared& s = State_();
    std::unique_lock lock(s.lock);
    for (;;) {
        // A game the kept list does not have (a new entry in sources.json) waits for the source's list.
        const auto next = [&] {
            return std::find_if(s.queue.begin(), s.queue.end(), [&](const Entry& entry) {
                if (entry.state != State::queued) return false;
                const auto state = FindSource(s, entry.source);
                return state == nullptr || state->source == nullptr || state->listed_once ||
                       FindGame(s, entry.source, entry.id) != nullptr;
            });
        };
        // A cancelled game's files go also while a game runs (a cancel says they are gone).
        s.wake.wait(lock, [&] { return !s.discards.empty() || (!s.halt && next() != s.queue.end()); });
        if (!s.discards.empty()) {
            const std::vector<Discard> discards = std::move(s.discards);
            s.discards.clear();
            const Paths paths = s.paths;
            lock.unlock();
            for (const Discard& discard : discards) RemoveStaged(paths, discard.source, discard.id, discard.names);
            lock.lock();
            continue;
        }
        Entry& entry = *next();
        const auto state = FindSource(s, entry.source);
        const Game* found = FindGame(s, entry.source, entry.id);
        if (state == nullptr || state->source == nullptr || found == nullptr) {
            entry.state = State::failed;
            entry.error = state == nullptr ? "Its source is no longer in sources.json" :
                          state->source == nullptr ? state->error : "Its source no longer has this game";
            continue;
        }
        const std::uint64_t serial = entry.serial;
        const Game game = *found;
        const std::shared_ptr<Source> source = state->source;
        const Paths paths = s.paths;
        const FtpServer ftp = s.ftp;
        entry.state = State::downloading;
        entry.error.clear();
        entry.total = game.size;
        s.current.store(serial);
        s.transfer_session = s.session.load();
        s.current_done.store(entry.done);
        s.current_rate.store(0);
        s.transferring = true;
        lock.unlock();

        Outcome outcome = Outcome::done;
        std::string error;
        try {
            const DownloadFiles::Batch batch(paths, game);
            MakeFolders(paths.roms);
            MakeFolders(batch.staging);
            // Snapshot each part once. Updating a single part's contribution
            // avoids re-statting every DLC file before every transfer.
            std::vector<std::uint64_t> sizes;
            sizes.reserve(batch.files.size());
            std::uint64_t total = 0;
            for (const auto& file : batch.files) {
                sizes.push_back(file.Present());
                total += sizes.back();
            }
            for (std::size_t i = 0; i < batch.files.size(); ++i) {
                if (s.TransferStopped()) {
                    outcome = Outcome::stopped;
                    break;
                }
                const auto& file = batch.files[i];
                const auto base = total - sizes[i];
                outcome = DownloadPart(*source, paths, ftp, game, file, base, &error);
                if (outcome != Outcome::done) break;
                total = base + file.Present();
                s.current_done.store(total);
            }
            if (s.TransferStopped()) outcome = Outcome::stopped;
            if (outcome == Outcome::done && !batch.Publish(&error)) outcome = Outcome::failed;
        } catch (const std::exception& problem) {
            // Nothing a server sends ends the app: the download fails, and stays out of the way
            // until the player tries it again.
            outcome = Outcome::failed;
            error = std::string("The download stopped: ") + problem.what();
        }

        lock.lock();
        s.transferring = false;
        s.current.store(0);
        const bool cancelled = s.cancel.load() == serial;
        if (cancelled) s.cancel.store(0);
        const auto at = std::find_if(s.queue.begin(), s.queue.end(), [&](const Entry& e) { return e.serial == serial; });
        // Cancelled once it was all in place already: it is done, and on the console.
        if (cancelled || outcome == Outcome::done) {
            if (outcome == Outcome::done) ++s.generation;
            if (at != s.queue.end() && !RemoveQueued(s, serial)) {
                at->state = State::failed;
                at->error = s.queue_error;
                at->done = DownloadFiles::Batch(paths, game).Present();
            } else if (outcome == Outcome::done) {
                RemoveStaged(paths, game.source, game.id, {});
            } else {
                DiscardParts(s, game.source, game.id, &game);
            }
        } else if (at != s.queue.end()) {
            at->done = DownloadFiles::Batch(paths, game).Present();
            if (outcome == Outcome::stopped) {
                at->state = State::queued; // goes on when the menu is back
            } else {
                at->state = State::failed;
                at->error = error;
                Log("download of " + game.name + " failed: " + error);
            }
        }
        s.wake.notify_all();
    }
}

} // namespace

void Start(const Paths& paths, CoverWriter writer, FolderLister lister) {
    Shared& s = State_();
    std::unique_lock lock(s.lock);
    s.paths = paths;
    s.writer = writer;
    s.lister = lister;
    MakeFolders(paths.config);
    MakeFolders(paths.covers);
    ReadSources(s);
    if (!s.queue_read) {
        const auto read = DownloadQueue::Load(paths.config + "/queue.json", s.queue);
        s.queue_read = read != Storage::ReadResult::Error;
        s.queue_saved = read == Storage::ReadResult::Ok;
        if (!s.queue_read) {
            s.queue_error = "Cannot read queue.json. Repair the queue and reopen the menu to resume downloads.";
            Log(s.queue_error);
        } else {
            s.queue_error.clear();
        }
        for (Entry& entry : s.queue) {
            entry.serial = ++s.serials;
            if (const Game* game = FindGame(s, entry.source, entry.id)) {
                entry.total = game->size;
                entry.done = DownloadFiles::Batch(s.paths, *game).Present();
            }
        }
    }
    if (s.queue_saved) RemoveLeftovers(s);
    for (Entry& entry : s.queue)
        // One whose download did not end before the menu was away; not the one still in a transfer
        // (Stop does not wait for ever).
        if ((entry.state == State::downloading || entry.state == State::verifying) &&
            !(s.transferring && entry.serial == s.current.load()))
            entry.state = State::queued;
    for (const auto& state : s.sources)
        if (state->source && (!state->listed_once || Clock::now() - state->listed_at > kRefreshAge))
            state->refresh_wanted = true;
    s.halt = false;
    if (!s.threads && (s.configured || !s.queue.empty())) {
        s.threads = true;
        std::thread(ListThread).detach();
        std::thread(DownloadThread).detach();
    }
    s.wake.notify_all();
}

void Stop() {
    Shared& s = State_();
    std::unique_lock lock(s.lock);
    s.halt = true;
    ++s.session;
    s.catalog.reset();
    s.wake.notify_all();
    // A transfer asks whether to stop at least once a second.
    (void)s.wake.wait_for(lock, std::chrono::seconds(3), [&] { return !s.transferring && !s.listing; });
}

void Refresh() {
    Shared& s = State_();
    const std::lock_guard lock(s.lock);
    for (const auto& state : s.sources)
        if (state->source) state->refresh_wanted = true;
    s.wake.notify_all();
}

void Changed() {
    Shared& s = State_();
    const std::lock_guard lock(s.lock);
    ++s.generation;
}

Status Current() {
    Shared& s = State_();
    const std::lock_guard lock(s.lock);
    Status status;
    status.configured = s.configured;
    status.error = s.queue_error.empty() ? s.error : s.queue_error;
    status.generation = s.generation;
    status.ftp_port = s.ftp.port;
    for (const auto& state : s.sources) {
        SourceStatus source;
        source.key = state->key;
        source.name = state->name;
        source.address = state->source ? state->source->address() : std::string{};
        source.refreshing = state->refreshing || state->refresh_wanted;
        source.online = state->online;
        source.error = state->error;
        source.games = state->games->size();
        status.sources.push_back(std::move(source));
    }
    return status;
}

std::shared_ptr<const Catalog::Index> Library() {
    Shared& s = State_();
    // A scan and the menu can request the new generation together. Group the
    // games once, outside the lock used by downloads and source refreshes.
    const std::lock_guard building(s.catalog_build);
    std::uint64_t generation;
    Catalog::Index::Names names;
    std::vector<std::shared_ptr<const GameList>> lists;
    std::size_t count = 0;
    {
        const std::lock_guard lock(s.lock);
        if (s.catalog) return s.catalog;
        generation = s.generation;
        lists.reserve(s.sources.size());
        for (const auto& state : s.sources) {
            names.emplace(state->key, state->name);
            lists.push_back(state->games);
            count += state->games->size();
        }
    }
    std::vector<Game> games;
    games.reserve(count);
    for (const auto& list : lists) games.insert(games.end(), list->begin(), list->end());
    auto catalog = std::make_shared<const Catalog::Index>(std::move(games), std::move(names));
    const std::lock_guard lock(s.lock);
    if (generation == s.generation && !s.halt) s.catalog = catalog;
    return catalog;
}

std::vector<Download> Downloads() {
    Shared& s = State_();
    const std::lock_guard lock(s.lock);
    std::vector<Download> list;
    for (const Entry& entry : s.queue) {
        Download download;
        download.source = entry.source;
        download.id = entry.id;
        download.state = entry.state;
        const bool running = entry.state == State::downloading || entry.state == State::verifying;
        download.done = running ? s.current_done.load() : entry.done;
        download.rate = entry.state == State::downloading ? s.current_rate.load() : 0;
        download.total = entry.total;
        if (download.total == 0)
            if (const Game* game = FindGame(s, entry.source, entry.id)) download.total = game->size;
        download.error = entry.error;
        list.push_back(std::move(download));
    }
    return list;
}

bool Enqueue(const std::string& source, const std::string& id, bool first) {
    Shared& s = State_();
    const std::lock_guard lock(s.lock);
    const Game* game = FindGame(s, source, id);
    if (game == nullptr || !s.queue_read) return false;
    auto next = s.queue;
    bool resume = false;
    auto at = std::find_if(next.begin(), next.end(),
                           [&](const Entry& entry) { return entry.source == source && entry.id == id; });
    if (at == next.end()) {
        // The same game from another source is already coming.
        for (const Entry& entry : next)
            if (const Game* other = FindGame(s, entry.source, entry.id); other && SameGame(*other, *game)) return false;
        Entry entry;
        entry.serial = ++s.serials;
        entry.source = source;
        entry.id = id;
        entry.total = game->size;
        entry.done = DownloadFiles::Batch(s.paths, *game).Present();
        if (first) next.push_front(entry);
        else next.push_back(entry);
    } else {
        if (at->state == State::failed) {
            at->state = State::queued;
            at->error.clear();
        }
        // Cancelled while it downloads, and wanted again before the download stopped: it goes on.
        resume = s.cancel.load() == at->serial;
        // Played now: it comes before the others (the one downloading goes on first).
        if (first && at->state == State::queued && at != next.begin()) {
            Entry entry = *at;
            next.erase(at);
            const auto after = std::find_if(next.begin(), next.end(),
                                            [](const Entry& e) {
                                                return e.state != State::downloading && e.state != State::verifying;
                                            });
            next.insert(after, entry);
        }
    }
    if (!SaveQueue(s, std::move(next))) return false;
    if (resume) s.cancel.store(0);
    s.wake.notify_all();
    return true;
}

bool Cancel(const std::string& source, const std::string& id) {
    Shared& s = State_();
    const std::lock_guard lock(s.lock);
    const auto at = std::find_if(s.queue.begin(), s.queue.end(),
                                 [&](const Entry& entry) { return entry.source == source && entry.id == id; });
    if (at == s.queue.end()) return false;
    if (at->state == State::downloading || at->state == State::verifying) {
        s.cancel.store(at->serial); // the download thread removes it and its files
        return true;
    }
    if (!RemoveQueued(s, at->serial)) return false;
    DiscardParts(s, source, id, FindGame(s, source, id));
    return true;
}

std::vector<std::string> Files(const std::string& source, const std::string& id) {
    Shared& s = State_();
    const std::lock_guard lock(s.lock);
    std::vector<std::string> files;
    if (const Game* game = FindGame(s, source, id)) {
        const DownloadFiles::Batch batch(s.paths, *game);
        for (const auto& file : batch.files)
            for (const auto* path : {&file.target, &file.legacy})
                if (FileSize(*path) >= 0) files.push_back(*path);
    }
    return files;
}

} // namespace Eden::Remote
