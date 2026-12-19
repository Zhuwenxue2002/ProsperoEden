// ProsperoEden - Multiplayer navigation and the two background operations it owns.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pe/ui/services.hpp"
#include "pe/ui/widgets.hpp"

#include <atomic>
#include <future>
#include <optional>
#include <string>

namespace pe::ui
{

enum class RoomPage { choice, private_room, public_rooms };

class MultiplayerPage
{
  public:
    explicit MultiplayerPage(MultiplayerService &service) : service_(service) {}

    void enter();
    void cancel();
    void stop();
    bool editing() const { return edit_.valid(); }
    bool at_root() const { return page == RoomPage::choice && !editing(); }
    bool loading() const { return request_.valid() && !stop_request_; }
    bool browsing() const;

    bool refresh();
    bool poll_directory(bool active); // true if we need another request after cancellation
    void refresh_status();
    const char *poll_keyboard(bool visible); // a localized error, or nullptr
    const char *select_public();
    const char *select_private();

    RoomPage page = RoomPage::choice;
    Eden::Multiplayer::RoomDirectory directory;
    bool loaded = false;
    Eden::Multiplayer::Connection connection;
    Eden::Multiplayer::Snapshot status;
    int row = 0; // public directory: nickname, followed by the rooms
    ListView rows;

  private:
    // Values match the field numbers accepted by MultiplayerService::room_text.
    enum class Field : int { host, port, nickname, password };
    const char *edit(Field field, std::string initial, bool join = false);
    const char *connect_public();
    void apply_directory(Eden::Multiplayer::RoomDirectory result, bool keep_selection);

    MultiplayerService &service_;
    std::atomic<bool> stop_request_{false};
    std::future<Eden::Multiplayer::RoomDirectory> request_;
    bool refresh_pending_ = false;
    bool join_after_edit_ = false;
    Field field_ = Field::host;
    std::atomic<bool> stop_edit_{false};
    std::future<std::optional<std::string>> edit_;
};

} // namespace pe::ui
