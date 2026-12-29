// SPDX-License-Identifier: GPL-3.0-or-later
// Download sources; see remote.h. Nothing here knows a backend: they are made by MakeSource
// (backends.h) and used through Source (source.h).
#include "remote.h"

#include "backends.h"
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
#include <fstream>
#include <functional>
#include <set>
#include <string_view>
#include <memory>
#include <mutex>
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
using Catalog::BaseName;
using Catalog::GameFileName;
using Catalog::NormalTitleId;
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
    Clock::time_point listed_at{};
    std::vector<Game> games;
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
    // The covers on the console (CoverPath), known without asking the drive: the menu asks for
    // them often, and a drive busy with a download can keep it waiting.
    std::set<std::string> covers;
    std::uint64_t serials = 0;
    bool threads = false;
    bool queue_read = false;
    bool queue_saved = false;
    std::uint64_t generation = 1;
    std::mutex catalog_build;
    std::shared_ptr<const Catalog::Index> catalog;
    bool transferring = false; // the download thread is in a transfer
    bool listing = false;      // the list thread is
    // Read by the transfers' stop questions, without the lock.
    std::atomic<bool> halt{true};
    std::atomic<std::uint64_t> cancel{0};
    std::atomic<std::uint64_t> current{0};
    std::atomic<std::uint64_t> current_done{0};
    std::atomic<std::uint64_t> current_rate{0}; // bytes a second, smoothed; 0 until a second went by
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

std::uint64_t Unsigned(const Json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end()) return 0;
    if (found->is_number_unsigned()) return found->get<std::uint64_t>();
    if (found->is_number_integer()) return static_cast<std::uint64_t>(std::max<std::int64_t>(found->get<std::int64_t>(), 0));
    return 0;
}

std::string CoverPath(const Shared& s, const std::string& source, const std::string& id) {
    return s.paths.covers + "/remote-" + PathComponent(source) + "-" + PathComponent(id) + ".tga";
}

std::shared_ptr<SourceState> FindSource(const Shared& s, const std::string& key) {
    for (const auto& state : s.sources)
        if (state->key == key) return state;
    return nullptr;
}

const Game* FindGame(const Shared& s, const std::string& source, const std::string& id) {
    if (const auto state = FindSource(s, source))
        for (const Game& game : state->games)
            if (game.id == id) return &game;
    return nullptr;
}

// What a backend needs to fetch one of its games' files.
SourceGame AsSourceGame(const Game& game) {
    SourceGame source;
    source.id = game.id;
    source.name = game.name;
    source.cover = game.cover_source;
    for (const Part& part : game.parts)
        source.files.push_back({part.id, part.name, part.size, part.update ? FileKind::update : FileKind::game});
    return source;
}

// ---- the kept lists and queue ----

void SaveCatalog(const Shared& s, const SourceState& state) {
    Json catalog = {{"signature", state.signature}, {"games", Json::array()}};
    auto& games = catalog["games"].get_ref<Json::array_t&>();
    games.reserve(state.games.size());
    for (const Game& game : state.games) {
        Json entry = {{"id", game.id}, {"name", game.name}, {"file", game.file}, {"size", game.size},
                      {"cover", game.cover_source}, {"title_id", game.title_id}, {"ids", game.ids},
                      {"identified", game.identified}, {"parts", Json::array()}};
        auto& parts = entry["parts"].get_ref<Json::array_t&>();
        parts.reserve(game.parts.size());
        for (const Part& part : game.parts)
            parts.push_back({{"id", part.id}, {"name", part.name}, {"size", part.size}, {"update", part.update}});
        games.push_back(std::move(entry));
    }
    const std::string folder = s.paths.config + "/" + state.key;
    MakeFolders(folder);
    if (!Storage::Replace(folder + "/catalog.json", catalog.dump()))
        Log("could not write the game list of " + state.name);
}

void LoadCatalog(Shared& s, SourceState& state) {
    state.games.clear();
    const Json catalog = Json::parse(Storage::ReadOrEmpty(s.paths.config + "/" + state.key + "/catalog.json"), nullptr, false);
    // A list from another entry (another server, other settings) is not this one's.
    if (!catalog.is_object() || Text(catalog, "signature") != state.signature) return;
    const auto games = catalog.find("games");
    if (games == catalog.end() || !games->is_array()) return;
    for (const Json& item : *games) {
        if (!item.is_object()) continue;
        Game game;
        game.source = state.key;
        game.id = Text(item, "id");
        game.name = Text(item, "name");
        // Its path in roms/ from its file's name, also for a list kept before game folders.
        if (const std::string file = BaseName(Text(item, "file")); GameFileName(file))
            game.file = GameFolder(file, game.id) + "/" + file;
        game.size = Unsigned(item, "size");
        game.cover_source = Text(item, "cover");
        game.title_id = NormalTitleId(Text(item, "title_id"));
        if (const auto ids = item.find("ids"); ids != item.end() && ids->is_object())
            for (const auto& [provider, id] : ids->items())
                if (id.is_string() && !id.get<std::string>().empty()) game.ids[provider] = id.get<std::string>();
        const auto identified = item.find("identified");
        game.identified = identified != item.end() && identified->is_boolean() && identified->get<bool>();
        game.normal_name = NormalName(game.name);
        if (const auto parts = item.find("parts"); parts != item.end() && parts->is_array())
            for (const Json& entry : *parts)
                if (entry.is_object()) {
                    const auto update = entry.find("update");
                    game.parts.push_back({Text(entry, "id"), Text(entry, "name"), Unsigned(entry, "size"),
                                          update != entry.end() && update->is_boolean() && update->get<bool>()});
                }
        const bool usable = !game.id.empty() && !game.file.empty() && !game.parts.empty() &&
                            std::all_of(game.parts.begin(), game.parts.end(),
                                        [](const Part& part) { return !part.id.empty() && GameFileName(part.name); });
        if (!usable) continue;
        if (const std::string cover = CoverPath(s, state.key, game.id); FileSize(cover) > 0) s.covers.insert(cover);
        state.games.push_back(std::move(game));
    }
}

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
            if (const auto port = json.find("ftp_port"); port != json.end() && port->is_number_integer() &&
                                                         port->get<int>() > 0 && port->get<int>() < 65536)
                s.ftp.port = port->get<int>();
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
                LoadCatalog(s, *state);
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

// A game's files while it downloads, and where they go.
std::string StagedFolder(const Paths& paths, const std::string& source, const std::string& id) {
    return paths.downloads + "/" + PathComponent(source) + "/" + PathComponent(id);
}
std::string StagedPath(const Paths& paths, const Game& game, const Part& part) {
    return StagedFolder(paths, game.source, game.id) + "/" + part.name;
}
// A game's folder in roms/: its files all go there.
std::string FolderPath(const Paths& paths, const Game& game) {
    return paths.roms + "/" + GameFolder(game.file, game.id);
}
std::string FinalPath(const Paths& paths, const Game& game, const Part& part) {
    return FolderPath(paths, game) + "/" + part.name;
}
// Where a download before game folders put a file: the game's in roms/, its updates and DLC in
// updates/. Such a game is still on the console; its files are not moved.
std::string EarlierPath(const Paths& paths, const Part& part) {
    return (part.update ? paths.updates : paths.roms) + "/" + part.name;
}
// A file of a game on the console, in its game folder or where an earlier download put it; empty
// when it is not there.
std::string PlacedPath(const Paths& paths, const Game& game, const Part& part) {
    for (std::string path : {FinalPath(paths, game, part), EarlierPath(paths, part)})
        if (FileSize(path) >= 0) return path;
    return {};
}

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
    bool stopped() override {
        const Shared& s = State_();
        return s.halt.load() || (s.cancel.load() != 0 && s.cancel.load() == s.current.load());
    }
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
// for the check of its contents (the queue shows it as verifying meanwhile). False when it was
// asked to stop; a file that cannot be read is left unchecked (the check sees the gap).
bool FeedFromDrive(StreamCheck& check, const std::string& path, std::uint64_t base, std::uint64_t start) {
    Shared& s = State_();
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return true;
    ShowState(State::verifying);
    std::vector<char> buffer(1u << 20);
    bool stopped = false;
    for (std::uint64_t done = 0; done < start;) {
        if (s.halt.load() || (s.cancel.load() != 0 && s.cancel.load() == s.current.load())) {
            stopped = true;
            break;
        }
        const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), start - done));
        const std::size_t got = std::fread(buffer.data(), 1, want, file);
        if (got == 0) break;
        check.Feed(done, buffer.data(), got);
        done += got;
        s.current_done.store(base + done);
    }
    std::fclose(file);
    ShowState(State::downloading);
    return !stopped;
}

Outcome DownloadPart(Source& source, const Paths& paths, const FtpServer& ftp, const Game& game, const Part& part,
                     std::uint64_t base, std::string* error) {
    // The game folder is made once the download is complete (PlaceParts): one stopped or cancelled
    // leaves nothing in roms/.
    const std::string& folder = paths.roms;
    MakeFolders(folder);
    // A file of that name is on the console already: it stays as it is, whatever its size (one
    // the player copied there, or an earlier download), and nothing is downloaded over it.
    const std::string placed = PlacedPath(paths, game, part);
    const std::int64_t present = placed.empty() ? -1 : FileSize(placed);
    if (present >= 0) {
        if (part.size > 0 && static_cast<std::uint64_t>(present) != part.size)
            Log("download of " + game.name + ": " + part.name + " is on the console with another size; it is kept");
        return Outcome::done;
    }
    MakeFolders(StagedFolder(paths, game.source, game.id));
    const std::string staged = StagedPath(paths, game, part);
    std::int64_t existing = FileSize(staged);
    if (existing < 0 || (part.size > 0 && static_cast<std::uint64_t>(existing) > part.size)) {
        (void)std::remove(staged.c_str());
        existing = 0;
    }
    const std::uint64_t start =
        static_cast<std::uint64_t>(existing) > kRewind ? static_cast<std::uint64_t>(existing) - kRewind : 0;
    std::uint64_t space = 0;
    if (part.size > 0 && FreeSpace(folder, &space) && space < part.size - start + kSpare) {
        *error = "Not enough free space: " + Size(part.size - start + kSpare) + " needed, " + Size(space) + " free";
        return Outcome::failed;
    }
    // Going on: written over from `start` (the rewound bytes come again), else a new file.
    StreamCheck check(part.name);
    if (start > 0 && !FeedFromDrive(check, staged, base, start)) return Outcome::stopped;
    FtpUpload upload;
    if (!upload.Open(ftp, staged, start, error)) return Outcome::failed;
    State_().current_done.store(base + start);
    FileReceiver receiver(upload, ftp, staged, base, start, check);
    receiver.limit(part.size);
    const bool fetched = source.fetch(AsSourceGame(game), {part.id, part.name, part.size, part.update ? FileKind::update : FileKind::game},
                                      start, receiver, error);
    // Stopped or failed: what the server has of the file stays, to go on from.
    if (receiver.stopped()) return Outcome::stopped;
    if (!receiver.error().empty()) {
        *error = receiver.error();
        return Outcome::failed;
    }
    if (!fetched) return Outcome::failed;
    if (!upload.Finish(error)) return Outcome::failed;
    const std::int64_t have = FileSize(staged);
    if (part.size > 0 && have != static_cast<std::int64_t>(part.size)) {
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

// A game whose files are all downloaded: they go to its game folder, its updates and DLC first, so
// the game appears in the Library with all of it. A file that was there already (also where an
// earlier download put it) stays as it was.
bool PlaceParts(const Paths& paths, const Game& game, std::string* error) {
    std::vector<Part> parts = game.parts;
    std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.update && !b.update; });
    const std::string folder = FolderPath(paths, game);
    for (const Part& part : parts) {
        const std::string staged = StagedPath(paths, game, part);
        if (FileSize(staged) < 0) continue;
        // rename() would replace a file that appeared there since the download began.
        if (!PlacedPath(paths, game, part).empty()) {
            Log("download of " + game.name + ": " + part.name + " is on the console already; it is kept");
            (void)std::remove(staged.c_str());
            continue;
        }
        MakeFolders(folder);
        if (std::rename(staged.c_str(), FinalPath(paths, game, part).c_str()) != 0) {
            *error = "Cannot move the download into " + folder;
            return false;
        }
    }
    return true;
}

// A game's folder in .remote-downloads/ with the files named, then the folders above it once
// they are empty.
void RemoveStaged(const Paths& paths, const std::string& source, const std::string& id,
                  const std::vector<std::string>& names) {
    const std::string folder = StagedFolder(paths, source, id);
    for (const std::string& name : names) (void)std::remove((folder + "/" + name).c_str());
    (void)rmdir(folder.c_str());
    (void)rmdir((paths.downloads + "/" + PathComponent(source)).c_str());
    (void)rmdir(paths.downloads.c_str());
}

// What a cancelled download leaves: its folder in .remote-downloads/. Nothing of it is in roms/
// yet (PlaceParts), so nothing there is touched. The download thread deletes it.
void DiscardParts(Shared& s, const std::string& source, const std::string& id, const Game* game) {
    Discard discard{source, id, {}};
    if (game != nullptr)
        for (const Part& part : game->parts) discard.names.push_back(part.name);
    s.discards.push_back(std::move(discard));
    s.wake.notify_all();
}

// What of a file is on the console: all of it, or what its download has so far.
std::uint64_t PresentOf(const Paths& paths, const Game& game, const Part& part) {
    const std::string placed = PlacedPath(paths, game, part);
    const std::int64_t whole = placed.empty() ? -1 : FileSize(placed);
    const std::int64_t started = FileSize(StagedPath(paths, game, part));
    return static_cast<std::uint64_t>(whole >= 0 ? whole : std::max<std::int64_t>(started, 0));
}

std::uint64_t Present(const Paths& paths, const Game& game) {
    std::uint64_t bytes = 0;
    for (const Part& part : game.parts) bytes += PresentOf(paths, game, part);
    return bytes;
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

void ListThread() {
    Shared& s = State_();
    std::unique_lock lock(s.lock);
    for (;;) {
        const auto wanted = [&] {
            for (const auto& state : s.sources)
                if (state->refresh_wanted && state->source) return state;
            return std::shared_ptr<SourceState>{};
        };
        s.wake.wait(lock, [&] { return !s.halt.load() && wanted() != nullptr; });
        const std::shared_ptr<SourceState> state = wanted();
        state->refresh_wanted = false;
        state->refreshing = true;
        s.listing = true;
        const std::shared_ptr<Source> source = state->source;
        const std::string key = state->key;
        lock.unlock();
        std::vector<SourceGame> listed;
        std::string error;
        const bool read = source->list(&listed, &error, [&s] { return s.halt.load(); });
        std::vector<Game> games;
        games.reserve(listed.size());
        for (const SourceGame& from : listed) {
            Game game;
            if (AsGame(key, from, &game)) games.push_back(std::move(game));
        }
        lock.lock();
        state->refreshing = false;
        // A source taken out of sources.json meanwhile is not this one any more.
        if (!read || FindSource(s, key) != state) {
            s.listing = false;
            if (FindSource(s, key) == state && !s.halt.load()) {
                state->online = false;
                state->error = error;
                Log(state->name + ": " + error);
            } else if (s.halt.load()) {
                state->refresh_wanted = true; // read when the menu is back
            }
            s.wake.notify_all();
            continue;
        }
        // Compare the records directly. Serializing two complete catalogs just
        // to compare them made a no-op refresh expensive on large servers.
        if (games != state->games) {
            std::unordered_map<std::string_view, std::string_view> covers;
            covers.reserve(state->games.size());
            for (const auto& old : state->games) covers.emplace(old.id, old.cover_source);
            for (const auto& game : games) {
                const auto old = covers.find(game.id);
                if (old != covers.end() && old->second != game.cover_source) {
                    const auto path = CoverPath(s, key, game.id);
                    (void)std::remove(path.c_str());
                    s.covers.erase(path);
                }
            }
            state->games.swap(games);
            ++s.generation;
            s.catalog.reset();
            SaveCatalog(s, *state);
        }
        state->online = true;
        state->error.clear();
        state->listed_once = true;
        state->listed_at = Clock::now();
        s.wake.notify_all(); // queued games that waited for the list
        // Where each goes, while the lock is held (Start sets the paths again).
        std::vector<std::pair<Game, std::string>> covers;
        for (const Game& game : state->games)
            if (const std::string path = CoverPath(s, key, game.id); !game.cover_source.empty() && !s.covers.contains(path))
                covers.emplace_back(game, path);
        const CoverWriter writer = s.writer;
        lock.unlock();
        // No need to retain either full list during the cover downloads.
        std::vector<Game>().swap(games);
        std::vector<SourceGame>().swap(listed);
        // The Library shows them once all are in: each new list reads every game of the console.
        std::vector<std::string> written;
        for (const auto& [game, path] : covers) {
            if (s.halt.load() || writer == nullptr) break;
            std::string picture;
            if (!source->cover(AsSourceGame(game), &picture, [&s] { return s.halt.load(); })) continue;
            if (writer(picture, path)) written.push_back(path);
            else Log("the cover of " + game.name + " cannot be read");
        }
        lock.lock();
        s.covers.insert(written.begin(), written.end());
        if (!written.empty()) {
            ++s.generation;
            s.catalog.reset();
        }
        s.listing = false;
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
        s.wake.wait(lock, [&] { return !s.discards.empty() || (!s.halt.load() && next() != s.queue.end()); });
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
        s.current_done.store(Present(paths, game));
        s.current_rate.store(0);
        s.transferring = true;
        lock.unlock();

        // Each file to .remote-downloads/, then all of them to their places (PlaceParts).
        std::vector<Part> parts = game.parts;
        std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.update && !b.update; });
        Outcome outcome = Outcome::done;
        std::string error;
        try {
            for (const Part& part : parts) {
                // What the game's other files have on the console, for the progress.
                const std::uint64_t base = Present(paths, game) - PresentOf(paths, game, part);
                outcome = DownloadPart(*source, paths, ftp, game, part, base, &error);
                if (outcome != Outcome::done) break;
            }
            if (outcome == Outcome::done && !PlaceParts(paths, game, &error)) outcome = Outcome::failed;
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
                at->done = Present(paths, game);
            } else if (outcome == Outcome::done) {
                RemoveStaged(paths, game.source, game.id, {});
            } else {
                DiscardParts(s, game.source, game.id, &game);
            }
        } else if (at != s.queue.end()) {
            at->done = Present(paths, game);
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
                entry.done = Present(s.paths, *game);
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
    s.halt.store(false);
    if (!s.threads) {
        s.threads = true;
        std::thread(ListThread).detach();
        std::thread(DownloadThread).detach();
    }
    s.wake.notify_all();
}

void Stop() {
    Shared& s = State_();
    std::unique_lock lock(s.lock);
    s.halt.store(true);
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
        source.games = state->games.size();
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
    std::vector<Game> games;
    {
        const std::lock_guard lock(s.lock);
        if (s.catalog) return s.catalog;
        generation = s.generation;
        std::size_t count = 0;
        for (const auto& state : s.sources) count += state->games.size();
        games.reserve(count);
        for (const auto& state : s.sources) {
            names.emplace(state->key, state->name);
            games.insert(games.end(), state->games.begin(), state->games.end());
        }
        for (Game& game : games)
            if (const std::string cover = CoverPath(s, game.source, game.id); s.covers.contains(cover)) game.cover = cover;
    }
    auto catalog = std::make_shared<const Catalog::Index>(std::move(games), std::move(names));
    const std::lock_guard lock(s.lock);
    if (generation == s.generation && !s.halt.load()) s.catalog = catalog;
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
        entry.done = Present(s.paths, *game);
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
    if (const Game* game = FindGame(s, source, id))
        for (const Part& part : game->parts)
            for (std::string path : {FinalPath(s.paths, *game, part), EarlierPath(s.paths, part)})
                if (FileSize(path) >= 0) files.push_back(std::move(path));
    return files;
}

} // namespace Eden::Remote
