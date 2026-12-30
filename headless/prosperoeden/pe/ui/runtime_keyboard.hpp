// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <nlohmann/json.hpp>

namespace pe::ui {
// Each pack owns its own answer. The launcher owns the dialog worker, which
// can still be closing after the pack that requested it has been retired.
class RuntimeKeyboard {
public:
    struct State {
        nlohmann::json status = {{"ready", false}};
        bool pending{};
    };

    ~RuntimeKeyboard() { cancel(); }

    bool busy() const { return worker_.valid(); }

    void open(State& owner, auto read) {
        if (busy()) throw std::runtime_error("Keyboard is already open");
        stop_ = false;
        worker_ = std::async(std::launch::async, std::move(read), std::cref(stop_));
        owner = {};
        owner.pending = true;
    }

    void cancel() { stop_ = true; }

    void retire(State& owner) {
        cancel();
        owner = {};
    }

    void poll(State* active) {
        if (!busy() || worker_.wait_for(std::chrono::seconds{0}) != std::future_status::ready) return;
        auto ready = std::move(worker_);
        if (!active || !std::exchange(active->pending, false)) return;
        if (stop_) {
            active->status = {{"ready", true}, {"cancelled", true}, {"text", ""}};
            return;
        }
        try {
            const auto answer = ready.get();
            active->status = {{"ready", true}, {"cancelled", !answer}, {"text", answer.value_or("")}};
        } catch (const std::exception& error) {
            active->status = {{"ready", true}, {"error", error.what()}};
        }
    }

private:
    std::atomic<bool> stop_{false};
    // Destroyed first, so the async read finishes before its stop flag goes away.
    std::future<std::optional<std::string>> worker_;
};
} // namespace pe::ui
