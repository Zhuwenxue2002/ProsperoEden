// ProsperoEden - Launcher multiplayer: the public room directory, a private room, the room joined.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "pe/ui/launcher.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <exception>
#include <future>
#include <system_error>
#include <utility>

namespace pe::ui {
using Eden::Multiplayer::Phase;
using audio::Cue;
static constexpr int kVisibleRoomMembers = 8;
static constexpr int kVisibleRooms = 7;
// The pages at the left, the room joined at the right.
static constexpr Rect kPane{layout::kLeft, 152.0f, 980.0f, 820.0f};
static constexpr Rect kRoom{1204.0f, 152.0f, 620.0f, 820.0f};

static void draw_room_error(Canvas& c, const Rect& r, const std::string& error) {
    glass(c, r, th().radius_row, th().row, th().warning, 0.6f);
    notice(c, tr("Connection problem"), r.x + 24, r.y + 40, th().size_small, th().warning, r.w - 48, true);
    text_block(c, error, r.x + 24, r.y + 74, th().size_small, 27, th().title, r.w - 48, 3);
}

void MultiplayerPage::enter()
{
    connection = service_.room_connection();
    status = service_.room_status();
    row = 0;
    page = RoomPage::choice;
}

void MultiplayerPage::cancel()
{
    stop_edit_ = true;
    stop_request_ = true;
    refresh_pending_ = false;
    join_after_edit_ = false;
    connection.password.clear();
}

void MultiplayerPage::stop()
{
    cancel();
    if (request_.valid())
        request_.wait();
    if (editing())
        edit_.wait();
}

bool MultiplayerPage::browsing() const
{
    return page == RoomPage::public_rooms && status.phase != Phase::Connected &&
           status.phase != Phase::Connecting && status.phase != Phase::Disconnecting;
}

bool MultiplayerPage::refresh()
{
    if (request_.valid())
    {
        // Reopening while cancellation completes still needs a fresh list.
        refresh_pending_ = stop_request_.load();
        return false;
    }
    refresh_pending_ = false;
    stop_request_ = false;
    directory.error.clear();
    try
    {
        request_ = std::async(std::launch::async, [this] { return service_.public_rooms(stop_request_); });
    }
    catch (const std::exception &)
    {
        directory.error = "Could not start the public room request.";
    }
    return true;
}

void MultiplayerPage::apply_directory(Eden::Multiplayer::RoomDirectory result, bool keep_selection)
{
    // Rooms move as players come and go. Only the public directory owns the cursor here.
    loaded = true;
    if (!result.error.empty())
    {
        directory.error = std::move(result.error);
        return;
    }
    if (keep_selection && row > 0 && row <= static_cast<int>(directory.rooms.size()))
    {
        const auto& selected = directory.rooms[row - 1];
        const auto found = std::find_if(result.rooms.begin(), result.rooms.end(), [&](const auto& room) {
            return room.port == selected.port && room.address == selected.address;
        });
        if (found != result.rooms.end()) row = 1 + static_cast<int>(found - result.rooms.begin());
    }
    directory = std::move(result);
    // A refresh can also finish while a modal covers the public list.
    if (browsing()) row = std::clamp(row, 0, static_cast<int>(directory.rooms.size()));
}

bool MultiplayerPage::poll_directory(bool active)
{
    if (!request_.valid() || request_.wait_for(std::chrono::seconds{0}) != std::future_status::ready)
        return false;
    Eden::Multiplayer::RoomDirectory result;
    try
    {
        result = request_.get();
    }
    catch (const std::exception &)
    {
        result.error = "Could not download public rooms.";
    }
    if (!stop_request_)
        apply_directory(std::move(result), active && browsing());
    return refresh_pending_ && active && page == RoomPage::public_rooms;
}

void MultiplayerPage::refresh_status()
{
    auto next = service_.room_status();
    if (next.phase != status.phase && page != RoomPage::choice)
        row = 0;
    status = std::move(next);
    if (status.phase == Phase::Connected && page != RoomPage::choice)
        row = std::min(row, std::max(0, static_cast<int>(status.Members().size()) - kVisibleRoomMembers));
}

const char *MultiplayerPage::edit(Field field, std::string initial, bool join)
{
    field_ = field;
    join_after_edit_ = join;
    stop_edit_ = false;
    try
    {
        edit_ = std::async(std::launch::async, [this, field, initial = std::move(initial)] {
            return service_.room_text(static_cast<int>(field), initial, stop_edit_);
        });
        return nullptr;
    }
    catch (const std::exception &)
    {
        join_after_edit_ = false;
        return tr("The keyboard could not be opened.");
    }
}

const char *MultiplayerPage::connect_public()
{
    if (!service_.connect_public_room(connection))
        return tr("Could not start the connection or save its settings.");
    return nullptr;
}

const char *MultiplayerPage::select_public()
{
    if (row < 0 || row > static_cast<int>(directory.rooms.size()))
    {
        row = 0;
        return nullptr;
    }
    if (row == 0)
        return edit(Field::nickname, connection.nickname);
    const auto &room = directory.rooms[row - 1];
    if (!room.compatible)
        return tr("This room uses a different protocol version.");
    connection.host = room.address;
    connection.port = room.port;
    connection.password.clear();
    return room.password ? edit(Field::password, {}, true) : connect_public();
}

const char *MultiplayerPage::select_private()
{
    const bool idle = status.phase == Phase::Idle || status.phase == Phase::Failed;
    if (row == 4)
    {
        if (!idle)
            service_.leave_room();
        else if (!service_.connect_room(connection))
            return tr("Could not start the connection or save its settings.");
        return nullptr;
    }
    if (!idle)
        return tr("Leave the room before changing connection details.");
    const std::string fields[]{connection.host, std::to_string(connection.port),
                               connection.nickname, connection.password};
    return edit(static_cast<Field>(row), fields[row]);
}

const char *MultiplayerPage::poll_keyboard(bool visible)
{
    if (!editing() || edit_.wait_for(std::chrono::seconds{0}) != std::future_status::ready)
        return nullptr;

    const bool join = std::exchange(join_after_edit_, false);
    std::optional<std::string> answer;
    try
    {
        answer = edit_.get();
    }
    catch (const std::exception &)
    {
        return tr("The keyboard could not be opened.");
    }
    if (!answer || stop_edit_ || !visible)
        return nullptr;

    const char *error = nullptr;
    switch (field_)
    {
    case Field::host:
        connection.host = *answer;
        break;
    case Field::port:
    {
        unsigned port = 0;
        const auto end = answer->data() + answer->size();
        const auto result = std::from_chars(answer->data(), end, port);
        if (result.ec != std::errc{} || result.ptr != end || port == 0 || port > 65535)
            error = tr("Enter a UDP port between 1 and 65535.");
        else
            connection.port = static_cast<std::uint16_t>(port);
        break;
    }
    case Field::nickname:
        connection.nickname = *answer;
        break;
    case Field::password:
        connection.password = *answer;
        break;
    }

    // A public room shares the nickname only. Its address and password must stay private to this join.
    if (page == RoomPage::private_room)
        service_.remember_room(connection, true);
    else if (field_ == Field::nickname)
        service_.remember_room(connection, false);
    if (join)
    {
        error = connect_public();
        connection.password.clear();
    }
    return error;
}

void Launcher::refresh_public_rooms()
{
    if (rooms_.refresh())
        message_.clear();
}

void Launcher::update_multiplayer()
{
    const bool visible = nav_.screen == Screen::multiplayer;
    if (rooms_.poll_directory(visible && dialogs_.active() == Modal::none))
        refresh_public_rooms();
    if (visible)
        rooms_.refresh_status();
    if (const char *error = rooms_.poll_keyboard(visible))
        say(error, true);
}

void Launcher::press_multiplayer(Key key) {
    if (key == Key::circle) {
        rooms_.cancel();
        if (rooms_.page == RoomPage::choice) go_section(0);
        else { rooms_.page = RoomPage::choice; rooms_.row = 0; message_.clear(); cue(Cue::back); }
        return;
    }
    if (rooms_.editing()) return;
    if (key == Key::square) {
        services_.leave_room();
        rooms_.connection.password.clear();
        return;
    }
    if (rooms_.page == RoomPage::choice) {
        if (key == Key::left) return focus_rail();
        if (key == Key::up || key == Key::down) {
            const int next = key == Key::down ? 1 : 0;
            if (next != rooms_.row) { rooms_.row = next; cue(Cue::focus); }
        }
        if (key == Key::cross || key == Key::right) {
            nav_.press = 1.0f;
            rooms_.page = rooms_.row == 0 ? RoomPage::public_rooms : RoomPage::private_room;
            rooms_.row = 0;
            rooms_.connection = services_.room_connection();
            if (rooms_.page == RoomPage::public_rooms) {
                rooms_.connection.password.clear();
                refresh_public_rooms();
            }
            cue(Cue::open);
        }
        return;
    }
    if (rooms_.status.phase == Phase::Connected) {
        if (key == Key::up || key == Key::down)
            rooms_.row = std::clamp(rooms_.row + (key == Key::down ? 1 : -1), 0,
                std::max(0, static_cast<int>(rooms_.status.Members().size()) - kVisibleRoomMembers));
        if (key == Key::cross) services_.leave_room();
        return;
    }
    if (rooms_.browsing()) {
        if (key == Key::triangle) { refresh_public_rooms(); return; }
        if (key == Key::up || key == Key::down) {
            rooms_.row = std::clamp(rooms_.row + (key == Key::down ? 1 : -1), 0,
                                   static_cast<int>(rooms_.directory.rooms.size()));
            cue(Cue::focus);
        }
        // A page at a time: public lists are long. L1 and R1, as in the other long lists; Left and
        // Right too.
        if (key == Key::l1 || key == Key::r1 || key == Key::left || key == Key::right) {
            const bool on = key == Key::r1 || key == Key::right;
            const int next = std::clamp(rooms_.row + (on ? kVisibleRooms : -kVisibleRooms), 0,
                                        static_cast<int>(rooms_.directory.rooms.size()));
            if (next != rooms_.row) { rooms_.row = next; cue(Cue::focus); }
        }
        if (key == Key::cross) {
            if (const char *error = rooms_.select_public())
                say(error, true);
        }
        return;
    }
    if (key == Key::up || key == Key::down) {
        rooms_.row = (rooms_.row + (key == Key::down ? 1 : 4)) % 5;
        cue(Cue::focus);
        return;
    }
    if (key == Key::cross) {
        if (const char *error = rooms_.select_private())
            say(error, true);
    }
}

void Launcher::draw_public_rooms(Canvas& c, const Rect& pane) {
    const Theme& t = th();
    const bool loading = rooms_.loading();
    text_fit(c, loading ? tr("Loading public rooms...") :
        fill(tr("{0} public rooms"), {std::to_string(rooms_.directory.rooms.size())}),
        pane.x, baseline(pane.y, 30, t.size_small), t.size_small, t.accent_pale, pane.w);
    const Rect nick{pane.x, pane.y + 46, pane.w, 72};
    plate(c, row_plate(), nick, rooms_.row == 0 ? 1.0f : 0.0f);
    icon(c, Icon::profile, nick.x + 40, nick.y + 36, 30, rooms_.row == 0 ? t.accent_pale : t.label);
    text_fit(c, fill(tr("Nickname: {0}"), {rooms_.connection.nickname}), nick.x + 72, baseline(nick.y, 72, t.size_text),
             t.size_text, t.title, nick.w - 96);
    const int visible = rooms_.status.error.empty() ? kVisibleRooms : kVisibleRooms - 2;
    // The rooms scroll under the nickname row as the cursor moves (rooms_.row 0 is the nickname).
    const int rooms = static_cast<int>(rooms_.directory.rooms.size());
    rooms_.rows.wrap = false;
    rooms_.rows.pitch = 84.0f;
    rooms_.rows.visible = visible;
    if (rooms_.rows.count != rooms)
        rooms_.rows.reset(rooms, std::max(0, rooms_.row - 1));
    else
        rooms_.rows.select(std::max(0, rooms_.row - 1));
    for (int index = rooms_.rows.first_row(); index <= rooms_.rows.last_row() && index < rooms; ++index) {
        const auto& room = rooms_.directory.rooms[index];
        const float top = pane.y + 130.0f + index * 84.0f - rooms_.rows.scroll();
        const Rect row{pane.x, top, pane.w, 76};
        const bool on = rooms_.row == index + 1;
        c.list.push_opacity((room.compatible ? 1.0f : 0.55f) * rooms_.rows.row_alpha(index, 76.0f));
        plate(c, row_plate(), row, on ? 1.0f : 0.0f);
        if (room.password) icon(c, Icon::lock, row.x + 40, row.y + 38, 28, t.label);
        else icon(c, Icon::multiplayer, row.x + 40, row.y + 38, 28, on ? t.accent_pale : t.label);
        // Who is in it: a pip for each place, lit for each player (up to sixteen places shown).
        const int places = std::clamp(static_cast<int>(room.capacity), 0, 16);
        const float pips = places * 16.0f;
        const auto count = std::to_string(room.players) + " / " + std::to_string(room.capacity);
        const float counted = text_fit(c, count, row.x + row.w - 24, baseline(top, 76, t.size_small), t.size_small,
                                       t.value, 120, Align::right);
        const float pip_x = row.x + row.w - 24 - std::max(counted, 84.0f) - 20 - pips;
        for (int place = 0; place < places; ++place)
            c.list.circle(pip_x + place * 16.0f + 6, top + 38, 5,
                          place < static_cast<int>(room.players) ? t.accent : t.faint.with_alpha(0.3f));
        const float room_w = pip_x - 20 - (row.x + 72);
        text_fit(c, room.name, row.x + 72, baseline(top + 8, 34, t.size_text), t.size_text, t.title, room_w);
        std::string detail = room.game;
        if (room.password) { detail += "  /  "; detail += tr("Password"); }
        if (!room.compatible) { detail += "  /  "; detail += tr("Incompatible"); }
        text_fit(c, detail, row.x + 72, baseline(top + 40, 28, 18), 18, t.meta, room_w);
        c.list.pop_opacity();
    }
    scrollbar(c, rooms_.rows, pane.x + pane.w + 12.0f, pane.y + 130.0f, visible * 84.0f - 8.0f);
    std::string words;
    if (!message_.empty() && message_age_ < 6) words = message_;
    else if (!rooms_.directory.error.empty()) {
        words = rooms_.directory.error;
        if (!rooms_.directory.rooms.empty()) words += " " + std::string{tr("Showing the previous list.")};
    }
    else if (!loading && rooms_.loaded && rooms_.directory.rooms.empty()) words = tr("No public rooms are available.");
    else if (rooms_.row > 0) words = fill(tr("Room {0} of {1}"),
        {std::to_string(rooms_.row), std::to_string(rooms_.directory.rooms.size())});
    const float foot = pane.y + 130.0f + visible * 84.0f + 8;
    text_block(c, words, pane.x, baseline(foot, 28, t.size_small), t.size_small, 28, t.copy, pane.w, 2);
    if (!rooms_.status.error.empty())
        draw_room_error(c, {pane.x, pane.y + pane.h - 164, pane.w, 152}, rooms_.status.error);
}

// The room joined, or that there is none: at the right of every page.
void Launcher::draw_room_panel(Canvas& c, const Rect& pane) {
    const Theme& t = th();
    glass(c, pane, t.radius_panel, t.panel.with_alpha(0.90f), t.panel_edge.with_alpha(0.42f), 1.2f);
    const float x = pane.x + 36;
    const float width = pane.w - 72;
    const bool connected = rooms_.status.phase == Phase::Connected;
    kicker(c, tr("MULTIPLAYER"), x, baseline(pane.y + 34, 30, t.size_small), connected ? t.accent : t.label, width);
    const char* states[]{TR("Offline"), TR("Connecting..."), TR("Connected"), TR("Leaving..."), TR("Connection failed")};
    {
        const Heavy heavy(c);
        text_fit(c, connected ? rooms_.status.room : std::string{tr(states[static_cast<int>(rooms_.status.phase)])},
                 x, baseline(pane.y + 72, 52, t.size_lead), t.size_lead,
                 rooms_.status.phase == Phase::Failed ? t.warning : t.title, width);
    }
    text_fit(c, fill(tr("Nickname: {0}"), {rooms_.connection.nickname}), x, baseline(pane.y + 130, 30, 22), 22,
             t.meta, width);
    if (connected) {
        // The room's members, a few at a time.
        const int total = static_cast<int>(rooms_.status.Members().size());
        const int first = rooms_.page == RoomPage::choice ? 0 : std::clamp(rooms_.row, 0, std::max(0, total - kVisibleRoomMembers));
        for (int row = 0; row < kVisibleRoomMembers && first + row < total; ++row) {
            const std::string& member = rooms_.status.Members()[first + row];
            const float top = pane.y + 188.0f + 66.0f * row;
            c.list.circle(x + 24, top + 28, 24, gfx::mix(t.accent_deep, t.row, 0.5f));
            icon(c, Icon::profile, x + 24, top + 28, 24, t.accent_pale);
            text_fit(c, member, x + 68, baseline(top, 56, t.size_text), t.size_text, t.body, width - 68);
            c.list.rounded_rect({x, top + 61, width, 1}, 0, t.rule.with_alpha(0.4f));
        }
        if (total > kVisibleRoomMembers)
            text_fit(c, std::to_string(first + 1) + " - " + std::to_string(std::min(first + kVisibleRoomMembers, total)) +
                " / " + std::to_string(total), x + width, baseline(pane.y + pane.h - 64, 30, t.size_small),
                t.size_small, t.copy, width, Align::right);
        return;
    }
    text_block(c, tr("Join a room before launching a game, then choose Local Wireless in the game."), x,
               baseline(pane.y + 196, 34, 22), 22, 34, t.copy, width, 4, kShrink);
    if (!rooms_.status.error.empty() && rooms_.page != RoomPage::public_rooms)
        draw_room_error(c, {x, pane.y + pane.h - 188, width, 152}, rooms_.status.error);
}

void Launcher::draw_multiplayer(Canvas& c) {
    const Theme& t = th();
    const char* states[]{TR("Offline"), TR("Connecting..."), TR("Connected"), TR("Leaving..."), TR("Connection failed")};
    draw_frame(c, tr(rooms_.page == RoomPage::choice ? TR("Multiplayer") :
                     rooms_.page == RoomPage::public_rooms ? TR("Public rooms") : TR("Private room")),
               tr(states[static_cast<int>(rooms_.status.phase)]));
    if (t.top_nav)
    {
        constexpr float kPanelLeft = 960.0f;
        constexpr float kPanelWidth = 864.0f;
        constexpr float kPanelTop = 110.0f;
        if (rooms_.page == RoomPage::choice)
        {
            kicker(c, tr("MULTIPLAYER"), kPanelLeft, baseline(80.0f, 30.0f, t.size_small), t.accent_pale, kPanelWidth);
            const Rect shifted_room{kPanelLeft, 400.0f, kPanelWidth, 580.0f};
            draw_room_panel(c, shifted_room);
            const char *labels[]{TR("Public rooms"), TR("Private room")};
            const Icon icons[]{Icon::multiplayer, Icon::lock};
            for (int i = 0; i < 2; ++i)
            {
                const Rect row{kPanelLeft, 120.0f + static_cast<float>(i) * 140.0f, kPanelWidth, 120.0f};
                const float f = !nav_.rail_focus && rooms_.row == i ? 1.0f : 0.0f;
                plate(c, tile_plate(), row, f);
                icon(c, icons[i], row.x + 56.0f, row.y + 60.0f, 48.0f, f > 0 ? t.accent_pale : t.accent);
                {
                    const Heavy heavy(c);
                    text_shrink(c, tr(labels[i]), row.x + 120.0f, baseline(row.y, row.h, t.size_heading),
                                t.size_heading, t.title, row.w - 160.0f);
                }
            }
            static constexpr Hint kHints[]{{Pad::cross, TR("Select")}, {Pad::square, TR("Go offline")},
                                           {Pad::circle, TR("Home")}, {Pad::l1, TR("Sections"), Pad::r1}};
            draw_footer(c, kHints, 4);
        }
        else if (rooms_.status.phase == Phase::Connected)
        {
            draw_room_panel(c, {kPanelLeft, kPanelTop, kPanelWidth, 870.0f});
            static constexpr Hint kHints[]{{Pad::updown, TR("Browse")}, {Pad::cross, TR("Leave room")},
                                           {Pad::circle, TR("Back")}};
            draw_footer(c, kHints, 3);
        }
        else if (rooms_.page == RoomPage::public_rooms && rooms_.status.phase != Phase::Connecting &&
                 rooms_.status.phase != Phase::Disconnecting)
        {
            kicker(c, tr("PUBLIC ROOMS"), kPanelLeft, baseline(80.0f, 30.0f, t.size_small), t.accent_pale, kPanelWidth);
            draw_public_rooms(c, {kPanelLeft, kPanelTop, kPanelWidth, 870.0f});
            static constexpr Hint kHints[]{{Pad::cross, TR("Select")}, {Pad::l1, TR("Page"), Pad::r1},
                                           {Pad::triangle, TR("Refresh")}, {Pad::circle, TR("Back")}};
            draw_footer(c, kHints, 4);
        }
        else
        {
            kicker(c, tr("PRIVATE ROOM"), kPanelLeft, baseline(80.0f, 30.0f, t.size_small), t.accent_pale, kPanelWidth);
            const bool idle = rooms_.status.phase == Phase::Idle || rooms_.status.phase == Phase::Failed;
            const char *form_labels[]{TR("Room address"), TR("UDP port"), TR("Nickname"), TR("Password"),
                                      idle ? TR("Join room") : TR("Leave / cancel")};
            const std::string form_values[]{rooms_.connection.host, std::to_string(rooms_.connection.port),
                rooms_.connection.nickname, rooms_.connection.password.empty() ? "" : "********", ""};
            for (int row = 0; row < 5; ++row)
            {
                const Rect rect{kPanelLeft, kPanelTop + 88.0f * static_cast<float>(row), kPanelWidth, 78.0f};
                const float f = row == rooms_.row ? 1.0f : 0.0f;
                if (row == 4)
                {
                    if (idle)
                        primary_button(c, {rect.x, rect.y + 8.0f, 420.0f, 68.0f}, tr(form_labels[row]),
                                       translate_hint(Pad::cross), f, nav_.press);
                    else
                        secondary_button(c, {rect.x, rect.y + 8.0f, 420.0f, 68.0f}, tr(form_labels[row]),
                                         translate_hint(Pad::cross), f, nav_.press);
                    continue;
                }
                plate(c, row_plate(), rect, f);
                const float shown = text_fit(c, form_values[row], rect.x + rect.w - 28.0f,
                                             baseline(rect.y, 78.0f, t.size_text), t.size_text,
                                             t.accent_pale, rect.w * 0.6f, Align::right);
                text_shrink(c, tr(form_labels[row]), rect.x + 28.0f, baseline(rect.y, 78.0f, t.size_text),
                            t.size_text, f > 0.0f ? t.title : t.value, rect.w - 56.0f - shown - 24.0f);
            }
            draw_room_panel(c, {kPanelLeft, 560.0f, kPanelWidth, 420.0f});
            static constexpr Hint kHints[]{{Pad::cross, TR("Select")}, {Pad::square, TR("Go offline")},
                                           {Pad::circle, TR("Back")}};
            draw_footer(c, kHints, 3);
        }
        return;
    }
    draw_room_panel(c, kRoom);
    const float x = kPane.x;
    const bool own = !nav_.rail_focus;
    if (rooms_.page == RoomPage::choice) {
        const char* labels[]{TR("Public rooms"), TR("Private room")};
        const char* descriptions[]{TR("Browse the public directory and choose a room."),
                                   TR("Connect using a room address, port and password.")};
        const Icon icons[]{Icon::multiplayer, Icon::lock};
        for (int i = 0; i < 2; ++i) {
            const Rect row{x, kPane.y + i * 196.0f, kPane.w, 172};
            const float f = own && rooms_.row == i ? 1.0f : 0.0f;
            const float scale = 1.0f + (0.015f * f - 0.02f * nav_.press * f) * motion();
            c.list.push_transform(scale, row.x + row.w * 0.5f, row.y + row.h * 0.5f, 0, 0);
            plate(c, tile_plate(), row, f);
            icon(c, icons[i], row.x + 76, row.y + 86, 64, f > 0 ? t.accent_pale : t.accent);
            {
                const Heavy heavy(c);
                text_shrink(c, tr(labels[i]), row.x + 148, baseline(row.y + 40, 44, t.size_heading), t.size_heading,
                            t.title, row.w - 148 - 40);
            }
            text_shrink(c, tr(descriptions[i]), row.x + 148, baseline(row.y + 94, 32, 22), 22, t.copy, row.w - 148 - 40);
            c.list.pop_transform();
        }
        static constexpr Hint kHints[]{{Pad::cross, TR("Select")}, {Pad::square, TR("Go offline")},
                                       {Pad::circle, TR("Back")}, {Pad::l1, TR("Sections"), Pad::r1}};
        draw_footer(c, kHints, 4);
        return;
    }
    if (rooms_.status.phase == Phase::Connected) {
        // In a room: its members are at the right; here, the way out.
        const Rect row{x, kPane.y, kPane.w, 172};
        plate(c, tile_plate(), row, 1.0f);
        icon(c, Icon::multiplayer, row.x + 76, row.y + 86, 64, t.accent_pale);
        {
            const Heavy heavy(c);
            text_fit(c, rooms_.status.room, row.x + 148, baseline(row.y + 40, 44, t.size_heading), t.size_heading,
                     t.title, row.w - 148 - 40);
        }
        text_shrink(c, tr("Leave room"), row.x + 148, baseline(row.y + 94, 32, 22), 22, t.accent_pale, row.w - 148 - 40);
        static constexpr Hint kHints[]{{Pad::updown, TR("Browse")}, {Pad::cross, TR("Leave room")},
                                       {Pad::circle, TR("Back")}};
        draw_footer(c, kHints, 3);
        return;
    }
    if (rooms_.page == RoomPage::public_rooms && rooms_.status.phase != Phase::Connecting &&
        rooms_.status.phase != Phase::Disconnecting) {
        draw_public_rooms(c, kPane);
        static constexpr Hint kHints[]{{Pad::cross, TR("Select")}, {Pad::l1, TR("Page"), Pad::r1},
                                       {Pad::triangle, TR("Refresh")}, {Pad::circle, TR("Back")}};
        draw_menu_hints(c, kHints, 4, layout::kLeft, layout::kFooter, t.copy, layout::kWidth);
        return;
    }
    // The private room's form (also what shows while a room is being joined or left).
    const bool idle = rooms_.status.phase == Phase::Idle || rooms_.status.phase == Phase::Failed;
    const char* labels[]{TR("Room address"), TR("UDP port"), TR("Nickname"), TR("Password"),
                         idle ? TR("Join room") : TR("Leave / cancel")};
    const std::string values[]{rooms_.connection.host, std::to_string(rooms_.connection.port),
        rooms_.connection.nickname, rooms_.connection.password.empty() ? "" : "********", ""};
    for (int row = 0; row < 5; ++row) {
        const Rect rect{x, kPane.y + 94.0f * row, kPane.w, 84};
        const float f = row == rooms_.row ? 1.0f : 0.0f;
        if (row == 4) {
            // The form's action, as a button.
            if (idle) primary_button(c, {rect.x, rect.y + 8, 420, 76}, tr(labels[row]), translate_hint(Pad::cross), f, nav_.press);
            else secondary_button(c, {rect.x, rect.y + 8, 420, 76}, tr(labels[row]), translate_hint(Pad::cross), f, nav_.press);
            continue;
        }
        plate(c, row_plate(), rect, f);
        const float shown = text_fit(c, values[row], rect.x + rect.w - 28, baseline(rect.y, 84, t.size_text),
                                     t.size_text, t.accent_pale, rect.w * 0.6f, Align::right);
        text_shrink(c, tr(labels[row]), rect.x + 28, baseline(rect.y, 84, t.size_text), t.size_text,
                    f > 0 ? t.title : t.value, rect.w - 56 - shown - 24);
    }
    const std::string words = !message_.empty() && message_age_ < 6 ? message_ : std::string{};
    if (!words.empty())
        notice_block(c, words, x, baseline(kPane.y + 94.0f * 5 + 16, 28, t.size_small), t.size_small, 28,
                     message_warning_ ? t.warning : t.accent_pale, kPane.w, 2, message_warning_);
    static constexpr Hint kHints[]{{Pad::cross, TR("Select")}, {Pad::square, TR("Go offline")},
                                   {Pad::circle, TR("Back")}};
    draw_menu_hints(c, kHints, 3, layout::kLeft, layout::kFooter, t.copy, layout::kWidth);
}
} // namespace pe::ui
