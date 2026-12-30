// SPDX-License-Identifier: GPL-3.0-or-later
// The runner compiles PE's room client against this in-memory Eden member.
#include "multiplayer.h"
#include "multiplayer_directory.h"
#include "remote/http.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <functional>
#include <netdb.h>
#include <stop_token>
#include <thread>
#include <utility>

namespace Network {
struct RoomInformation { std::string name; };
struct Player {
    std::string nickname;
    struct { std::string name, version; } game_info;
};
constexpr int NoPreferredIP = 0;
class RoomMember {
public:
    enum class State { Idle, Joined, Moderator };
    enum class Error { LostConnection, HostKicked, NameCollision, IpCollision, WrongVersion,
                       WrongPassword, CouldNotConnect, RoomIsFull, HostBanned, PermissionDenied, NoSuchUser };
    template <typename T> using CallbackHandle = std::function<void(const T&)>;
    auto BindOnStateChanged(CallbackHandle<State> cb) { return states = std::move(cb); }
    auto BindOnError(CallbackHandle<Error> cb) { return errors = std::move(cb); }
    auto BindOnRoomInformationChanged(CallbackHandle<RoomInformation> cb) { return info = std::move(cb); }
    void Unbind(auto& cb) { cb = {}; }
    State GetState() const { return state.load(); }
    const auto& GetMemberInformation() const { return players; }
    void Leave() { state = State::Idle; }
    void Join(const std::string& nickname, const char*, unsigned, int, int, const std::string& password,
              const char*, std::stop_token) {
        if (password == "bad") return errors(Error::WrongPassword);
        players = {{nickname, {"Game", "1.0"}}};
        info({"Example"});
        state = State::Joined;
        states(State::Joined);
    }
    void AddPlayer() {
        players.push_back({"Other", {}});
        info({"Example"});
    }
    void Drop() {
        Leave();
        states(State::Idle);
        errors(Error::LostConnection);
    }
private:
    std::atomic<State> state{State::Idle};
    CallbackHandle<State> states;
    CallbackHandle<Error> errors;
    CallbackHandle<RoomInformation> info;
    std::vector<Player> players;
};
const char* GetStateStr(RoomMember::State) { return "state"; }
std::shared_ptr<RoomMember> member;
bool Init() { member = std::make_shared<RoomMember>(); return true; }
std::weak_ptr<RoomMember> GetRoomMember() { return member; }
void Shutdown() { member.reset(); }
} // namespace Network

#include "multiplayer.inc"

namespace {
std::atomic<bool> lookup{}, release_lookup{}, lookup_finished{};
std::string response;
void Await(auto complete) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!complete()) {
        assert(std::chrono::steady_clock::now() < end);
        std::this_thread::yield();
    }
}
} // namespace

extern "C" int __wrap_getaddrinfo(const char*, const char*, const addrinfo*, addrinfo**) {
    lookup.store(true);
    release_lookup.wait(false);
    lookup_finished.store(true);
    return EAI_NONAME;
}

extern "C" int remote_http_get(const remote_http_request* request, remote_http_result* result) {
    assert(request->https_only && !request->stop(request->user));
    result->status = 200;
    return request->sink(request->user, response.data(), response.size()) ? 0 : -1;
}

int main() {
    using namespace Eden::Multiplayer;
    RoomClient client;
    Connection join{"example.invalid", 24872, "Test", {}};
    assert(client.BeginGame() && !client.Connect(join));
    client.EndGame();
    assert(client.Connect(join));
    Await([] { return lookup.load(); });
    assert(!client.BeginGame());
    client.Leave();
    Await([&] { return client.GetPhase() == Phase::Idle; });
    // A second hostname waits for the previous resolver. Numeric joins still work.
    assert(client.Connect(join));
    Await([&] { return client.GetPhase() == Phase::Failed; });
    join.host = "192.0.2.1";
    join.password = "bad";
    assert(client.Connect(join));
    Await([&] { return client.GetPhase() == Phase::Failed; });
    assert(client.GetSnapshot().error.find("password") != std::string::npos);
    join.password.clear();
    assert(client.Connect(join));
    Await([&] { return client.GetPhase() == Phase::Connected; });
    release_lookup.store(true);
    release_lookup.notify_one();
    Await([] { return lookup_finished.load(); });
    const auto first = client.GetSnapshot();
    assert(first.Members().size() == 1 && first.Members()[0] == "Test - Game (1.0)");
    assert(first.roster == client.GetSnapshot().roster);
    Network::member->AddPlayer();
    assert(first.Members().size() == 1 && client.GetSnapshot().Members().size() == 2);
    assert(client.BeginGame() && guest_socket_mode.load() == 1);
    Network::member->Drop();
    Await([&] { return client.GetPhase() == Phase::Failed; });
    assert(client.GameConnectionLost() && guest_socket_mode.load() == 1);
    assert(client.GetSnapshot().Members().empty());
    client.EndGame();
    client.Leave();
    Await([&] { return client.GetPhase() == Phase::Idle; });
    assert(client.BeginGame() && guest_socket_mode.load() == 0);
    client.EndGame();

    const auto room = [](std::string name, std::string address, unsigned port) {
        return R"({"preferredGameName":"Game","name":")" + name + R"(","address":")" + address +
               R"(","port":)" + std::to_string(port) + R"(,"maxPlayers":4,"hasPassword":false,"netVersion":1})";
    };
    response = R"({"rooms":[)" + room("bad\xff", "192.0.2.1", 24872) + "," +
               room("private", "127.0.0.1", 24872) + "," + room("big", "192.0.2.2", 65536) + "," +
               room("BlackBearReloaded 1", "192.0.2.3", 24001) + "]}";
    const std::atomic<bool> stop{false};
    const auto directory = FetchRoomDirectory(1, stop);
    assert(directory.error.empty() && directory.rooms.size() == 2 && directory.rejected == 2);
    assert(directory.rooms[0].featured && directory.rooms[1].name == "bad?");
    response.assign(MaxDirectoryBytes + 1, 'x');
    assert(!FetchRoomDirectory(1, stop).error.empty());
    std::puts("Multiplayer: directory, cancelled lookup, join, rosters, disconnect and offline restart PASS");
}
