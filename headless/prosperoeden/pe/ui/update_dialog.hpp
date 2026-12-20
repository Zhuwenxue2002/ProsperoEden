// ProsperoEden - Update installation, release note layout and notification state.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pe/ui/navigation.hpp"
#include "pe/ui/services.hpp"
#include "pe/ui/widgets.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace pe::ui
{

struct ReleaseNotes
{
    // The release notes, laid out: one entry per drawn line, and the boxes behind callouts.
    struct NoteLine
    {
        std::string text;
        float y = 0.0f;      // from the top of the text
        float height = 0.0f; // the line's pitch
        float size = 0.0f;
        Color color{};
        float indent = 0.0f;
        bool bullet = false; // the first line of a list item
    };
    struct NoteBox
    {
        float top = 0.0f;
        float bottom = 0.0f;
        bool warning = false;
    };
    std::vector<NoteLine> lines;
    std::vector<NoteBox> boxes;
    float height = 0.0f;   // the whole text's height
    bool laid_out = false;
    bool large = false;    // laid out for Larger text
    float destination = 0.0f;   // where the scroll is going
    tween::Spring scroll;  // where it is
    tween::Spring bounce;  // the give at either end

    void layout(Canvas &c, const UpdateOffer &offer);
    float window() const;
    float max_scroll() const;
    bool move(float by);
    void reset();
    void update(float dt);
};

enum class UpdateStage : std::uint8_t { offer, notes, working, cancelling, closing, failed };

struct UpdateDialog
{
    UpdateOffer offer;
    std::string version;
    NoticeTimer notice;
    bool waiting = false;
    UpdateStage stage = UpdateStage::offer;
    float stage_time = 0.0f;
    int choice = 0;
    tween::Spring choice_x;
    tween::Spring height;
    UpdateStatus status;
    tween::Spring fraction;
    float spin = 0.0f;
    float rate = 0.0f; // smoothed bytes per second
    ReleaseNotes notes;

    void accept(const UpdateOffer &next, bool notices);
    bool poll_offer(UpdateService &service, bool notices, bool first_start);
    void open();
    void show_notes(bool show);
    bool begin(UpdateService &service);
    void cancel(UpdateService &service);

    enum class Event { none, cancelled, failed, applying, close_app };
    Event advance(UpdateService &service, float dt, bool visible);

  private:
    void select(int index);
    void fail();
    void measure_progress(float dt);
    std::uint64_t rate_done = 0;
    float rate_wait = 0.0f;
};

} // namespace pe::ui
