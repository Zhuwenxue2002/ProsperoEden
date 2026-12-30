// SPDX-License-Identifier: GPL-3.0-or-later
// Use the pinned keyboard interface. Stand in for the unrelated service modules.
#include <atomic>
#include <cassert>
#include <cstdint>
#include <future>
#include <string>
#include <vector>

using u32 = std::uint32_t;
using s32 = std::int32_t;
using f32 = float;
namespace Service::AM::Frontend {
enum class SwkbdType { Normal, NumberPad };
enum class SwkbdPasswordMode { Disabled, Enabled };
enum class SwkbdResult { Ok, Cancel };
enum class SwkbdReplyType { ChangedString, DecidedEnter, DecidedCancel };
enum class SwkbdTextCheckResult { Failure, Confirm };
enum class SwkbdTextDrawType {};
enum class SwkbdKeyDisableFlags {};
}
namespace Core::Frontend {
struct Applet {
    virtual ~Applet() = default;
    virtual void Close() const = 0;
};
}
#include "keyboard_applet.h"
Core::Frontend::SoftwareKeyboardApplet::~SoftwareKeyboardApplet() = default;

void CheckKeyboardApplet() {
    using namespace Eden;
    using Reply = SystemKeyboardApplet::Reply;
    using Result = SystemKeyboardApplet::Result;

    // Reinitialize between the console answering and the game receiving text.
    std::promise<void> entered, release;
    std::promise<bool> cancelled;
    unsigned submissions{};
    SystemKeyboardApplet first([&](const TextRequest&, const std::atomic<bool>& stop) {
        entered.set_value();
        release.get_future().wait();
        cancelled.set_value_at_thread_exit(stop.load());
        return TextAnswer{TextOutcome::accepted, u"old"};
    });
    const auto count = [&](Result, std::u16string, bool) { ++submissions; };
    first.InitializeKeyboard(false, {}, count, {});
    first.ShowNormalKeyboard();
    entered.get_future().wait();
    first.InitializeKeyboard(false, {}, count, {});
    release.set_value();
    assert(cancelled.get_future().get() && submissions == 0);
    first.Close();
    first.ShowTextCheckDialog(SystemKeyboardApplet::Check::Confirm, {});
    assert(submissions == 0);

    // Hiding from the text-change callback suppresses DecidedEnter for this
    // run. Reopening uses the same callback. Closing retires it permanently.
    std::promise<void> hidden, finished;
    std::vector<Reply> replies;
    SystemKeyboardApplet keyboard([&](const TextRequest&, const std::atomic<bool>&) {
        (replies.empty() ? hidden : finished).set_value_at_thread_exit();
        return TextAnswer{TextOutcome::accepted, u"ok"};
    });
    keyboard.InitializeKeyboard(true, {}, {}, [&](Reply reply, std::u16string text, s32 cursor) {
        assert(text == u"ok" && cursor == 2);
        replies.push_back(reply);
        if (replies.size() == 1) keyboard.HideInlineKeyboard();
        if (reply == Reply::DecidedEnter) keyboard.ExitKeyboard();
    });
    keyboard.ShowInlineKeyboard({});
    hidden.get_future().wait();
    assert((replies == std::vector{Reply::ChangedString}));
    keyboard.ShowInlineKeyboard({});
    finished.get_future().wait();
    keyboard.InlineTextChanged({u"late", 4});
    assert((replies == std::vector{Reply::ChangedString, Reply::ChangedString, Reply::DecidedEnter}));

    // A fallback still respects the UTF-16 boundary and minimum length.
    std::promise<void> answered;
    SystemKeyboardApplet fallback([](const TextRequest&, const std::atomic<bool>&) { return TextAnswer{}; });
    Core::Frontend::KeyboardInitializeParameters parameters{};
    parameters.initial_text = u"A\U0001F680";
    parameters.min_text_length = parameters.max_text_length = 2;
    fallback.InitializeKeyboard(false, parameters, [&](Result result, std::u16string text, bool confirmed) {
        assert(result == Result::Ok && confirmed && text == u"A0");
        fallback.ExitKeyboard();
        answered.set_value_at_thread_exit();
    }, {});
    fallback.ShowNormalKeyboard();
    answered.get_future().wait();
}
