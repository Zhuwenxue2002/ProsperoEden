// SPDX-License-Identifier: GPL-3.0-or-later
#include "pe/ui/library_scan.hpp"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <future>
#include <stdexcept>

namespace {
struct Library final : pe::ui::LibraryService {
    std::promise<void> entered;
    std::promise<void> release;
    std::atomic<int> calls{};
    std::atomic<int> finished{};

    pe::ui::Home home() override { return {}; }
    std::vector<pe::ui::Game> games() override {
        const int current = ++calls;
        if (current == 1) {
            entered.set_value();
            assert(release.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        }
        if (current == 2) throw std::runtime_error("drive disconnected");
        pe::ui::Game game;
        game.file = "Example.nsp";
        ++finished;
        return {game};
    }
};
} // namespace

void CheckLibraryScan() {
    Library library;
    {
        pe::ui::LibraryScan scan;
        assert(!scan.pending() && !scan.take());
        scan.start(library, 10);
        assert(library.entered.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        // Switch launcher while the metadata reader is occupied.
        scan.start(library, 11);
        assert(scan.pending() && !scan.take() && scan.generation() == 10);
        library.release.set_value();
        const auto games = scan.take(true);
        assert(games && games->size() == 1 && games->front().file == "Example.nsp");
        assert(!scan.pending() && !scan.take() && library.calls == 1);
        scan.start(library, 11);
        assert(scan.generation() == 11);
        try {
            scan.take(true);
            assert(false);
        } catch (const std::runtime_error&) {
            assert(!scan.pending());
        }
        scan.start(library, 11);
    }
    assert(library.calls == 3 && library.finished == 2);
    std::puts("Library: one reader across launcher switches, error recovery and shutdown PASS");
}
