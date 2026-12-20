// ProsperoEden - Launcher: a newer release of the app. The offer (Update now / What's new / Skip)
// each time the app opens while one is listed; the release notes in a view of their own; then a
// ring fills while it downloads and unpacks, and ProsperoEden closes for the update helper to
// replace its files.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pe/ui/launcher.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pe::ui
{

using audio::Cue;

namespace
{

// The panel with buttons; while the update works it is shorter, and with the notes taller; it
// stays centred.
constexpr Rect kPanel{560.0f, 196.0f, 800.0f, 688.0f};
constexpr float kUpdateNoticeSeconds = 10.0f;
constexpr float kWorkingHeight = 604.0f;
constexpr float kNotesHeight = 864.0f;
constexpr float kCenterX = 960.0f;
// The badge and the ring, under the top of the panel.
constexpr float kRingY = 384.0f;
constexpr float kRingRadius = 96.0f;
constexpr float kRingWidth = 10.0f;
// The buttons, side by side across the same width, two or three of them.
constexpr float kButtonsTop = 704.0f;
constexpr float kButtonHeight = 76.0f;
constexpr float kButtonsLeft = 612.0f;
constexpr float kButtonsWidth = 696.0f;
constexpr float kButtonGap = 16.0f;
// The notes view: the text's window, under the title and above the buttons.
constexpr float kNotesLeft = kPanel.x + 64.0f;
constexpr float kNotesWidth = kPanel.w - 128.0f - 18.0f; // room for the scrollbar
constexpr float kNotesTop = kPanel.y + 132.0f;
constexpr float kNotesBottomRoom = 214.0f;               // buttons and hints under the window
// How long "closes now" shows before the app closes.
constexpr float kClosingSeconds = 3.0f;
constexpr float kPi = 3.14159265f;

std::string fill_text(std::string_view pattern, const std::string &value)
{
    return fill(pattern, {value});
}

std::string megabytes(std::uint64_t bytes)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

// One button's place when `count` share the row.
Rect button_rect(int count, float index, float top)
{
    const float width = (kButtonsWidth - kButtonGap * static_cast<float>(count - 1)) / static_cast<float>(count);
    return {kButtonsLeft + (width + kButtonGap) * index, top, width, kButtonHeight};
}

// The UTF-8 sequence starting at text[at]: its length in bytes.
std::size_t glyph_length(std::string_view text, std::size_t at)
{
    const auto lead = static_cast<unsigned char>(text[at]);
    const std::size_t length = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    return std::min(length, text.size() - at);
}

// Text broken into lines no wider than `width`: at spaces, and inside a word (between whole
// characters) only when the word alone is wider, as a long link or text without spaces is.
std::vector<std::string> wrap(Canvas &c, std::string_view text, float size, float width)
{
    std::vector<std::string> lines;
    std::string line;
    std::size_t at = 0;
    while (at < text.size())
    {
        const std::size_t space = text.find(' ', at);
        const std::string_view word = text.substr(at, space == std::string_view::npos ? std::string_view::npos : space - at);
        at = space == std::string_view::npos ? text.size() : space + 1;
        if (word.empty())
            continue;
        const std::string joined = line.empty() ? std::string{word} : line + " " + std::string{word};
        if (text_width(c, joined, size) <= width)
        {
            line = joined;
            continue;
        }
        if (!line.empty())
            lines.push_back(std::move(line));
        line.clear();
        if (text_width(c, word, size) <= width)
        {
            line = std::string{word};
            continue;
        }
        for (std::size_t i = 0; i < word.size();)
        {
            const std::size_t length = glyph_length(word, i);
            const std::string longer = line + std::string{word.substr(i, length)};
            if (!line.empty() && text_width(c, longer, size) > width)
            {
                lines.push_back(std::move(line));
                line = std::string{word.substr(i, length)};
            }
            else
            {
                line = longer;
            }
            i += length;
        }
    }
    if (!line.empty())
        lines.push_back(std::move(line));
    return lines;
}

bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

} // namespace

void ReleaseNotes::layout(Canvas &c, const UpdateOffer &offer)
{
    // Laid out once per text size (Larger text changes it).
    if (laid_out && large == look().large_text)
        return;
    laid_out = true;
    large = look().large_text;
    lines.clear();
    boxes.clear();

    float y = 0.0f;
    bool gap_before = false;
    const std::string &all = offer.notes;
    std::size_t at = 0;
    while (at <= all.size())
    {
        const std::size_t end = std::min(all.find('\n', at), all.size());
        std::string_view line = std::string_view{all}.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r'))
            line.remove_suffix(1);
        if (line.empty())
        {
            gap_before = !lines.empty();
            if (end >= all.size())
                break;
            continue;
        }
        // What the line is: a list item, a callout (the catalog turns GitHub's "> [!WARNING]"
        // boxes into "Warning: ..."), a heading (short, without closing punctuation) or text.
        const bool bullet = starts_with(line, "- ");
        if (bullet)
            line.remove_prefix(2);
        const bool warning = !bullet && (starts_with(line, "Warning:") || starts_with(line, "Caution:") ||
                                         starts_with(line, "Important:"));
        const bool note = !bullet && (starts_with(line, "Note:") || starts_with(line, "Tip:"));
        const char last = line.back();
        const bool heading = !bullet && !warning && !note && line.size() <= 48 && last != '.' && last != ':' &&
                             last != '!' && last != '?' && last != ',' && last != ';' && last != ')';

        const float size = heading ? th().size_text : th().size_small;
        const float pitch = std::round(text_size(size) * (heading ? 1.45f : 1.6f));
        const Color color = heading ? th().title : th().body;
        const bool boxed = warning || note;
        const float indent = bullet ? 30.0f : boxed ? 26.0f : 0.0f;
        const float width = kNotesWidth - indent - (boxed ? 22.0f : 0.0f);

        if (!lines.empty())
            y += heading ? 22.0f : boxed ? 18.0f : gap_before ? 14.0f : bullet ? 4.0f : 8.0f;
        gap_before = false;
        const float block_top = y;
        if (boxed)
            y += 14.0f;
        const std::vector<std::string> pieces = wrap(c, line, size, width);
        for (std::size_t i = 0; i < pieces.size(); ++i)
        {
            NoteLine out;
            out.text = pieces[i];
            out.y = y;
            out.height = pitch;
            out.size = size;
            out.color = color;
            out.indent = indent;
            out.bullet = bullet && i == 0;
            lines.push_back(std::move(out));
            y += pitch;
        }
        if (boxed)
        {
            y += 14.0f;
            boxes.push_back({block_top, y, warning});
        }
        if (end >= all.size())
            break;
    }
    if (offer.notes_truncated)
    {
        y += 20.0f;
        NoteLine out;
        out.text = tr("The rest is on the app's page on homebrew.page.");
        out.y = y;
        out.height = std::round(text_size(th().size_small) * 1.6f);
        out.size = th().size_small;
        out.color = th().meta;
        lines.push_back(out);
        y += out.height;
    }
    height = y;
}

float ReleaseNotes::window() const
{
    return std::max(120.0f, kNotesHeight - (kNotesTop - kPanel.y) - kNotesBottomRoom);
}

float ReleaseNotes::max_scroll() const
{
    return std::max(0.0f, height - window());
}

bool ReleaseNotes::move(float by)
{
    const float target = std::clamp(destination + by, 0.0f, max_scroll());
    if (target == destination)
    {
        // Already at that end: the text gives a little and comes back.
        bounce.value = by > 0.0f ? 18.0f : -18.0f;
        bounce.velocity = 0.0f;
        return false;
    }
    destination = target;
    return true;
}

void ReleaseNotes::reset()
{
    destination = 0.0f;
    scroll.snap(0.0f);
    bounce.snap(0.0f);
}

void ReleaseNotes::update(float dt)
{
    scroll.target = destination;
    scroll.update(dt, look().reduce_motion ? 60.0f : 15.0f);
    bounce.target = 0.0f;
    bounce.update(dt, 16.0f);
}

void UpdateDialog::accept(const UpdateOffer &next, bool notices)
{
    offer = next;
    version = next.version;
    notes.laid_out = false;
    waiting = next.installable && notices;
}

bool UpdateDialog::poll_offer(UpdateService &service, bool notices, bool first_start)
{
    if (waiting || notice.left > 0.0f || !offer.version.empty())
        return false;
    UpdateOffer next;
    if (!service.take_update(&next) || next.version.empty())
        return false;

    // Offers handed over by a launcher pack keep their display text. Only the live check
    // strips a leading 'v'. About also shows the version when notices are off.
    const std::string &newer = next.version;
    version = newer.size() > 1 && (newer[0] == 'v' || newer[0] == 'V') ? newer.substr(1) : newer;
    if (!notices)
        return false;
    if (next.installable && first_start)
    {
        offer = std::move(next);
        notes.laid_out = false;
        waiting = true;
        return false;
    }
    notice.left = kUpdateNoticeSeconds;
    return true;
}

void UpdateDialog::select(int index)
{
    choice = index;
    choice_x.snap(static_cast<float>(index));
}

void UpdateDialog::open()
{
    waiting = false;
    stage = UpdateStage::offer;
    stage_time = 0.0f;
    select(0);
    height.snap(kPanel.h);
}

void UpdateDialog::show_notes(bool show)
{
    if (show)
    {
        stage = UpdateStage::notes;
        stage_time = 0.0f;
        notes.reset();
        select(0);
    }
    else
    {
        // Return to What's new with the ring nearly full.
        stage = UpdateStage::offer;
        stage_time = 0.6f;
        select(1);
    }
}

void UpdateDialog::fail()
{
    stage = UpdateStage::failed;
    stage_time = 0.0f;
    select(0);
}

bool UpdateDialog::begin(UpdateService &service)
{
    status = {};
    fraction.snap(0.0f);
    rate = 0.0f;
    rate_done = 0;
    rate_wait = 0.0f;
    stage_time = 0.0f;
    if (service.start_update())
    {
        stage = UpdateStage::working;
        return true;
    }
    fail();
    status.error = "The update helper could not start";
    return false;
}

void UpdateDialog::cancel(UpdateService &service)
{
    service.cancel_update();
    stage = UpdateStage::cancelling;
    stage_time = 0.0f;
}

void UpdateDialog::measure_progress(float dt)
{
    if (status.total > 0)
        fraction.target = static_cast<float>(static_cast<double>(status.done) / static_cast<double>(status.total));
    else if (status.phase == UpdatePhase::unpacking)
        fraction.target = 1.0f;

    // Sample twice a second and smooth the speed used for the time remaining.
    rate_wait += dt;
    if (status.phase == UpdatePhase::downloading && rate_wait >= 0.5f)
    {
        const float now = status.done >= rate_done ? static_cast<float>(status.done - rate_done) / rate_wait : 0.0f;
        rate = rate <= 0.0f ? now : rate * 0.75f + now * 0.25f;
        rate_done = status.done;
        rate_wait = 0.0f;
    }
}

UpdateDialog::Event UpdateDialog::advance(UpdateService &service, float dt, bool visible)
{
    choice_x.target = static_cast<float>(choice);
    choice_x.update(dt, th().cursor_spring);
    if (!visible)
        return Event::none;
    const bool buttons = stage == UpdateStage::offer || stage == UpdateStage::failed;
    height.target = stage == UpdateStage::notes ? kNotesHeight : buttons ? kPanel.h : kWorkingHeight;
    height.update(dt, 13.0f);
    stage_time += dt;
    spin += dt;
    notes.update(dt);

    if (stage == UpdateStage::working || stage == UpdateStage::cancelling)
    {
        status = service.update_status();
        if (status.phase == UpdatePhase::cancelled)
        {
            service.finish_update();
            return Event::cancelled;
        }
        if (status.phase == UpdatePhase::failed)
        {
            service.finish_update();
            fail();
            return Event::failed;
        }
        if (status.phase == UpdatePhase::ready && stage == UpdateStage::working)
        {
            if (!service.apply_update())
            {
                service.finish_update();
                fail();
                status.error = "The update helper did not answer";
                return Event::failed;
            }
            stage = UpdateStage::closing;
            stage_time = 0.0f;
            fraction.target = 1.0f;
            return Event::applying;
        }
        measure_progress(dt);
    }
    fraction.update(dt, 9.0f);
    // Give the player time to read the message before the helper takes over.
    return stage == UpdateStage::closing && stage_time >= kClosingSeconds ? Event::close_app : Event::none;
}

void Launcher::update_release(float dt)
{
    if (selected_game_.empty() && release_.poll_offer(services_, prefs_.update_notices, first_start_))
        cue(Cue::notify);
    if (release_.waiting && dialogs_.active() == Modal::none && dialogs_.shown() == Modal::none &&
        !nav_.transition.running && selected_game_.empty() && intro_ > 1.2f)
    {
        release_.open();
        nav_.rail_focus = false;
        dialogs_.show(Modal::update);
        message_.clear();
        cue(Cue::notify);
    }

    using Event = UpdateDialog::Event;
    switch (release_.advance(services_, dt, dialogs_.shown() == Modal::update))
    {
    case Event::cancelled:
        dialogs_.close();
        cue(Cue::modal_close);
        break;
    case Event::failed:
        cue(Cue::error);
        break;
    case Event::applying:
        cue(Cue::saved);
        break;
    case Event::close_app:
        done_ = true;
        break;
    case Event::none:
        break;
    }
    release_.notice.update(dt);
}

void Launcher::begin_update()
{
    cue(release_.begin(services_) ? Cue::select : Cue::error);
}

void Launcher::show_notes(bool show)
{
    release_.show_notes(show);
    cue(show ? Cue::open : Cue::back);
}

void Launcher::scroll_notes(float by)
{
    if (release_.notes.move(by))
        cue(Cue::focus);
}

void Launcher::draw_update_notice(Canvas &c)
{
    const float shown = tween::clamp01(release_.notice.slide.value);
    if (shown <= 0.01f || release_.version.empty())
        return;
    gfx::DrawList &list = c.list;
    const Theme &t = th();
    // Top right, over whatever the menu shows; it comes in from the right edge.
    const Rect card{1344.0f, 44.0f, 480.0f, 108.0f};
    list.push_opacity(shown);
    list.push_transform(1.0f, 0.0f, 0.0f, (1.0f - shown) * 72.0f * motion(), 0.0f);
    glass(c, card, t.radius_card, t.panel.with_alpha(0.97f), t.accent.with_alpha(0.55f), 1.4f);
    // A mark at the left: a disc of the accent with an arrow up.
    const float cx = card.x + 48.0f;
    const float cy = card.y + 50.0f;
    list.circle(cx, cy, 22.0f, t.accent);
    list.line(cx, cy + 9.0f, cx, cy - 9.0f, 2.8f, t.on_accent);
    list.line(cx - 8.0f, cy - 2.0f, cx, cy - 10.0f, 2.8f, t.on_accent);
    list.line(cx + 8.0f, cy - 2.0f, cx, cy - 10.0f, 2.8f, t.on_accent);
    {
        const Heavy heavy(c, 0.6f);
        text_shrink(c, tr("Update available"), card.x + 88.0f, baseline(card.y + 18.0f, 34.0f, t.size_text),
                    t.size_text, t.title, card.w - 112.0f);
    }
    text_shrink(c, fill(tr("Version {0} is on homebrew.page"), {release_.version}), card.x + 88.0f,
                baseline(card.y + 54.0f, 30.0f, t.size_small), t.size_small, t.copy, card.w - 112.0f);
    // The time it has left.
    const float left = tween::clamp01(release_.notice.left / kUpdateNoticeSeconds);
    list.rounded_rect({card.x + 22.0f, card.y + card.h - 12.0f, (card.w - 44.0f) * left, 3.0f}, 1.5f,
                      t.accent.with_alpha(0.8f));
    list.pop_transform();
    list.pop_opacity();
}

void Launcher::press_update(Key key)
{
    const bool has_notes = !release_.offer.notes.empty();
    switch (release_.stage)
    {
    case UpdateStage::offer:
    case UpdateStage::failed:
    {
        // The offer has What's new between its buttons when the release has notes.
        const bool notes_button = release_.stage == UpdateStage::offer && has_notes;
        const int count = notes_button ? 3 : 2;
        if (key == Key::left || key == Key::right)
        {
            const int choice = std::clamp(release_.choice + (key == Key::right ? 1 : -1), 0, count - 1);
            if (choice != release_.choice)
            {
                release_.choice = choice;
                cue(Cue::focus);
            }
            return;
        }
        if (key == Key::triangle && notes_button)
            return show_notes(true);
        if (key == Key::cross && release_.choice == 0)
            return begin_update();
        if (key == Key::cross && notes_button && release_.choice == 1)
            return show_notes(true);
        if (key == Key::cross || key == Key::circle)
        {
            // Skipped: asked again the next time the app opens.
            dialogs_.close();
            cue(Cue::modal_close);
        }
        return;
    }
    case UpdateStage::notes:
    {
        const float line = std::round(text_size(th().size_small) * 1.6f);
        switch (key)
        {
        case Key::up:
        case Key::down:
            return scroll_notes((key == Key::down ? 3.0f : -3.0f) * line);
        case Key::l1:
        case Key::r1:
            return scroll_notes((key == Key::r1 ? 1.0f : -1.0f) * (release_.notes.window() - 2.0f * line));
        case Key::left:
        case Key::right:
        {
            const int choice = key == Key::right ? 1 : 0;
            if (choice != release_.choice)
            {
                release_.choice = choice;
                cue(Cue::focus);
            }
            return;
        }
        case Key::cross:
            return release_.choice == 0 ? begin_update() : show_notes(false);
        case Key::circle:
            return show_notes(false);
        default:
            return;
        }
    }
    case UpdateStage::working:
        if (key == Key::circle)
        {
            release_.cancel(services_);
            cue(Cue::back);
        }
        return;
    case UpdateStage::cancelling:
    case UpdateStage::closing:
        return;
    }
}

void Launcher::draw_notes(Canvas &c, float height)
{
    gfx::DrawList &list = c.list;
    release_.notes.layout(c, release_.offer);
    const float t = release_.stage_time;
    const float arrive = tween::cubic_out(t / 0.35f);

    // The title, with a small mark: a page with lines on it.
    list.push_opacity(arrive);
    list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - arrive) * 10.0f * motion());
    const float mark_x = kNotesLeft + 22.0f;
    const float mark_y = kPanel.y + 66.0f;
    list.circle(mark_x, mark_y, 24.0f, th().accent.with_alpha(0.16f));
    list.ring(mark_x, mark_y, 24.0f, 2.0f, th().accent.with_alpha(0.55f));
    for (int i = 0; i < 3; ++i)
    {
        const float ly = mark_y - 8.0f + 8.0f * static_cast<float>(i);
        list.line(mark_x - 9.0f, ly, mark_x + (i == 2 ? 3.0f : 9.0f), ly, 2.6f, th().accent);
    }
    text_shrink(c, fill_text(tr("What's new in version {0}"), release_.version), kNotesLeft + 64.0f,
                baseline(kPanel.y + 42.0f, 48.0f, th().size_heading), th().size_heading, th().title,
                kPanel.w - 128.0f - 64.0f);
    list.rounded_rect({kNotesLeft, kPanel.y + 112.0f, kPanel.w - 128.0f, 1.0f}, 0.0f, th().rule.with_alpha(0.9f));
    list.pop_transform();
    list.pop_opacity();

    // The text, in its window, moved by the scroll (and a little more at the ends).
    const float window = release_.notes.window();
    const Rect area{kNotesLeft - 6.0f, kNotesTop, kNotesWidth + 12.0f, window};
    const float scroll = release_.notes.scroll.value + release_.notes.bounce.value * 0.6f;
    list.push_clip(area);
    for (const auto &box : release_.notes.boxes)
    {
        const float top = kNotesTop + box.top - scroll;
        const float bottom = kNotesTop + box.bottom - scroll;
        if (bottom < area.y || top > area.y + area.h)
            continue;
        const Color accent = box.warning ? th().warning : th().accent;
        list.push_opacity(arrive);
        list.rounded_rect({kNotesLeft, top, kNotesWidth, bottom - top}, 14.0f, accent.with_alpha(0.09f));
        list.rounded_rect({kNotesLeft, top + 10.0f, 4.0f, bottom - top - 20.0f}, 2.0f, accent.with_alpha(0.85f));
        list.pop_opacity();
    }
    int shown = 0;
    for (const auto &line : release_.notes.lines)
    {
        const float top = kNotesTop + line.y - scroll;
        if (top + line.height < area.y || top > area.y + area.h)
            continue;
        // The lines first shown come in one after another.
        const float delay = 0.10f + 0.03f * static_cast<float>(std::min(shown++, 14));
        const float in = t > 1.2f ? 1.0f : tween::cubic_out((t - delay) / 0.32f);
        if (in <= 0.0f)
            continue;
        list.push_opacity(in);
        list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - in) * 14.0f * motion());
        if (line.bullet)
            list.circle(kNotesLeft + 11.0f, top + line.height * 0.5f, 3.6f, th().accent.with_alpha(0.9f));
        text(c, line.text, kNotesLeft + line.indent, baseline(top, line.height, line.size), line.size, line.color);
        list.pop_transform();
        list.pop_opacity();
    }
    list.pop_clip();

    // Soft edges where more text is above or below.
    const float max_scroll = release_.notes.max_scroll();
    const Color panel = th().panel;
    const float above = tween::clamp01(scroll / 40.0f);
    const float below = tween::clamp01((max_scroll - scroll) / 40.0f);
    if (above > 0.0f)
        list.gradient_rect({area.x, area.y, area.w, 36.0f}, 0.0f, panel.with_alpha(0.96f * above), panel.with_alpha(0.0f));
    if (below > 0.0f)
        list.gradient_rect({area.x, area.y + area.h - 44.0f, area.w, 44.0f}, 0.0f, panel.with_alpha(0.0f),
                           panel.with_alpha(0.96f * below));

    // The scrollbar: a track and a thumb that follows the scroll.
    if (max_scroll > 0.0f)
    {
        const float track_x = kNotesLeft + kNotesWidth + 14.0f;
        const float thumb = std::max(48.0f, window * window / release_.notes.height);
        const float place = tween::clamp01(scroll / max_scroll);
        list.push_opacity(arrive);
        list.rounded_rect({track_x, area.y, 4.0f, window}, 2.0f, th().panel_edge.with_alpha(0.22f));
        list.rounded_rect({track_x - 1.0f, area.y + (window - thumb) * place, 6.0f, thumb}, 3.0f,
                          th().accent.with_alpha(0.85f));
        list.pop_opacity();
    }

    // The buttons and the hints under the window.
    const float buttons_top = kPanel.y + height - 178.0f;
    list.push_opacity(arrive);
    for (int i = 0; i < 2; ++i)
        plate_rest(c, row_plate(), button_rect(2, static_cast<float>(i), buttons_top));
    plate_focus(c, row_plate(), button_rect(2, release_.choice_x.value, buttons_top), 1.0f - 0.25f * nav_.press);
    static constexpr const char *kLabels[] = {TR("Update now"), TR("Back")};
    for (int i = 0; i < 2; ++i)
    {
        const Rect r = button_rect(2, static_cast<float>(i), buttons_top);
        text_shrink(c, tr(kLabels[i]), r.x + r.w * 0.5f, baseline(r.y, r.h, th().size_text), th().size_text,
                    i == release_.choice ? th().title : th().value, r.w - 40.0f, Align::center);
    }
    static constexpr Hint kNotesHints[] = {{Pad::updown, TR("Scroll")},
                                           {Pad::l1, TR("Page"), Pad::r1},
                                           {Pad::cross, TR("Select")},
                                           {Pad::circle, TR("Back")}};
    draw_menu_hints(c, kNotesHints, 4, kPanel.x + 52.0f, kPanel.y + height - 50.0f, th().copy, kPanel.w - 104.0f);
    list.pop_opacity();
}

void Launcher::draw_update(Canvas &c, float open)
{
    gfx::DrawList &list = c.list;
    list.push_opacity(open);
    list.push_transform(1.0f - 0.04f * (1.0f - open) * motion(), kCenterX, 540.0f, 0.0f,
                        (1.0f - open) * 30.0f * motion());
    // Shorter while it works, taller with the notes: the content moves by half of the difference,
    // so the panel stays centred.
    const float height = std::clamp(release_.height.value, kWorkingHeight - 20.0f, kNotesHeight + 20.0f);
    const float lowered = (kPanel.h - height) * 0.5f;
    list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, lowered);
    glass(c, {kPanel.x, kPanel.y, kPanel.w, height}, 28.0f, th().panel.with_alpha(0.97f),
          th().accent.with_alpha(0.38f), 1.8f);
    const float hints = kPanel.y + height - 54.0f;

    if (release_.stage == UpdateStage::notes)
    {
        draw_notes(c, height);
        list.pop_transform();
        list.pop_transform();
        list.pop_opacity();
        return;
    }

    const float t = release_.stage_time;
    const float breathe = 0.5f + 0.5f * std::sin(c.time * 2.4f);
    const bool failed = release_.stage == UpdateStage::failed;
    const Color accent = failed ? th().warning : th().accent;

    // A soft glow behind the ring, breathing while it waits.
    list.shadow({kCenterX - kRingRadius, kRingY - kRingRadius, kRingRadius * 2.0f, kRingRadius * 2.0f},
                kRingRadius, 60.0f, accent.with_alpha(0.10f + 0.08f * breathe));
    list.circle(kCenterX, kRingY, kRingRadius - kRingWidth, th().base.with_alpha(0.55f));
    list.ring(kCenterX, kRingY, kRingRadius, kRingWidth, th().panel_edge.with_alpha(0.22f));

    const auto centred = [&](std::string_view value, float top, float line, float size, Color color)
    { text_shrink(c, value, kCenterX, baseline(top, line, size), size, color, kPanel.w - 96.0f, Align::center); };
    const auto buttons = [&](std::initializer_list<const char *> labels)
    {
        const int count = static_cast<int>(labels.size());
        for (int i = 0; i < count; ++i)
            plate_rest(c, row_plate(), button_rect(count, static_cast<float>(i), kButtonsTop));
        plate_focus(c, row_plate(), button_rect(count, release_.choice_x.value, kButtonsTop), 1.0f - 0.25f * nav_.press);
        int i = 0;
        for (const char *label : labels)
        {
            const Rect r = button_rect(count, static_cast<float>(i), kButtonsTop);
            text_shrink(c, tr(label), r.x + r.w * 0.5f, baseline(r.y, r.h, th().size_text), th().size_text,
                        i == release_.choice ? th().title : th().value, r.w - 32.0f, Align::center);
            ++i;
        }
    };

    switch (release_.stage)
    {
    case UpdateStage::offer:
    {
        // The ring fills once as the dialog rises, around an arrow that settles into its tray.
        const float fill = tween::cubic_out(t / 0.9f);
        arc(list, kCenterX, kRingY, kRingRadius, kRingWidth, -kPi * 0.5f, 2.0f * kPi * fill, accent);
        const float drop = (1.0f - tween::back_out(t / 0.7f)) * -26.0f * motion();
        const float bob = std::sin(c.time * 2.2f) * 3.0f * motion();
        const float ay = kRingY - 4.0f + drop + bob;
        list.line(kCenterX, ay - 30.0f, kCenterX, ay + 16.0f, 6.0f, accent);
        list.line(kCenterX - 18.0f, ay - 2.0f, kCenterX, ay + 16.0f, 6.0f, accent);
        list.line(kCenterX + 18.0f, ay - 2.0f, kCenterX, ay + 16.0f, 6.0f, accent);
        list.line(kCenterX - 30.0f, kRingY + 38.0f, kCenterX + 30.0f, kRingY + 38.0f, 6.0f, accent.with_alpha(0.85f));

        centred(tr("Update available"), 506.0f, 60.0f, th().size_display, th().title);
        centred(fill_text(tr("Version {0} is ready to install."), release_.version), 570.0f, 34.0f, th().size_text,
                th().value);
        if (release_.offer.size > 0)
            centred(fill_text(tr("Download size: {0}"), megabytes(release_.offer.size)), 606.0f, 30.0f, th().size_small,
                    th().accent_pale);
        centred(tr("Your games, saves and settings are kept."), 640.0f, 28.0f, th().size_small, th().copy);
        centred(tr("ProsperoEden closes to finish the update."), 668.0f, 28.0f, th().size_small, th().copy);
        if (release_.offer.notes.empty())
            buttons({TR("Update now"), TR("Skip")});
        else
            buttons({TR("Update now"), TR("What's new"), TR("Skip")});
        static constexpr Hint kOfferHints[] = {
            {Pad::leftright, TR("Navigate")}, {Pad::cross, TR("Select")}, {Pad::circle, TR("Skip")}};
        draw_menu_hints(c, kOfferHints, 3, kPanel.x + 52.0f, hints, th().copy, kPanel.w - 104.0f);
        break;
    }
    case UpdateStage::working:
    case UpdateStage::cancelling:
    {
        const UpdatePhase phase = release_.status.phase;
        const bool measured = phase == UpdatePhase::downloading && release_.status.total > 0 &&
                              release_.stage == UpdateStage::working;
        const float share = tween::clamp01(release_.fraction.value);
        if (measured)
        {
            arc(list, kCenterX, kRingY, kRingRadius, kRingWidth, -kPi * 0.5f, 2.0f * kPi * share, accent);
            // A bright head at the arc's end.
            const float a = -kPi * 0.5f + 2.0f * kPi * share;
            list.circle(kCenterX + kRingRadius * std::cos(a), kRingY + kRingRadius * std::sin(a), kRingWidth * 0.9f,
                        th().accent_pale.with_alpha(0.9f));
            const int percent = static_cast<int>(share * 100.0f + 0.5f);
            text(c, fill_text(tr("{0}%"), std::to_string(std::min(percent, 100))), kCenterX,
                 baseline(kRingY - 30.0f, 60.0f, th().size_display), th().size_display, th().title, Align::center);
        }
        else
        {
            // Waiting without a share: an arc that turns and breathes, and three dots.
            const float turn = release_.spin * 4.2f;
            const float sweep = kPi * (0.55f + 0.45f * std::sin(release_.spin * 2.1f));
            arc(list, kCenterX, kRingY, kRingRadius, kRingWidth, turn, sweep,
                release_.stage == UpdateStage::cancelling ? th().warning : accent);
            for (int i = 0; i < 3; ++i)
            {
                const float wave = 0.5f + 0.5f * std::sin(release_.spin * 6.0f - static_cast<float>(i) * 0.9f);
                list.circle(kCenterX - 26.0f + 26.0f * static_cast<float>(i), kRingY - wave * 8.0f * motion(), 7.0f,
                            th().accent_pale.with_alpha(0.35f + 0.6f * wave));
            }
        }

        const char *headline = release_.stage == UpdateStage::cancelling ? TR("Cancelling")
                               : phase == UpdatePhase::downloading      ? TR("Downloading")
                               : phase == UpdatePhase::unpacking        ? TR("Unpacking")
                                                                        : TR("Preparing");
        centred(tr(headline), 512.0f, 46.0f, th().size_heading, th().title);
        centred(fill_text(tr("Version {0}"), release_.version), 560.0f, 30.0f, th().size_small, th().copy);

        // The bar: the share, or a light running along it while there is none.
        const Rect bar{kPanel.x + 96.0f, 618.0f, kPanel.w - 192.0f, 8.0f};
        list.rounded_rect(bar, 4.0f, th().panel_edge.with_alpha(0.22f));
        if (measured || phase == UpdatePhase::unpacking)
        {
            list.rounded_rect({bar.x, bar.y, std::max(bar.h, bar.w * share), bar.h}, 4.0f, accent);
            // A sheen sliding over the filled part.
            const float sheen = std::fmod(release_.spin * 0.6f, 1.0f);
            const float sx = bar.x + bar.w * share * sheen;
            list.push_clip({bar.x, bar.y, bar.w * share, bar.h});
            list.rounded_rect({sx - 40.0f, bar.y, 80.0f, bar.h}, 4.0f, th().accent_pale.with_alpha(0.45f));
            list.pop_clip();
        }
        else
        {
            const float run = std::fmod(release_.spin * 0.8f, 1.4f) - 0.2f;
            list.push_clip(bar);
            list.rounded_rect({bar.x + bar.w * run - 90.0f, bar.y, 180.0f, bar.h}, 4.0f, accent.with_alpha(0.8f));
            list.pop_clip();
        }

        // Bytes, and the time left once the speed is known.
        if (measured)
        {
            std::string line = megabytes(release_.status.done) + "  /  " + megabytes(release_.status.total);
            if (release_.rate > 1.0f && release_.stage_time > 1.5f && release_.status.total > release_.status.done)
            {
                const float seconds =
                    static_cast<float>(release_.status.total - release_.status.done) / release_.rate;
                const int whole = std::max(1, static_cast<int>(std::ceil(seconds)));
                line += "  ·  ";
                line += whole < 90 ? fill_text(tr("About {0} s left"), std::to_string(whole))
                                   : fill_text(tr("About {0} min left"), std::to_string((whole + 59) / 60));
            }
            centred(line, 646.0f, 32.0f, th().size_small, th().accent_pale);
        }
        if (release_.stage == UpdateStage::working)
        {
            static constexpr Hint kWorkingHints[] = {{Pad::circle, TR("Cancel")}};
            draw_menu_hints(c, kWorkingHints, 1, kPanel.x + 52.0f, hints, th().copy, kPanel.w - 104.0f);
        }
        break;
    }
    case UpdateStage::closing:
    {
        // The ring closes, then a tick draws itself and the badge pops.
        arc(list, kCenterX, kRingY, kRingRadius, kRingWidth, -kPi * 0.5f, 2.0f * kPi, accent);
        const float pop = tween::back_out(t / 0.5f);
        list.push_transform(0.6f + 0.4f * pop, kCenterX, kRingY, 0.0f, 0.0f);
        list.circle(kCenterX, kRingY, kRingRadius - kRingWidth - 10.0f, accent.with_alpha(0.16f));
        const float stroke = tween::cubic_out((t - 0.15f) / 0.45f);
        const float x0 = kCenterX - 34.0f, y0 = kRingY + 2.0f;
        const float x1 = kCenterX - 10.0f, y1 = kRingY + 26.0f;
        const float x2 = kCenterX + 38.0f, y2 = kRingY - 26.0f;
        const float first = tween::clamp01(stroke / 0.4f);
        const float second = tween::clamp01((stroke - 0.4f) / 0.6f);
        if (first > 0.0f)
            list.line(x0, y0, x0 + (x1 - x0) * first, y0 + (y1 - y0) * first, 9.0f, accent);
        if (second > 0.0f)
            list.line(x1, y1, x1 + (x2 - x1) * second, y1 + (y2 - y1) * second, 9.0f, accent);
        list.pop_transform();

        centred(tr("Update ready"), 506.0f, 60.0f, th().size_display, th().title);
        centred(tr("ProsperoEden closes now."), 568.0f, 34.0f, th().size_text, th().value);
        centred(fill_text(tr("Open it again to use version {0}."), release_.version), 602.0f, 30.0f, th().size_small,
                th().copy);
        // The time until it closes.
        const float left = 1.0f - tween::clamp01(t / kClosingSeconds);
        list.rounded_rect({kPanel.x + 96.0f, 640.0f, (kPanel.w - 192.0f) * left, 4.0f}, 2.0f, accent.with_alpha(0.7f));
        break;
    }
    case UpdateStage::failed:
    {
        arc(list, kCenterX, kRingY, kRingRadius, kRingWidth, -kPi * 0.5f, 2.0f * kPi * tween::cubic_out(t / 0.6f),
            accent);
        // A gentle shake as it arrives, and an exclamation mark.
        const float shake = std::sin(t * 38.0f) * 10.0f * (1.0f - tween::clamp01(t / 0.45f)) * motion();
        list.line(kCenterX + shake, kRingY - 40.0f, kCenterX + shake, kRingY + 12.0f, 10.0f, accent);
        list.circle(kCenterX + shake, kRingY + 38.0f, 7.0f, accent);

        centred(tr("The update could not finish"), 506.0f, 60.0f, th().size_heading, th().title);
        centred(tr("ProsperoEden was not changed."), 570.0f, 34.0f, th().size_text, th().value);
        if (!release_.status.error.empty())
            centred(release_.status.error, 612.0f, 30.0f, th().size_small, th().copy.with_alpha(0.8f));
        buttons({TR("Try again"), TR("Close")});
        static constexpr Hint kFailedHints[] = {
            {Pad::leftright, TR("Navigate")}, {Pad::cross, TR("Select")}, {Pad::circle, TR("Close")}};
        draw_menu_hints(c, kFailedHints, 3, kPanel.x + 52.0f, hints, th().copy, kPanel.w - 104.0f);
        break;
    }
    case UpdateStage::notes:
        break;
    }
    list.pop_transform();
    list.pop_transform();
    list.pop_opacity();
}

} // namespace pe::ui
