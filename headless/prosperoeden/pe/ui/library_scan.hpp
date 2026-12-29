// SPDX-License-Identifier: GPL-3.0-or-later
// The runtime owns one outstanding scan across launcher switches. Only the
// visible launcher consumes it. Services outlive the future and its worker.
#pragma once

#include "pe/ui/services.hpp"

#include <chrono>
#include <cstdint>
#include <future>
#include <optional>
#include <vector>

namespace pe::ui
{
class LibraryScan
{
  public:
    bool pending() const { return task_.valid(); }
    std::uint64_t generation() const { return generation_; }

    void start(LibraryService &service, std::uint64_t generation)
    {
        if (pending()) return;
        task_ = std::async(std::launch::async, [&service] { return service.games(); });
        generation_ = generation;
    }

    std::optional<std::vector<Game>> take(bool wait = false)
    {
        if (!pending() || (!wait && task_.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
            return std::nullopt;
        return task_.get();
    }

  private:
    std::future<std::vector<Game>> task_;
    std::uint64_t generation_{};
};
} // namespace pe::ui
