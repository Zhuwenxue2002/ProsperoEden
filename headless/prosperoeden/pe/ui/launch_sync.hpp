// ProsperoEden - Before-game save synchronization shared by both launchers.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pe/ui/services.hpp"

#include <string>

namespace pe::ui
{

enum class SyncAnswer
{
    keep_console,
    take_server,
    change_nothing,
    play_anyway,
    try_again,
    back,
    understood,
};

class LaunchSync
{
  public:
    explicit LaunchSync(SaveService &service) : service_(service) {}

    const std::string &file() const { return file_; }

    bool prepare(const std::string &file)
    {
        file_ = file;
        started_ = false;
        return service_.save_sync_wanted(file_);
    }

    void cancel()
    {
        service_.stop_save_sync();
        file_.clear();
        started_ = false;
    }

    // The previous game's upload (including a conflict) owns the worker until it ends.
    // Keep the completion snapshot for the pack API even after releasing the worker.
    bool advance(SaveSync &status)
    {
        if (!started_)
        {
            if (status.stage == SaveSyncStage::working || status.stage == SaveSyncStage::conflict)
                return false;
            start();
            status = service_.save_sync();
        }
        if (!status.before || status.stage != SaveSyncStage::done)
            return false;
        service_.end_save_sync();
        return true;
    }

    enum class Result { unavailable, waiting, ready, dismissed };

    // The built-in dialog tracks the immediate state between polls. Packs query it separately.
    Result answer(SaveSyncStage stage, SyncAnswer answer, SaveSync *display = nullptr)
    {
        if (stage == SaveSyncStage::conflict)
        {
            SaveChoice choice;
            switch (answer)
            {
            case SyncAnswer::keep_console: choice = SaveChoice::console; break;
            case SyncAnswer::take_server: choice = SaveChoice::server; break;
            case SyncAnswer::change_nothing: choice = SaveChoice::neither; break;
            default: return Result::unavailable;
            }
            service_.choose_save_data(choice);
            if (display)
                display->stage = SaveSyncStage::working;
            return Result::waiting;
        }

        if (stage != SaveSyncStage::failed)
            return Result::unavailable;
        const bool dismiss = answer == SyncAnswer::back || answer == SyncAnswer::understood;
        if (!dismiss && (file_.empty() || (answer != SyncAnswer::play_anyway && answer != SyncAnswer::try_again)))
            return Result::unavailable;

        service_.end_save_sync();
        if (display)
            *display = service_.save_sync();
        if (dismiss)
            return Result::dismissed;
        if (answer == SyncAnswer::play_anyway)
            return Result::ready;

        start();
        if (display)
            *display = service_.save_sync();
        return Result::waiting;
    }

  private:
    void start()
    {
        service_.start_save_sync(file_, true);
        started_ = true;
    }

    SaveService &service_;
    std::string file_;
    bool started_ = false;
};

} // namespace pe::ui
