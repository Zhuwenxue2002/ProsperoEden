// SPDX-License-Identifier: GPL-3.0-or-later
// Fields shared by the remote catalog, save sync state and RomM replies.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

#include <nlohmann/json.hpp>

namespace Eden::Remote::JsonFields {

// Both catalog JSON and the order-preserving, hand-edited sync configuration.
inline std::string Text(const auto& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->template get<std::string>() : std::string{};
}

inline std::int64_t Number(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end()) return 0;
    if (found->is_number_integer()) return found->get<std::int64_t>();
    if (found->is_number_unsigned()) return static_cast<std::int64_t>(found->get<std::uint64_t>());
    return 0;
}

inline std::uint64_t FileSize(const nlohmann::json& file) {
    return static_cast<std::uint64_t>(std::max<std::int64_t>(Number(file, "file_size_bytes"), 0));
}

} // namespace Eden::Remote::JsonFields
