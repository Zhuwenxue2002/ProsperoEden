// ProsperoEden - The built-in launcher's save questions and post-game notice.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pe/ui/launch_sync.hpp"
#include "pe/ui/navigation.hpp"
#include "pe/ui/widgets.hpp"

#include <span>
#include <string>

namespace pe::ui
{

struct SaveSyncDialog
{
    explicit SaveSyncDialog(SaveService &service) : launch(service) {}

    bool prepare(const std::string &file, const std::string &name, const std::string &art);
    bool due(float dt);
    std::span<const SyncAnswer> answers() const;
    bool refresh_rows(SaveSyncStage previous);
    void show_notice();

    LaunchSync launch;
    SaveSync status;
    bool launching = false;
    std::string title;
    std::string cover;
    ListView rows;
    float elapsed = 0.0f;
    SaveSync notice;
    NoticeTimer timer;

  private:
    float wait_ = 0.0f;
};

} // namespace pe::ui
