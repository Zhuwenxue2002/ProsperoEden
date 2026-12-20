// ProsperoEden - Download queue, server selection and save pairing pages.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pe/audio/sounds.hpp"
#include "pe/ui/qr_code.hpp"
#include "pe/ui/services.hpp"
#include "pe/ui/widgets.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pe::ui
{

struct DownloadsPage
{
    explicit DownloadsPage(RemoteService &service) : service_(service) {}

    void initialize();
    void open();
    void refresh();
    bool poll(float dt); // the requested lists have come in
    int row_count() const;
    void reset_rows(int selected);
    const Download *find(const std::string &key) const;
    static int source_index(const Game &game, const Download &download);
    bool cancel(const std::string &key);
    void follow(const Game &game);
    bool update_progress(float dt); // the followed game has left the queue

    Sources sources;
    std::vector<Download> queue;
    ListView rows;
    bool refreshing = false;
    bool rescan = false;

    Game choice;
    bool play_choice = false;
    ListView choices;

    Game current;
    std::string file;
    bool following = false;
    tween::Spring fraction;
    float elapsed = 0.0f;

  private:
    RemoteService &service_;
    std::uint64_t generation_ = 0; // the sources as the library last saw them
    float wait_ = 0.0f;
};

struct PairingPage
{
    explicit PairingPage(SaveService &service) : service_(service) {}

    void open();
    void refresh(float dt, bool visible);
    bool begin(int profile_index, int server_index);
    std::optional<audio::Cue> poll(float dt);
    bool finish();

    SaveSyncSetup setup;
    std::vector<PairServer> servers;
    ListView rows;
    bool choosing = false;
    int profile = 0;
    int server = 0;
    int unlink_armed = -1;
    PairingStatus status;
    float elapsed = 0.0f;
    QrCode qr;

  private:
    SaveService &service_;
    float refresh_wait_ = 1000.0f; // read at once when Settings first shows
    float poll_wait_ = 0.0f;
    std::string qr_address_;
};

} // namespace pe::ui
