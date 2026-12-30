// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Eden::Multiplayer {
struct Connection {
    std::string host;
    std::uint16_t port = 24872;
    std::string nickname;
    std::string password;
};
enum class Phase { Idle, Connecting, Connected, Disconnecting, Failed };
struct Snapshot {
    using Roster = std::vector<std::string>;
    Phase phase = Phase::Idle;
    std::string error;
    std::string room;
    std::shared_ptr<const Roster> roster;

    const Roster& Members() const {
        static const Roster empty;
        return roster ? *roster : empty;
    }
};

// One application-lifetime owner, created after logging, before game services, and destroyed after them.
class RoomClient {
public:
    RoomClient();
    ~RoomClient();
    RoomClient(const RoomClient&) = delete;
    RoomClient& operator=(const RoomClient&) = delete;
    bool Connect(Connection connection);
    void Leave();
    Phase GetPhase() const;
    Snapshot GetSnapshot() const;
    bool BeginGame();
    void EndGame();
    bool GameConnectionLost() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace Eden::Multiplayer
