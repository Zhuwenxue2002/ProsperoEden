// SPDX-License-Identifier: GPL-3.0-or-later
// Real RomM parsing, pairing and save registration, with an in-process HTTP
// transport. No requests leave the runner and no real sign-in is used.
#include "remote/http.h"
#include "remote/json_fields.h"
#include "remote/romm/romm_client.h"
#include "remote/romm/romm_saves.h"
#include "storage_io.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {
using Json = nlohmann::json;
using namespace Eden::Remote;
namespace fs = std::filesystem;
namespace Storage = Eden::Storage;
const std::string origin = "https://library.invalid";
const std::string folder = "romm/player";
const std::string registration = folder + "/romm-device.json";
const std::string console = "romm/console-id";
const Json source = {{"url", origin}, {"platform", "nx"}, {"token", "catalog"}};
const Json account = {{"url", origin}, {"token", "paired"}};

struct Response {
    std::string path;
    int status;
    std::string body;
};
std::vector<Response> replies;
std::size_t index_in_batch = 0;

void Expect(std::vector<Response> next) {
    assert(index_in_batch == replies.size());
    replies = std::move(next);
    index_in_batch = 0;
}

void Pair() {
    std::string error;
    PairingStart start;
    assert(fs::create_directories(folder));
    assert(Storage::Replace(console, "broken"));
    assert(!Romm::kPairing.start(source, folder, &start, &error, {}));
    assert(Storage::ReadOrEmpty(console) == "broken");
    assert(fs::remove(console));
    assert(fs::create_directory(console + ".tmp"));
    assert(!Romm::kPairing.start(source, folder, &start, &error, {}));
    assert(!fs::exists(console));
    assert(fs::remove(console + ".tmp"));
    Expect({{"/api/auth/device/init", 201,
             R"({"device_code":"one","user_code":"test","verification_path_complete":"/pair?test","interval":1})"}});
    assert(Romm::kPairing.start(source, folder, &start, &error, {}));
    assert(start.address == origin + "/pair?test" && start.interval == 1);
    assert(Storage::ReadOrEmpty(console).size() == 17);
    Expect({{"/api/auth/device/token", 400, R"({"detail":"slow_down"})"}});
    auto result = Romm::kPairing.poll(source, folder, start, {});
    assert(result.state == PairingState::pending && result.interval == 6);

    const std::vector<Response> approved{
        {"/api/auth/device/token", 200, R"({"access_token":"paired","device_id":"ps5"})"},
        {"/api/users/me", 200, R"({"username":"player"})"}};
    Expect(approved);
    // The player cancelled as the last answer arrived.
    result = Romm::kPairing.poll(source, folder, start, [] { return index_in_batch == 2; });
    assert(result.state != PairingState::approved && !fs::exists(registration));
    Expect(approved);
    result = Romm::kPairing.poll(source, folder, start, {});
    assert(result.state == PairingState::approved && result.user == "player");
    assert(result.entry.at("token") == "paired" && result.entry.at("platform") == "nx");
    assert(!fs::exists(registration) && result.remember_device && result.remember_device());
    const auto device = Json::parse(Storage::ReadOrEmpty(registration));
    assert(device.at("device_id") == "ps5" && !device.contains("token"));
}

void Registration() {
    const Response heartbeat{"/api/heartbeat", 200, R"({"SYSTEM":{"VERSION":"5.3.1"}})"};
    const Response user{"/api/users/me", 200, R"({"username":"player"})"};
    const auto saved = Storage::ReadOrEmpty(registration);
    std::string error;
    auto store = Romm::MakeSaves(account, folder, &error);
    assert(store);
    Expect({heartbeat, user});
    assert(store->prepare({}, &error) && store->user() == "player");
    Expect({heartbeat, {"/api/users/me", 200, "{"}});
    assert(!store->prepare({}, &error) && Storage::ReadOrEmpty(registration) == saved);
    Expect({heartbeat, {"/api/users/me", 401, "{}"}});
    assert(!store->prepare({}, &error) && Storage::ReadOrEmpty(registration) == saved);
    assert(Storage::Replace(registration, "{"));
    Expect({heartbeat, user});
    assert(!store->prepare({}, &error));
    assert(Storage::ReadOrEmpty(registration) == "{");
    assert(fs::remove(registration));
    Expect({heartbeat, user, {"/api/devices", 201, R"({"device_id":"new"})"}});
    assert(store->prepare({}, &error));
    assert(Json::parse(Storage::ReadOrEmpty(registration)).at("device_id") == "new");

    SourceGame game;
    game.id = "42";
    SavePlan plan;
    const Response negotiate{"/api/sync/negotiate", 200, "{}"};
    const std::string slot = "/api/saves?rom_id=42&slot=autosave";
    Expect({negotiate, {slot, 200, R"([{"emulator":"eden","slot":"autosave","id":18446744073709551615}])"}});
    assert(!store->compare(game, {}, &plan, &error));
    Expect({negotiate, {slot, 200, R"([
        {"emulator":"eden","slot":"autosave","id":3,"updated_at":"2026-01-01T00:00:01Z"},
        {"emulator":"eden","slot":"autosave","id":4,"updated_at":"2026-01-01T01:00:01+01:00"},
        {"emulator":"eden","slot":"autosave","id":5,"updated_at":"2026-01-01T00:00:00Z"},
        {"emulator":"other","slot":"autosave","id":6,"updated_at":"2026-01-01T00:00:02Z"}
    ])"}});
    assert(store->compare(game, {}, &plan, &error));
    assert(plan.action == SaveAction::download && plan.remote == "4");
    Expect({{"/api/saves/4/downloaded", 503, "{}"}});
    assert(!store->finish(true, plan.remote, "verified", &error));
    Expect({{"/api/saves/4/downloaded", 200, "{}"}});
    assert(store->finish(true, plan.remote, "verified", &error));
}
} // namespace

extern "C" int remote_http_basic(const char*, const char*, char*, std::size_t) {
    return -1;
}

extern "C" int remote_http_run(const remote_http_request* request, remote_http_result* result) {
    assert(index_in_batch < replies.size());
    const auto& reply = replies[index_in_batch++];
    assert(request->url == origin + reply.path);
    const std::string auth = request->authorization ? request->authorization : "";
    if (reply.path.starts_with("/api/auth/")) assert(auth.empty());
    else assert(auth == "Bearer paired");
    if (reply.path == "/api/auth/device/init") {
        const auto payload = Json::parse(request->body);
        assert(payload.at("client_device_identifier") == "prosperoeden-" + Storage::ReadOrEmpty(console).substr(0, 16));
    }
    if (reply.path == "/api/saves/4/downloaded") {
        const auto payload = Json::parse(request->body);
        assert(payload.at("device_id") == "new" && payload.at("content_hash") == "verified");
    }
    result->status = reply.status;
    assert(request->sink(request->user, reply.body.data(), reply.body.size()));
    return 0;
}

void CheckRomm() {
    Pair();
    Registration();
    Expect({});
    std::vector<SourceGame> games;
    std::size_t listed = 0, total = 0;
    assert(Romm::ParsePage(R"({"total":3,"items":[null,{"id":18446744073709551615},
        {"id":2,"igdb_id":18446744073709551615,"files":[{"id":3,"file_name":"A.nsp"}]}]})",
        &games, &listed, &total));
    assert(listed == 3 && total == 3 && games.size() == 1);
    assert(games.front().ids.at("igdb") == "18446744073709551615" && games.front().files.size() == 1);
    std::puts("RomM: pairing, cancellation, registration, save selection and catalog replies PASS");
}
