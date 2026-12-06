// ProsperoEden - the languages the launcher's own text can be shown in.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "pe/core/strings.hpp"

#include <cstddef>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace pe::ui
{

// One line of Settings > Appearance > Menu language. The tag names the catalog the launcher
// reads (ui/lang/<tag>.po, the PS5 language tags of third_party/ps5_system_language.hpp); name is
// the language's own and english is what a console whose fonts cannot draw that one shows.
struct MenuLanguage
{
    const char *tag;
    const char *name;
    const char *english;
};

// Row 0 is the language the console is set to, which is what the launcher followed before this
// setting existed. English has no catalog: the text in the code is already English.
inline constexpr MenuLanguage kMenuLanguages[] = {
    {"", TR("Follow the console"), "Follow the console"},
    {"en-US", "English", "English"},
    // In the order the PS5 numbers its languages (third_party/ps5_system_language.hpp).
    {"ja-JP", "日本語", "Japanese"},
    {"fr-FR", "Français", "French"},
    {"es-ES", "Español", "Spanish"},
    {"de-DE", "Deutsch", "German"},
    {"it-IT", "Italiano", "Italian"},
    {"nl-NL", "Nederlands", "Dutch"},
    {"pt-PT", "Português", "Portuguese"},
    {"ru-RU", "Русский", "Russian"},
    {"ko-KR", "한국어", "Korean"},
    {"zh-Hant", "繁體中文", "Chinese (Traditional)"},
    {"zh-Hans", "简体中文", "Chinese (Simplified)"},
    {"fi-FI", "Suomi", "Finnish"},
    {"sv-SE", "Svenska", "Swedish"},
    {"da-DK", "Dansk", "Danish"},
    {"nb-NO", "Norsk bokmål", "Norwegian"},
    {"pl-PL", "Polski", "Polish"},
    {"pt-BR", "Português (Brasil)", "Portuguese (Brazil)"},
    {"tr-TR", "Türkçe", "Turkish"},
    {"es-419", "Español (Latinoamérica)", "Spanish (Latin America)"},
    {"ar", "العربية", "Arabic"},
    {"fr-CA", "Français (Canada)", "French (Canada)"},
    {"cs-CZ", "Čeština", "Czech"},
    {"hu-HU", "Magyar", "Hungarian"},
    {"el-GR", "Ελληνικά", "Greek"},
    {"ro-RO", "Română", "Romanian"},
    {"th-TH", "ไทย", "Thai"},
    {"vi-VN", "Tiếng Việt", "Vietnamese"},
    {"id-ID", "Bahasa Indonesia", "Indonesian"},
    {"uk-UA", "Українська", "Ukrainian"},
    {"ms-MY", "Bahasa Melayu", "Malay"},
};

inline constexpr int kMenuLanguageCount = static_cast<int>(std::size(kMenuLanguages));
// Settings > Appearance > Menu language: the console's own language.
inline constexpr int kMenuFollowConsole = 0;

// The row that holds a saved tag; a tag this build does not know follows the console.
inline int menu_language_index(std::string_view tag)
{
    if (tag.empty())
        return kMenuFollowConsole;
    for (int index = 1; index < kMenuLanguageCount; ++index)
        if (tag == kMenuLanguages[index].tag)
            return index;
    return kMenuFollowConsole;
}

// The tag to save, and to read the catalog by; "" follows the console.
inline const char *menu_language_tag(int index)
{
    return index > 0 && index < kMenuLanguageCount ? kMenuLanguages[index].tag : "";
}

inline const char *menu_language_name(int index)
{
    return index >= 0 && index < kMenuLanguageCount ? kMenuLanguages[index].name : kMenuLanguages[0].name;
}

inline const char *menu_language_english(int index)
{
    return index >= 0 && index < kMenuLanguageCount ? kMenuLanguages[index].english : kMenuLanguages[0].english;
}

// The language the launcher's own text is showing, as the frontend resolved it: the catalog in
// use, or empty when the text in the code (English) is what shows. The frontend sets it whenever
// it applies a language; game names are read in it when their control data has that language.
struct ActiveLanguageTag
{
    std::mutex lock;
    std::string tag;
};

inline ActiveLanguageTag &active_language_tag_state()
{
    static ActiveLanguageTag state;
    return state;
}

inline std::string active_language_tag()
{
    ActiveLanguageTag &state = active_language_tag_state();
    const std::lock_guard<std::mutex> guard(state.lock);
    return state.tag;
}

inline void set_active_language_tag(std::string tag)
{
    ActiveLanguageTag &state = active_language_tag_state();
    const std::lock_guard<std::mutex> guard(state.lock);
    state.tag = std::move(tag);
}

} // namespace pe::ui
