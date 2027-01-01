// SPDX-License-Identifier: GPL-3.0-or-later
// Public settings API. The JSON layout, legacy import and profile selection live
// in settings/document.h. Library history and selections live in settings/library.h.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "button_mapping.h"
#include "file_names.h"
#include "hud.h"
#include "multiplayer.h"
#include "settings/choices.h"
#include "settings/document.h"
#include "settings/library.h"

namespace Eden {
enum class GraphicsBackend { OpenGL, Vulkan };
inline const char* BackendName(GraphicsBackend backend) {
    return backend == GraphicsBackend::OpenGL ? "OpenGL" : "Vulkan";
}
// Settings > Video: the internal rendering resolution (a scale of the game's own 720p handheld
// or 1080p docked output) and the filter that scales the result to the TV output. 3x and 4x draw
// nine and sixteen times the game's own pixels: they need the graphics memory for it.
inline constexpr const char* kResolutionKeys[] = {"0.5x", "0.75x", "1x", "1.5x", "2x", "3x", "4x"};
inline constexpr const char* kResolutionLabels[] = {"0.5x (faster, softer)", "0.75x (faster)", "1x (native)",
                                                    "1.5x (sharper)", "2x (sharpest)", "3x (slower)",
                                                    "4x (slowest)"};
static_assert(std::size(kResolutionLabels) == std::size(kResolutionKeys));
inline constexpr int kNativeResolution = 2;
inline constexpr const char* kUpscalingFilterKeys[] = {"bilinear", "fsr", "bicubic", "nearest"};
inline constexpr const char* kUpscalingFilterLabels[] = {"Bilinear", "AMD FSR", "Bicubic", "Nearest"};
// Settings > Video: how a texture in ASTC, a format the console's GPU cannot read, is held.
// Compressed keeps it as BC3; full quality keeps it decoded, at four times the graphics memory
// (headless/main.cpp has the numbers).
inline constexpr const char* kAstcTextureKeys[] = {"compressed", "full"};
inline constexpr const char* kAstcTextureLabels[] = {"Compressed", "Full quality"};
static_assert(std::size(kAstcTextureLabels) == std::size(kAstcTextureKeys));
// Settings > Video: the refresh rate of the output while a game runs. 120 Hz is asked of the
// display (display_refresh.h); one that cannot show it stays at 60 Hz.
inline constexpr const char* kRefreshKeys[] = {"60", "120"};
inline constexpr int kRefreshHz[] = {60, 120};
// Lossless Scaling frame generation (Vulkan only): the multiplier is how many frames the driver
// makes out of each one the game draws, and the target is the rate it aims for instead. Eden
// ignores the multiplier once a target rate is set (FrameGenMaxGenerations in settings.cpp lets
// the pacer add up to its own maximum then), so "auto" passes 0 and leaves the ratio in charge.
// The target's limits are Eden's own: 0 to 240 Hz.
// Frame generation method: which generator to use (Vulkan only). LSFG needs the user's own
// Lossless.dll; MihawkGen uses its own neural network weights shipped in the build.
inline constexpr const char* kFrameGenMethodKeys[] = {"lsfg", "mihawkgen", "lsfg4"};
inline constexpr const char* kFrameGenMethodLabels[] = {"LSFG (Eden)", "MihawkGen", "LSFG 4 (PE)"};
static_assert(std::size(kFrameGenMethodKeys) == std::size(kFrameGenMethodLabels));
inline constexpr const char* kFrameGenTargetKeys[] = {"auto", "60", "90", "120", "144", "240"};
inline constexpr int kFrameGenTargetHz[] = {0, 60, 90, 120, 144, 240};
static_assert(std::size(kFrameGenTargetKeys) == std::size(kFrameGenTargetHz));
inline constexpr const char* kFrameGenMultiplierKeys[] = {"2", "3", "4"};
inline constexpr int kFrameGenMultiplierValue[] = {2, 3, 4};
static_assert(std::size(kFrameGenMultiplierKeys) == std::size(kFrameGenMultiplierValue));
// Settings > Video > Overlay size: how large the overlay's chip is drawn. "regular" is the size
// every earlier build drew; "medium" is one and a half times it; "large" is twice it, for reading
// the line from across a room. The corner it stands in is a switch of its own
// (Preferences::hud_corner), and the order here is the one the launchers walk
// (hud.h's kHudCornerCount). The value is the chip's scale times two, as hud.h's field carries it.
inline constexpr const char* kHudSizeKeys[] = {"regular", "medium", "large"};
inline constexpr int kHudSizeValue[] = {2, 3, 4};
static_assert(std::size(kHudSizeKeys) == std::size(kHudSizeValue));
// Settings > Video > Overlay corner: which corner of the picture the chip is drawn against.
inline constexpr const char* kHudCornerKeys[] = {"top_left", "top_right", "bottom_left", "bottom_right"};
static_assert(std::size(kHudCornerKeys) == 4);
// Settings > Video: the size of the picture the app puts out, for the menu and for a game (its
// frame after the upscaling filter). The console scales it to what the TV shows.
inline constexpr const char* kOutputKeys[] = {"1080p", "1440p", "2160p"};
inline constexpr int kOutputWidth[] = {1920, 2560, 3840};
inline constexpr int kOutputHeight[] = {1080, 1440, 2160};
// Settings > Language: the system language games see, in launcher order. Each entry maps to Eden's
// Settings::Language and to the Settings::Region consoles sold with that language have (indices in
// Eden's enum order; headless/main.cpp checks them). Eden's older "Chinese" and "Taiwanese" codes
// are left out: games use Chinese (Simplified) and Chinese (Traditional) instead.
inline constexpr const char* kLanguageKeys[] = {"en-US", "en-GB", "fr", "fr-CA", "de", "it", "es", "es-419", "pt",
                                                "pt-BR", "nl", "ru", "pl", "ja", "ko", "zh-Hans", "zh-Hant", "th"};
inline constexpr const char* kLanguageLabels[] = {"English (US)", "English (UK)", "French", "French (Canada)",
    "German", "Italian", "Spanish", "Spanish (Latin America)", "Portuguese", "Portuguese (Brazil)", "Dutch",
    "Russian", "Polish", "Japanese", "Korean", "Chinese (Simplified)", "Chinese (Traditional)", "Thai"};
inline constexpr int kLanguageSettings[] = {1, 12, 2, 13, 3, 4, 5, 14, 9, 17, 8, 10, 18, 0, 7, 15, 16, 19};
inline constexpr int kLanguageRegions[] = {1, 2, 2, 1, 2, 2, 2, 1, 2, 1, 2, 2, 2, 0, 5, 4, 6, 1};
static_assert(std::size(kLanguageLabels) == std::size(kLanguageKeys) &&
              std::size(kLanguageSettings) == std::size(kLanguageKeys) &&
              std::size(kLanguageRegions) == std::size(kLanguageKeys));
struct Preferences {
    bool hud = true;
    int volume = 100;
    bool mute = false;
    bool detailed_logging = false;
    GraphicsBackend backend = GraphicsBackend::Vulkan;
    int resolution = kNativeResolution;  // index into kResolutionKeys
    int upscaling_filter = 0;            // index into kUpscalingFilterKeys
    int astc_textures = 0;               // index into kAstcTextureKeys (0 is compressed)
    int refresh = 0;                     // index into kRefreshKeys
    int output = 0;                      // index into kOutputKeys
    bool frame_gen = false;              // frame generation (Vulkan only)
    int frame_gen_method = 0;            // index into kFrameGenMethodKeys (0 is LSFG)
    int frame_gen_target = 0;            // index into kFrameGenTargetKeys (0 is "auto")
    int frame_gen_multiplier = 0;        // index into kFrameGenMultiplierKeys (0 is 2x)
    std::string post_processing;         // Settings > Video > Post-processing: a preset's name ("": off)
    bool vibration = true;
    int vibration_strength = 100;        // percent of what a game asks for: 25, 50, 75 or 100
    static constexpr int kDefaultLanguage = 0;
    int language = kDefaultLanguage;     // index into kLanguageKeys (English (US), Eden's default)
    int menu_volume = 70;                // the launcher's own sounds, 0 (off) to 100
    bool large_text = false;             // Settings > Accessibility: the launcher's look
    bool high_contrast = false;
    bool reduce_motion = false;
    std::string theme = "canopy";        // Settings > Theme: the launcher's look, by its id
    std::string accent;                   // Settings > Theme > Colour: accent preset id ("": theme's own)
    ButtonMapping mapping = kDefaultMapping;  // Settings > Controls > Button mapping
    int controller = -1;                 // a game's own Controller type (kControllerKeys); -1: automatic
    bool immediate_logs = false;         // Settings > Diagnostics: log lines written as they come
    // Settings > Video: the overlay's chip, which draws over whatever the game shows. Kept at the
    // end so the aggregate initialisations the checks use still mean what they did.
    int hud_size = 0;        // index into kHudSizeKeys: 0 regular, 1 medium, 2 large
    int hud_corner = 0;      // index into kHudCornerKeys: which corner of the picture it stands in
    bool hud_colors = true;  // the line in its inks rather than one (bake-loading-text.py)
    // What the overlay's line may say, bit by bit (hud.h's kHudField*): the pieces the user has
    // chosen to show. All of them by default, the game's own resolution (bit 9) with the rest.
    int hud_fields = 0x2ff;
    // Which face button presses each core menu action (Settings > Controls > Menu keybinds).
    MenuBinding menu_bind = kDefaultMenuBinding;
    // Settings > Appearance > Wallpaper: the image file's name in the wallpapers folder ("" when
    // the theme's own art shows).
    std::string wallpaper;
    // Settings > Diagnostics > Update notices: off, the launcher keeps a newer release to itself at
    // its start (About still names it).
    bool update_notices = true;
    // Settings > Appearance > Menu language: the tag of the launcher's own text, "" for the
    // console's language (the launcher falls back to language.txt when this is empty).
    std::string menu_language;
};

// Settings > Appearance > Menu language: the tag of the catalog the launcher's own text is read
// from ("zh-Hans", "pt-BR"), or empty for the language the console is set to. Only the shape is
// checked here: a tag this build has no catalog for follows the console (pe/ui/menu_languages.hpp).
inline bool ValidMenuLanguageTag(std::string_view tag) {
    if (tag.empty()) return true;
    if (tag.size() > 16) return false;
    return std::all_of(tag.begin(), tag.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    });
}

namespace Settings {
// Both mappings store only differences from their defaults. Reject the whole mapping on
// an unknown name, a duplicate button or a button outside the allowed set (button_mapping.h).
template <class Binding>
inline Binding ReadBinding(const Json& document, const Json::json_pointer& at, const Binding& fallback,
                           Keys actions, const Binding& defaults, bool (*valid)(const Binding&)) {
    if (!document.contains(at) || !document.at(at).is_object()) return fallback;
    Binding result = defaults;
    for (const auto& [name, value] : document.at(at).items()) {
        const int action = KeyIndex(name, actions);
        const int pad = value.is_string() ? KeyIndex(value.get<std::string>(), kPadButtonKeys) : -1;
        if (action < 0 || pad < 0) return fallback;
        result[action] = pad;
    }
    return valid(result) ? result : fallback;
}

template <class Binding>
inline Json BindingJson(const Binding& binding, Keys actions, const Binding& defaults) {
    Json result = Json::object();
    for (std::size_t i = 0; i < binding.size(); ++i)
        if (binding[i] != defaults[i]) result[actions[i]] = kPadButtonKeys[binding[i]];
    return result;
}

inline ButtonMapping Mapping(const Json& document, const Json::json_pointer& at, const ButtonMapping& fallback) {
    return ReadBinding(document, at, fallback, kGameButtonKeys, kDefaultMapping, ValidMapping);
}
inline Json MappingJson(const ButtonMapping& mapping) {
    return BindingJson(mapping, kGameButtonKeys, kDefaultMapping);
}

inline MenuBinding MenuMapping(const Json& document, const Json::json_pointer& at, const MenuBinding& fallback) {
    return ReadBinding(document, at, fallback, kMenuActionKeys, kDefaultMenuBinding, ValidMenuBinding);
}
inline Json MenuMappingJson(const MenuBinding& binding) {
    return BindingJson(binding, kMenuActionKeys, kDefaultMenuBinding);
}

inline constexpr Choice<Preferences> kVideoChoices[] = {
    {"fps_overlay_size", &Preferences::hud_size, kHudSizeKeys},
    {"fps_overlay_corner", &Preferences::hud_corner, kHudCornerKeys},
    {"resolution", &Preferences::resolution, kResolutionKeys},
    {"upscaling_filter", &Preferences::upscaling_filter, kUpscalingFilterKeys},
    {"astc_textures", &Preferences::astc_textures, kAstcTextureKeys},
    {"refresh_rate", &Preferences::refresh, kRefreshKeys},
    {"output_resolution", &Preferences::output, kOutputKeys},
    {"frame_gen_method", &Preferences::frame_gen_method, kFrameGenMethodKeys},
    {"frame_gen_target", &Preferences::frame_gen_target, kFrameGenTargetKeys},
    {"frame_gen_multiplier", &Preferences::frame_gen_multiplier, kFrameGenMultiplierKeys},
};

inline bool ValidThemeId(std::string_view id) {
    return id.size() <= 32 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    });
}
} // namespace Settings

// Post-processing: the name of one of Eden's ReShade FX presets (the ones it bundles and the
// .fxp files in post_presets), as Eden names them; "" is off. Kept by name because the presets
// a console has can change. A name that is not a preset any more leaves the picture as it is.
inline bool ValidPostProcessing(std::string_view name) {
    return name.size() <= 64 && std::all_of(name.begin(), name.end(), [](char c) {
        return static_cast<unsigned char>(c) >= 32 && c != 127 && c != '/' && c != '\\';
    });
}

namespace Settings {
// One language lookup for the scan, without decoding video, audio or controls for each ROM.
inline int SystemLanguage(const Json& document) {
    int language = Preferences::kDefaultLanguage;
    ReadChoice(document, "/system/language", kLanguageKeys, language);
    return language;
}

inline int GameLanguage(const Json& document, uint64_t title_id, int language) {
    if (title_id)
        ReadChoice(document, "/games/" + TitleKey(title_id) + "/language", kLanguageKeys, language);
    return language;
}

inline Preferences ReadPreferences(const Json& document) {
    Preferences result;
    result.hud = Bool(document, Json::json_pointer("/video/fps_overlay"), result.hud);
    ReadChoices(document, "/video/", result, kVideoChoices);
    result.hud_colors = Bool(document, Json::json_pointer("/video/fps_overlay_colors"),
                             result.hud_colors);
    const int hud_fields = Int(document, Json::json_pointer("/video/fps_overlay_fields"), result.hud_fields);
    if (ValidHudFields(hud_fields)) result.hud_fields = hud_fields;
    result.backend = String(document, Json::json_pointer("/video/renderer")) == "opengl" ?
        GraphicsBackend::OpenGL : GraphicsBackend::Vulkan;
    const int volume = Int(document, Json::json_pointer("/audio/volume"), result.volume);
    if (volume >= 0 && volume <= 100) result.volume = volume;
    result.mute = Bool(document, Json::json_pointer("/audio/mute"), result.mute);
    const int menu_volume = Int(document, Json::json_pointer("/audio/menu_volume"), result.menu_volume);
    if (menu_volume >= 0 && menu_volume <= 100) result.menu_volume = menu_volume;
    // A theme's id is a short plain word; anything else reads as the default.
    const std::string theme = String(document, Json::json_pointer("/launcher/theme"));
    if (!theme.empty() && ValidThemeId(theme)) result.theme = theme;
    const std::string accent = String(document, Json::json_pointer("/launcher/accent"));
    if (ValidThemeId(accent)) result.accent = accent;
    const std::string wallpaper = String(document, Json::json_pointer("/launcher/wallpaper"));
    if (ValidWallpaperName(wallpaper)) result.wallpaper = wallpaper;
    result.detailed_logging = Bool(document, Json::json_pointer("/diagnostics/detailed_logging"),
                                   result.detailed_logging);
    result.immediate_logs = Bool(document, Json::json_pointer("/diagnostics/immediate_logs"),
                                 result.immediate_logs);
    result.frame_gen = Bool(document, Json::json_pointer("/video/frame_gen"), result.frame_gen);
    if (const auto preset = String(document, Json::json_pointer("/video/post_processing"));
        ValidPostProcessing(preset))
        result.post_processing = preset;
    result.vibration = Bool(document, Json::json_pointer("/controls/vibration"), result.vibration);
    // A strength between the steps is read as the step below it; out of range as the nearest end.
    const int strength = Int(document, Json::json_pointer("/controls/vibration_strength"), result.vibration_strength);
    result.vibration_strength = std::clamp(strength, 25, 100) / 25 * 25;
    result.language = SystemLanguage(document);
    const std::string menu_language = String(document, Json::json_pointer("/launcher/menu_language"));
    if (ValidMenuLanguageTag(menu_language)) result.menu_language = menu_language;
    result.update_notices = Bool(document, Json::json_pointer("/system/update_notices"),
                                 result.update_notices);
    result.large_text = Bool(document, Json::json_pointer("/accessibility/large_text"), false);
    result.high_contrast = Bool(document, Json::json_pointer("/accessibility/high_contrast"), false);
    result.reduce_motion = Bool(document, Json::json_pointer("/accessibility/reduce_motion"), false);
    result.mapping = Mapping(document, Json::json_pointer("/controls/mapping"), kDefaultMapping);
    result.menu_bind = MenuMapping(document, Json::json_pointer("/controls/menu_mapping"), kDefaultMenuBinding);
    return result;
}

inline bool ValidPreferences(const Preferences& value) {
    if (value.volume < 0 || value.volume > 100 || value.menu_volume < 0 || value.menu_volume > 100 ||
        (value.backend != GraphicsBackend::OpenGL && value.backend != GraphicsBackend::Vulkan) ||
        !ValidChoices(value, kVideoChoices) ||
        !ValidIndex(value.language, kLanguageKeys) ||
        !ValidHudFields(value.hud_fields) || !ValidMapping(value.mapping) ||
        !ValidMenuBinding(value.menu_bind) || !ValidWallpaperName(value.wallpaper) ||
        !ValidMenuLanguageTag(value.menu_language) ||
        !ValidPostProcessing(value.post_processing)) return false;
    return true;
}

inline void WritePreferences(Json& document, const Preferences& value) {
    document["video"]["renderer"] = value.backend == GraphicsBackend::Vulkan ? "vulkan" : "opengl";
    document["video"]["fps_overlay"] = value.hud;
    WriteChoices(document["video"], value, kVideoChoices);
    document["video"]["fps_overlay_colors"] = value.hud_colors;
    document["video"]["fps_overlay_fields"] = value.hud_fields;
    document["video"]["frame_gen"] = value.frame_gen;
    if (value.post_processing.empty()) document["video"].erase("post_processing");
    else document["video"]["post_processing"] = value.post_processing;
    document["audio"]["volume"] = value.volume;
    document["audio"]["mute"] = value.mute;
    document["audio"]["menu_volume"] = value.menu_volume;
    document["controls"]["vibration"] = value.vibration;
    document["controls"]["vibration_strength"] = value.vibration_strength;
    if (value.mapping == kDefaultMapping) document["controls"].erase("mapping");
    else document["controls"]["mapping"] = MappingJson(value.mapping);
    if (value.menu_bind == kDefaultMenuBinding) document["controls"].erase("menu_mapping");
    else document["controls"]["menu_mapping"] = MenuMappingJson(value.menu_bind);
    document["system"]["language"] = kLanguageKeys[value.language];
    document["system"]["update_notices"] = value.update_notices;
    document["diagnostics"]["detailed_logging"] = value.detailed_logging;
    document["diagnostics"]["immediate_logs"] = value.immediate_logs;
    document["accessibility"]["large_text"] = value.large_text;
    document["accessibility"]["high_contrast"] = value.high_contrast;
    document["accessibility"]["reduce_motion"] = value.reduce_motion;
    document["launcher"]["theme"] = value.theme;
    document["launcher"]["wallpaper"] = value.wallpaper;
    if (value.menu_language.empty()) document["launcher"].erase("menu_language");
    else document["launcher"]["menu_language"] = value.menu_language;
    document["launcher"].erase("wallpaper_blur"); // a switch this build no longer has
    if (value.accent.empty()) document["launcher"].erase("accent");
    else document["launcher"]["accent"] = value.accent;
}
} // namespace Settings

inline Preferences LoadPreferences(const std::string& file = SettingsFile()) {
    return Settings::ReadPreferences(Settings::Load(file));
}

namespace Settings {
// Games run docked unless the player saved "Handheld" for that title in the launcher.
inline bool ReadGameDocked(const Json& document, uint64_t title_id, const std::string& file) {
    if (!title_id) return true;
    const Json::json_pointer at("/games/" + TitleKey(title_id) + "/console_mode");
    if (document.contains(at)) return String(document, at) != "handheld";
    // A mode saved by an earlier version, in its own file.
    char name[48];
    std::snprintf(name, sizeof(name), "/game-%016llx-mode.txt", static_cast<unsigned long long>(title_id));
    std::string text;
    return !(Storage::Read(Folder(file) + name, text) == Storage::ReadResult::Ok &&
             text == "1 handheld\n");
}
} // namespace Settings

inline bool LoadGameDocked(uint64_t title_id, const std::string& file = SettingsFile()) {
    return !title_id || Settings::ReadGameDocked(Settings::Load(file), title_id, file);
}

inline bool SaveGameDocked(uint64_t title_id, bool docked, const std::string& file = SettingsFile()) {
    if (!title_id) return false;
    return Settings::Update(file, [&](Settings::Json& document) {
        Settings::GameObject(document, title_id)["console_mode"] = docked ? "docked" : "handheld";
    });
}

// Settings > Performance > Memory: how much memory the guest's console is told it has. Eden calls
// this the memory layout, and it is what a mod that keeps a heap of its own (an HD camera pack)
// asks for: the standard layout is the Switch's 4 GiB, and a mod written against a larger one
// reads the size from the kernel and reserves what it does not find, which stops the game before
// its first picture rather than the mod. Above 4 GiB the guest's memory is a block backed where
// the game's kernel uses it, so a 6 GiB layout holds only what a session touches; the pool the CPU
// shares with the GPU still has to take that much, so a demanding game can run out of it instead
// of running out of graphics memory. The menu shows the three as plain sizes (settings.cpp's
// kMemoryLayouts); the line at launch in main.cpp says which one a session took.
inline constexpr const char* kMemoryLayoutKeys[] = {"4Gb", "6Gb", "8Gb"};
inline constexpr int kMemoryLayoutGib[] = {4, 6, 8};
static_assert(std::size(kMemoryLayoutKeys) == std::size(kMemoryLayoutGib));
// Settings > Performance > Speed limit: how fast a game may run, as a percentage of the console it
// was made for (Eden's speed limit). Above 100% the emulated console's vsync comes that much
// sooner, so a game locked to 30 FPS can reach 60 at 200% where the console has the time to spare,
// and a game that counts its frames to keep time plays faster with it. 0 is Eden's limit switched
// off: as fast as the console can. The menu writes the percentages (settings.cpp).
inline constexpr const char* kSpeedLimitKeys[] = {"100", "150", "200", "300", "unlimited"};
inline constexpr int kSpeedLimitPercent[] = {100, 150, 200, 300, 0};
static_assert(std::size(kSpeedLimitKeys) == std::size(kSpeedLimitPercent));
// Settings > Performance > Slow and Turbo speed: what a session runs at while that mode is on
// (Eden's slow_speed_limit and turbo_speed_limit). Percentages of the console's own pace; the menu
// writes them by key. Slow is 50% and Turbo 200% until the player chooses otherwise, Eden's own
// defaults, so switching a mode on does something sensible without setting anything first.
inline constexpr const char* kSlowSpeedKeys[] = {"25", "33", "50", "75", "90"};
inline constexpr int kSlowSpeedPercent[] = {25, 33, 50, 75, 90};
static_assert(std::size(kSlowSpeedKeys) == std::size(kSlowSpeedPercent));
inline constexpr const char* kTurboSpeedKeys[] = {"125", "150", "200", "300", "400"};
inline constexpr int kTurboSpeedPercent[] = {125, 150, 200, 300, 400};
static_assert(std::size(kTurboSpeedKeys) == std::size(kTurboSpeedPercent));
inline constexpr int kSlowSpeedDefault = 2;   // 50%
inline constexpr int kTurboSpeedDefault = 2;  // 200%

// Speed against accuracy, for every game ("performance") and for one ("games/<title>/performance",
// whose values go before the general ones, one value at a time). Settings > Performance has
// a switch for each general value, and Library > Game settings > Performance one for each of a
// game's own.
struct PerformanceSettings {
    bool block_list = false;     // compile the blocks of earlier sessions ahead (jit_list.h)
    bool async_shaders = false;  // draw before a new shader is ready: no pause, things missing meanwhile
    bool fast_gpu = false;       // Eden's lowest GPU accuracy
    bool unsafe_cpu = false;     // dynarmic's inexact floating-point shortcuts
    bool unsafe_dma = false;     // Eden's unsafe DMA accuracy
    bool reactive_flushing = true;   // Eden's reactive flushing: off is faster, some effects break
    bool skip_invalidation = false;  // Eden's skip_cpu_inner_invalidation: fewer cache invalidations
    bool compact_memory = false;     // the guest's memory in 16 KiB pages where it is mostly zeroes
    bool static_compile = false;     // bounded A64 startup graph, independent of block history
    int memory_layout = 0;           // index into kMemoryLayoutKeys (0 is the Switch's own 4 GiB)
    int speed_limit = 0;             // index into kSpeedLimitKeys (0 is 100%, the console's own pace)
    int slow_speed = kSlowSpeedDefault;   // index into kSlowSpeedKeys: what Slow mode runs at
    int turbo_speed = kTurboSpeedDefault; // index into kTurboSpeedKeys: what Turbo mode runs at
};

namespace Settings {
// The order is also the launcher's array of per-game overrides.
struct PerformanceFlag {
    const char* name;
    bool PerformanceSettings::*field;
};
inline constexpr PerformanceFlag kPerformanceFlags[] = {
    {"block_list", &PerformanceSettings::block_list},
    {"async_shaders", &PerformanceSettings::async_shaders},
    {"fast_gpu", &PerformanceSettings::fast_gpu},
    {"unsafe_cpu", &PerformanceSettings::unsafe_cpu},
    {"unsafe_dma", &PerformanceSettings::unsafe_dma},
    {"reactive_flushing", &PerformanceSettings::reactive_flushing},
    {"skip_invalidation", &PerformanceSettings::skip_invalidation},
    {"compact_memory", &PerformanceSettings::compact_memory},
    {"static_compile", &PerformanceSettings::static_compile},
};
inline constexpr Choice<PerformanceSettings> kPerformanceChoices[] = {
    {"memory_layout", &PerformanceSettings::memory_layout, kMemoryLayoutKeys},
    {"speed_limit", &PerformanceSettings::speed_limit, kSpeedLimitKeys},
    {"slow_speed", &PerformanceSettings::slow_speed, kSlowSpeedKeys},
    {"turbo_speed", &PerformanceSettings::turbo_speed, kTurboSpeedKeys},
};
} // namespace Settings
inline constexpr int kPerformanceSwitches = int(std::size(Settings::kPerformanceFlags));

// Library > Game settings > System > Custom RTC: how far the clock a game sees can be moved from
// the console's own. The limit is ten years either way, in minutes; a time event that needs more
// than that is not a thing a game asks for.
inline constexpr int kRtcOffsetLimitMinutes = 3650 * 24 * 60;

// Library > Game settings: what one game does differently from Settings. Each value is -1 (absent
// from the file) while the game follows Settings; switches are 0 off, 1 on.
struct GameSettings {
    int renderer = -1;          // 0 OpenGL, 1 Vulkan
    int resolution = -1;        // index into kResolutionKeys
    int upscaling_filter = -1;  // index into kUpscalingFilterKeys
    int refresh = -1;           // index into kRefreshKeys
    int hud = -1;               // FPS overlay
    int hud_size = -1;          // index into kHudSizeKeys
    int hud_corner = -1;        // index into kHudCornerKeys
    int frame_gen = -1;         // frame generation (Vulkan only)
    int frame_gen_method = -1;  // index into kFrameGenMethodKeys
    int frame_gen_target = -1;  // index into kFrameGenTargetKeys
    int frame_gen_multiplier = -1;  // index into kFrameGenMultiplierKeys
    std::optional<std::string> post_processing;  // a preset's name, "" off; none: as Settings
    int astc_textures = -1;     // index into kAstcTextureKeys
    int volume = -1;            // game volume, 0 to 100
    int mute = -1;
    int vibration = -1;
    int language = -1;          // index into kLanguageKeys
    int controller = -1;        // index into kControllerKeys
    bool own_mapping = false;   // the game has a button mapping of its own: mapping
    ButtonMapping mapping = kDefaultMapping;
    std::array<int, kPerformanceSwitches> performance{-1, -1, -1, -1, -1, -1, -1, -1, -1};  // Settings::kPerformanceFlags
    int64_t rng_seed = -1;      // 0 to 4294967295, or -1: no seed (load_address.h)
    int speed_limit = -1;       // index into kSpeedLimitKeys ("performance" / "speed_limit")
    int slow_speed = -1;        // index into kSlowSpeedKeys ("performance" / "slow_speed")
    int turbo_speed = -1;       // index into kTurboSpeedKeys ("performance" / "turbo_speed")
    // The clock the game sees, moved from the console's own (Eden's custom_rtc_offset): off, or
    // an offset in minutes. Eden reads it when the core starts (core.cpp).
    bool rtc_enabled = false;
    int rtc_offset_minutes = 0;
};
// The seed a typed text names: digits and nothing else, 0 to 4294967295. -1 for any other text.
inline int64_t RngSeedFromText(std::string_view text) {
    if (text.empty() || text.size() > 10) return -1;
    uint64_t seed = 0;
    for (const char digit : text) {
        if (digit < '0' || digit > '9') return -1;
        seed = seed * 10 + static_cast<uint64_t>(digit - '0');
    }
    return seed <= 0xffffffffULL ? static_cast<int64_t>(seed) : -1;
}
inline constexpr const char* kRendererKeys[] = {"opengl", "vulkan"};
// Library > Game settings > Controls > Controller type: the controller every player of the game
// gets (the handheld: player 1 only). Without one a game gets what it takes, a Pro Controller
// first (controller_applet.h).
inline constexpr const char* kControllerKeys[] = {"pro", "handheld", "dual_joycons", "left_joycon", "right_joycon"};

namespace Settings {
inline constexpr Choice<GameSettings> kGameChoices[] = {
    {"renderer", &GameSettings::renderer, kRendererKeys},
    {"resolution", &GameSettings::resolution, kResolutionKeys},
    {"upscaling_filter", &GameSettings::upscaling_filter, kUpscalingFilterKeys},
    {"astc_textures", &GameSettings::astc_textures, kAstcTextureKeys},
    {"refresh_rate", &GameSettings::refresh, kRefreshKeys},
    {"fps_overlay_size", &GameSettings::hud_size, kHudSizeKeys},
    {"fps_overlay_corner", &GameSettings::hud_corner, kHudCornerKeys},
    {"frame_gen_method", &GameSettings::frame_gen_method, kFrameGenMethodKeys},
    {"frame_gen_target", &GameSettings::frame_gen_target, kFrameGenTargetKeys},
    {"frame_gen_multiplier", &GameSettings::frame_gen_multiplier, kFrameGenMultiplierKeys},
    {"language", &GameSettings::language, kLanguageKeys},
    {"controller", &GameSettings::controller, kControllerKeys},
};
inline constexpr Choice<GameSettings> kGameSpeedChoices[] = {
    {"speed_limit", &GameSettings::speed_limit, kSpeedLimitKeys},
    {"slow_speed", &GameSettings::slow_speed, kSlowSpeedKeys},
    {"turbo_speed", &GameSettings::turbo_speed, kTurboSpeedKeys},
};

inline GameSettings ReadGameSettings(const Json& document, uint64_t title_id) {
    GameSettings result;
    const std::string base = "/games/" + TitleKey(title_id);
    ReadChoices(document, base + "/", result, kGameChoices);
    ReadChoices(document, base + "/performance/", result, kGameSpeedChoices);
    if (const Json::json_pointer at(base + "/post_processing");
        document.contains(at) && document.at(at).is_string() && ValidPostProcessing(document.at(at).get<std::string>()))
        result.post_processing = document.at(at).get<std::string>();
    const auto flag = [&](const std::string& path) {
        const Json::json_pointer at(base + path);
        return document.contains(at) && document.at(at).is_boolean() ? int(document.at(at).get<bool>()) : -1;
    };
    result.hud = flag("/fps_overlay");
    result.frame_gen = flag("/frame_gen");
    result.mute = flag("/mute");
    result.vibration = flag("/vibration");
    for (int i = 0; i < kPerformanceSwitches; ++i)
        result.performance[i] = flag(std::string("/performance/") + kPerformanceFlags[i].name);
    result.rtc_enabled = flag("/custom_rtc") == 1;
    result.rtc_offset_minutes = std::clamp(
        Int(document, Json::json_pointer(base + "/rtc_offset_minutes"), 0),
        -kRtcOffsetLimitMinutes, kRtcOffsetLimitMinutes);
    const int volume = Int(document, Json::json_pointer(base + "/volume"), -1);
    result.volume = volume >= 0 && volume <= 100 ? volume : -1;
    const Json::json_pointer seed_at(base + "/rng_seed");
    if (document.contains(seed_at) && (document.at(seed_at).is_number_integer() ||
                                       document.at(seed_at).is_number_unsigned())) {
        const auto& seed_value = document.at(seed_at);
        const auto seed = seed_value.is_number_unsigned() ? seed_value.get<uint64_t>() :
                                                             static_cast<uint64_t>(seed_value.get<int64_t>());
        result.rng_seed = seed <= 0xffffffffULL ? static_cast<int64_t>(seed) : -1;
    }
    const Json::json_pointer mapping(base + "/mapping");
    result.own_mapping = document.contains(mapping);
    if (result.own_mapping) result.mapping = Mapping(document, mapping, kDefaultMapping);
    return result;
}
} // namespace Settings

inline GameSettings LoadGameSettings(uint64_t title_id, const std::string& file = SettingsFile()) {
    if (!title_id) return {};
    return Settings::ReadGameSettings(Settings::Load(file), title_id);
}

inline bool SaveGameSettings(uint64_t title_id, const GameSettings& value, const std::string& file = SettingsFile()) {
    const auto flag_ok = [](int flag) { return flag >= -1 && flag <= 1; };
    if (!title_id || !Settings::ValidChoices(value, Settings::kGameChoices, /*allow_inherited=*/true) ||
        !Settings::ValidChoices(value, Settings::kGameSpeedChoices, /*allow_inherited=*/true) ||
        value.volume > 100 || value.rng_seed < -1 || value.rng_seed > 0xffffffffLL ||
        value.rtc_offset_minutes < -kRtcOffsetLimitMinutes ||
        value.rtc_offset_minutes > kRtcOffsetLimitMinutes ||
        !flag_ok(value.hud) || !flag_ok(value.frame_gen) ||
        !flag_ok(value.mute) ||
        !flag_ok(value.vibration) ||
        !std::all_of(value.performance.begin(), value.performance.end(), flag_ok) ||
        (value.post_processing && !ValidPostProcessing(*value.post_processing)) ||
        (value.own_mapping && !ValidMapping(value.mapping))) return false;
    return Settings::Update(file, [&](Settings::Json& document) {
        auto& game = Settings::GameObject(document, title_id);
        Settings::WriteChoices(game, value, Settings::kGameChoices);
        if (value.post_processing) game["post_processing"] = *value.post_processing;
        else game.erase("post_processing");
        const auto flag = [](Settings::Json& owner, const char* name, int value) {
            if (value < 0) owner.erase(name);
            else owner[name] = value == 1;
        };
        flag(game, "fps_overlay", value.hud);
        flag(game, "frame_gen", value.frame_gen);
        flag(game, "mute", value.mute);
        flag(game, "vibration", value.vibration);
        if (value.volume < 0) game.erase("volume");
        else game["volume"] = value.volume;
        if (value.rng_seed < 0) game.erase("rng_seed");
        else game["rng_seed"] = value.rng_seed;
        if (value.own_mapping) game["mapping"] = Settings::MappingJson(value.mapping);
        else game.erase("mapping");
        auto& performance = game["performance"];
        if (!performance.is_object()) performance = Settings::Json::object();
        for (int i = 0; i < kPerformanceSwitches; ++i)
            flag(performance, Settings::kPerformanceFlags[i].name, value.performance[i]);
        Settings::WriteChoices(performance, value, Settings::kGameSpeedChoices);
        if (performance.empty()) game.erase("performance");
        // The offset is kept while the switch is off, so the value the menu showed stays after the
        // game is opened again and is there when the switch is turned on. Only the switch itself is
        // stored as absent when off.
        if (value.rtc_enabled) game["custom_rtc"] = true;
        else game.erase("custom_rtc");
        if (value.rtc_offset_minutes != 0) game["rtc_offset_minutes"] = value.rtc_offset_minutes;
        else game.erase("rtc_offset_minutes");
    });
}

// A shortcut changes only the flag in the scope that supplied it.
inline bool StoreHudEnabled(uint64_t title_id, bool enabled, const std::string& file = SettingsFile()) {
    return Settings::Update(file, [&](Settings::Json& document) {
        if (title_id && Settings::ReadGameSettings(document, title_id).hud >= 0)
            Settings::GameObject(document, title_id)["fps_overlay"] = enabled;
        else
            document["video"]["fps_overlay"] = enabled;
    });
}

namespace Settings {
inline void ApplyGamePreferences(Preferences& result, const GameSettings& game) {
    if (game.renderer >= 0) result.backend = game.renderer == 0 ? GraphicsBackend::OpenGL : GraphicsBackend::Vulkan;
    if (game.resolution >= 0) result.resolution = game.resolution;
    if (game.upscaling_filter >= 0) result.upscaling_filter = game.upscaling_filter;
    if (game.astc_textures >= 0) result.astc_textures = game.astc_textures;
    if (game.refresh >= 0) result.refresh = game.refresh;
    if (game.hud >= 0) result.hud = game.hud == 1;
    if (game.hud_size >= 0) result.hud_size = game.hud_size;
    if (game.hud_corner >= 0) result.hud_corner = game.hud_corner;
    if (game.frame_gen >= 0) result.frame_gen = game.frame_gen == 1;
    if (game.frame_gen_method >= 0) result.frame_gen_method = game.frame_gen_method;
    if (game.frame_gen_target >= 0) result.frame_gen_target = game.frame_gen_target;
    if (game.frame_gen_multiplier >= 0) result.frame_gen_multiplier = game.frame_gen_multiplier;
    if (game.post_processing) result.post_processing = *game.post_processing;
    if (game.volume >= 0) result.volume = game.volume;
    if (game.mute >= 0) result.mute = game.mute == 1;
    if (game.vibration >= 0) result.vibration = game.vibration == 1;
    if (game.language >= 0) result.language = game.language;
    if (game.own_mapping) result.mapping = game.mapping;
    result.controller = game.controller;
}

inline PerformanceSettings ReadPerformance(const Json& document, uint64_t title_id) {
    PerformanceSettings result;
    const auto read = [&](const std::string& base) {
        const std::string path = base + "/performance/";
        for (const auto& flag : kPerformanceFlags) {
            bool& field = result.*flag.field;
            field = Bool(document, Json::json_pointer(path + flag.name), field);
        }
        ReadChoices(document, path, result, kPerformanceChoices);
    };
    read("");
    if (title_id) read("/games/" + TitleKey(title_id));
    return result;
}

inline void WritePerformance(Json& owner, const PerformanceSettings& value) {
    auto& performance = owner["performance"];
    performance = Json::object();
    for (const auto& flag : kPerformanceFlags)
        performance[flag.name] = value.*flag.field;
    WriteChoices(performance, value, kPerformanceChoices);
}
} // namespace Settings

struct SessionSettings {
    Preferences preferences;
    PerformanceSettings performance;
    GameSettings game;
    bool docked;
};

// All devices and the core see the same profile and game for the lifetime of a launch.
inline SessionSettings LoadSessionSettings(uint64_t title_id, const std::string& file = SettingsFile()) {
    const auto document = Settings::Load(file);
    SessionSettings session{Settings::ReadPreferences(document), Settings::ReadPerformance(document, title_id),
                            {}, Settings::ReadGameDocked(document, title_id, file)};
    if (title_id) {
        session.game = Settings::ReadGameSettings(document, title_id);
        Settings::ApplyGamePreferences(session.preferences, session.game);
    }
    return session;
}

// Both sections must come from the same profile, even if the file changes during a read.
inline auto LoadLauncherPreferences(const std::string& file = SettingsFile()) {
    const auto document = Settings::Load(file);
    return std::pair{Settings::ReadPreferences(document), Settings::ReadPerformance(document, 0)};
}

// Validate both sections before replacing the file once.
inline bool SaveLauncherPreferences(const Preferences& value, const PerformanceSettings& speed,
                                    const std::string& file = SettingsFile()) {
    if (!Settings::ValidPreferences(value) || !Settings::ValidChoices(speed, Settings::kPerformanceChoices))
        return false;
    return Settings::Update(file, [&](Settings::Json& document) {
        Settings::WritePreferences(document, value);
        Settings::WritePerformance(document, speed);
    });
}

inline Multiplayer::Connection LoadRoomConnection(const std::string& file = SettingsFile()) {
    const auto document = Settings::Load(file);
    Multiplayer::Connection result;
    result.host = Settings::String(document, Settings::Json::json_pointer("/multiplayer/host"));
    result.nickname = Settings::String(document, Settings::Json::json_pointer("/multiplayer/nickname"));
    result.password = Settings::String(document, Settings::Json::json_pointer("/multiplayer/password"));
    const int port = Settings::Int(document, Settings::Json::json_pointer("/multiplayer/port"), 24872);
    result.port = port > 0 && port <= 65535 ? port : 24872;
    if (result.host.size() > 253) result.host.clear();
    if (result.nickname.size() > 20) result.nickname.clear();
    if (result.password.size() > 128) result.password.clear();
    return result;
}

inline bool SaveRoomConnection(const Multiplayer::Connection& value,
                               const std::string& file = SettingsFile()) {
    if (value.host.size() > 253 || value.nickname.size() > 20 || value.password.size() > 128 || !value.port)
        return false;
    return Settings::UpdateIfChanged(file, [&](Settings::Json& document) {
        auto& room = document["multiplayer"];
        if (room["host"] == value.host && room["port"] == value.port &&
            room["nickname"] == value.nickname && room["password"] == value.password) return false;
        room["host"] = value.host;
        room["port"] = value.port;
        room["nickname"] = value.nickname;
        room["password"] = value.password;
        return true;
    });
}

// Joining a public room must never rewrite the private address or password.
inline bool SaveRoomNickname(const std::string& nickname, const std::string& file = SettingsFile()) {
    if (nickname.size() > 20) return false;
    return Settings::UpdateIfChanged(file, [&](Settings::Json& document) {
        auto& saved = document["multiplayer"]["nickname"];
        if (saved == nickname) return false;
        saved = nickname;
        return true;
    });
}

inline int AudioVolume(const Preferences& value) {
    return value.mute ? 0 : 0x8000 * value.volume / 100;
}
} // namespace Eden
