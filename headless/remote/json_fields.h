// SPDX-License-Identifier: GPL-3.0-or-later
// Fields shared by the remote catalog, save sync state and RomM replies.
#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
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
    // nlohmann also reports unsigned values as integers.
    if (found->is_number_unsigned() &&
        found->get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return 0;
    return found->is_number_integer() ? found->get<std::int64_t>() : 0;
}

inline std::uint64_t FileSize(const nlohmann::json& file, const char* key = "file_size_bytes") {
    return static_cast<std::uint64_t>(std::max<std::int64_t>(Number(file, key), 0));
}

} // namespace Eden::Remote::JsonFields
