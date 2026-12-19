// SPDX-License-Identifier: GPL-3.0-or-later
#include "eden_services.h"

#include "radio_input.h"
#include "settings_store.h"
#include "update_notice.h"
#include "version.h"
#include "../system_keyboard.h"

import network;
import common;

#include <ctime>
#include <stdexcept>

std::string EdenServices::clock() {
    const std::time_t now = std::time(nullptr);
    char label[32]{};
    if (const std::tm* local = std::localtime(&now))
        (void)std::strftime(label, sizeof(label), "%H:%M", local);
    return label;
}

unsigned EdenServices::controllers() { return radio_input_controllers(); }
void EdenServices::vibration_pulse(int percent) {
    if (percent > 0) radio_input_pulse(static_cast<unsigned>(percent));
}

std::string EdenServices::version() {
    // "01.000.040" reads as v1.000.040.
    const char* text = Eden::kAppVersion;
    while (text[0] == '0' && text[1] != '.' && text[1] != '\0') ++text;
    return std::string("v") + text;
}

bool EdenServices::take_update(pe::ui::UpdateOffer* offer) {
    Eden::UpdateNotice::Offer found;
    if (!Eden::UpdateNotice::Take(&found)) return false;
    offer->version = found.version;
    offer->size = found.size;
    offer->installable = found.installable;
    offer->notes = found.notes;
    offer->notes_truncated = found.notes_truncated;
    return true;
}

bool EdenServices::start_update() { return Eden::UpdateNotice::Begin(); }

pe::ui::UpdateStatus EdenServices::update_status() {
    const Eden::UpdateNotice::Progress progress = Eden::UpdateNotice::Poll();
    pe::ui::UpdateStatus status;
    status.phase = static_cast<pe::ui::UpdatePhase>(progress.phase);  // the same order
    status.done = progress.done;
    status.total = progress.total;
    status.error = progress.error;
    return status;
}

void EdenServices::cancel_update() { Eden::UpdateNotice::Cancel(); }

bool EdenServices::apply_update() { return Eden::UpdateNotice::Apply(); }

void EdenServices::finish_update() { Eden::UpdateNotice::Finish(); }

Eden::Multiplayer::Snapshot EdenServices::room_status() { return rooms_.GetSnapshot(); }
Eden::Multiplayer::RoomDirectory EdenServices::public_rooms(const std::atomic<bool>& stop) {
    return Eden::Multiplayer::FetchRoomDirectory(Network::network_version, stop);
}
Eden::Multiplayer::Connection EdenServices::room_connection() {
    auto result = Eden::LoadRoomConnection();
    if (result.nickname.empty()) result.nickname = "PlayerPS5";
    return result;
}
bool EdenServices::connect_room(const Eden::Multiplayer::Connection& connection) {
    if (!Eden::SaveRoomConnection(connection)) return false;
    return rooms_.Connect(connection);
}
void EdenServices::remember_room(const Eden::Multiplayer::Connection& connection, bool private_room) {
    if (private_room) {
        (void)Eden::SaveRoomConnection(connection);
        return;
    }
    auto saved = Eden::LoadRoomConnection();
    if (saved.nickname == connection.nickname) return;
    saved.nickname = connection.nickname;
    (void)Eden::SaveRoomConnection(saved);
}
bool EdenServices::connect_public_room(const Eden::Multiplayer::Connection& connection) {
    remember_room(connection, false);
    return rooms_.Connect(connection);
}
void EdenServices::leave_room() { rooms_.Leave(); }
bool EdenServices::can_launch_game() {
    const auto phase = rooms_.GetSnapshot().phase;
    return phase == Eden::Multiplayer::Phase::Idle || phase == Eden::Multiplayer::Phase::Connected;
}
std::optional<std::string> EdenServices::room_text(int field, const std::string& initial,
                                                const std::atomic<bool>& stop) {
    if (field < 0 || field > 3) return std::nullopt;
    const char16_t* titles[]{u"Room address", u"UDP port", u"Nickname", u"Room password"};
    const std::size_t limits[]{253, 5, 20, 128};
    Eden::TextRequest request;
    request.title = titles[field];
    request.initial = Common::UTF8ToUTF16(initial);
    request.max_length = limits[field];
    request.numbers = field == 1;
    request.password = field == 3;
    const auto answer = Eden::AskSystemKeyboard(request, stop);
    if (answer.outcome == Eden::TextOutcome::unavailable)
        throw std::runtime_error("The system keyboard is unavailable");
    if (answer.outcome != Eden::TextOutcome::accepted) return std::nullopt;
    return Common::UTF16ToUTF8(answer.text);
}

std::optional<std::int64_t> EdenServices::ask_seed(std::int64_t current, const std::atomic<bool>& stop) {
    Eden::TextRequest request;
    request.title = u"RNG seed";
    request.initial = Common::UTF8ToUTF16(current >= 0 ? std::to_string(current) : std::string{});
    request.max_length = 10;  // 4294967295
    request.numbers = true;
    const auto answer = Eden::AskSystemKeyboard(request, stop);
    if (answer.outcome == Eden::TextOutcome::unavailable)
        throw std::runtime_error("The system keyboard is unavailable");
    if (answer.outcome != Eden::TextOutcome::accepted) return std::nullopt;
    return Eden::RngSeedFromText(Common::UTF16ToUTF8(answer.text));
}

bool EdenServices::load_image(const std::string& path, pe::gfx::Image* image) {
    // Covers have full paths; the launcher's own art is named from its ui folder.
    return pe::gfx::load_tga(!path.empty() && path[0] == '/' ? path : Eden::AppFile("ui/" + path), image);
}
