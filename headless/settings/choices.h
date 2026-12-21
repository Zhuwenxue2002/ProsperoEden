// SPDX-License-Identifier: GPL-3.0-or-later
// An indexed setting uses the same spelling and key list for reads, validation and writes.
#pragma once

#include <span>
#include <string>
#include <string_view>

#include "document.h"

namespace Eden::Settings {
using Keys = std::span<const char* const>;

inline int KeyIndex(std::string_view value, Keys keys, int fallback = -1) {
    for (std::size_t i = 0; i < keys.size(); ++i)
        if (value == keys[i]) return static_cast<int>(i);
    return fallback;
}

inline bool ValidIndex(int index, Keys keys) {
    return index >= 0 && static_cast<std::size_t>(index) < keys.size();
}

// Leave the current value (the default or a value inherited from Settings) on an unknown key.
inline void ReadChoice(const Json& document, const std::string& path, Keys keys, int& index) {
    index = KeyIndex(String(document, Json::json_pointer(path)), keys, index);
}

template <class Owner>
struct Choice {
    const char* name;
    int Owner::*field;
    Keys keys;
};

inline void ReadChoices(const Json& document, const std::string& prefix, auto& result, const auto& choices) {
    for (const auto& choice : choices)
        ReadChoice(document, prefix + choice.name, choice.keys, result.*choice.field);
}

// Only a game's overrides may have a negative index. Omit them to inherit the general setting.
inline bool ValidChoices(const auto& value, const auto& choices, bool allow_inherited = false) {
    for (const auto& choice : choices) {
        const int index = value.*choice.field;
        if (allow_inherited && index < 0) continue;
        if (!ValidIndex(index, choice.keys)) return false;
    }
    return true;
}

inline void WriteChoices(Json& owner, const auto& value, const auto& choices) {
    for (const auto& choice : choices) {
        const int index = value.*choice.field;
        if (index < 0) owner.erase(choice.name);
        else owner[choice.name] = choice.keys[index];
    }
}
} // namespace Eden::Settings
