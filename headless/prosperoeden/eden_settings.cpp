// SPDX-License-Identifier: GPL-3.0-or-later
#include "eden_services.h"

#include "assets_dir.h"
#include "diagnostics.h"
#include "multiplayer_logging.h"
#include "pe/core/strings.hpp"
#include "pe/ui/menu_languages.hpp"
#include "reshade_folder.h"
#include "settings_store.h"
#include "video_core/post_processing/fx_preset.h"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <iterator>
#include <sys/stat.h>
#include <tuple>

namespace {
using pe::tr;

// The labels of a setting, in the player's language (tools/launcher/strings.py lists them).
template <std::size_t N>
std::vector<std::string> Labels(const char* const (&values)[N]) {
    std::vector<std::string> labels;
    for (const char* value : values) labels.emplace_back(tr(value));
    return labels;
}

// A label list built from the catalog, kept until the catalog changes: Settings > Appearance >
// Menu language loads another one while the launcher runs, and then the list is built again.
struct LabelCache {
    std::vector<std::string> labels;
    std::size_t built = static_cast<std::size_t>(-1);
    template <std::size_t N>
    const std::vector<std::string>& get(const char* const (&values)[N]) {
        if (built != pe::catalog().generation()) {
            labels = Labels(values);
            built = pe::catalog().generation();
        }
        return labels;
    }
};
} // namespace

bool EdenServices::docked(std::uint64_t title_id) { return Eden::LoadGameDocked(title_id); }

bool EdenServices::set_docked(std::uint64_t title_id, bool docked) {
    return Eden::SaveGameDocked(title_id, docked);
}

static_assert(std::tuple_size_v<decltype(pe::ui::GameSettings::performance)> == Eden::kPerformanceSwitches);
static_assert(std::ranges::equal(pe::ui::kSpeedLimitPercents, Eden::kSpeedLimitPercent),
              "the launcher's speed limits differ");
static_assert(std::ranges::equal(pe::ui::kSlowSpeedPercents, Eden::kSlowSpeedPercent),
              "the launcher's slow speeds differ");
static_assert(std::ranges::equal(pe::ui::kTurboSpeedPercents, Eden::kTurboSpeedPercent),
              "the launcher's turbo speeds differ");

namespace {
// Fields with identical representations in the launcher and the store travel both ways.
// Keep translations (backend, labels and preset names) at the service boundary.
void CopyCommonSettings(const auto& from, auto& to) {
    to.resolution = from.resolution;
    to.refresh = from.refresh;
    to.hud = from.hud;
    to.hud_size = from.hud_size;
    to.hud_corner = from.hud_corner;
    to.frame_gen = from.frame_gen;
    to.frame_gen_method = from.frame_gen_method;
    to.frame_gen_target = from.frame_gen_target;
    to.frame_gen_multiplier = from.frame_gen_multiplier;
    to.volume = from.volume;
    to.mute = from.mute;
    to.vibration = from.vibration;
    to.language = from.language;
    to.mapping = from.mapping;
}

void CopyGameSettings(const auto& from, auto& to) {
    CopyCommonSettings(from, to);
    to.renderer = from.renderer;
    to.controller = from.controller;
    to.own_mapping = from.own_mapping;
    to.performance = from.performance;
    to.rng_seed = from.rng_seed;
    to.speed_limit = from.speed_limit;
    to.slow_speed = from.slow_speed;
    to.turbo_speed = from.turbo_speed;
    to.rtc_enabled = from.rtc_enabled;
    to.rtc_offset_minutes = from.rtc_offset_minutes;
}

void CopyPreferences(const auto& from, auto& to) {
    CopyCommonSettings(from, to);
    to.hud_colors = from.hud_colors;
    to.hud_fields = from.hud_fields;
    to.detailed_logging = from.detailed_logging;
    to.immediate_logs = from.immediate_logs;
    to.output = from.output;
    to.vibration_strength = from.vibration_strength;
    to.menu_volume = from.menu_volume;
    to.large_text = from.large_text;
    to.high_contrast = from.high_contrast;
    to.reduce_motion = from.reduce_motion;
    to.theme = from.theme;
    to.accent = from.accent;
    to.wallpaper = from.wallpaper;
    to.update_notices = from.update_notices;
    to.menu_bind = from.menu_bind;
}
} // namespace

pe::ui::GameSettings EdenServices::game_settings(std::uint64_t title_id) {
    const Eden::GameSettings saved = Eden::LoadGameSettings(title_id);
    pe::ui::GameSettings result;
    CopyGameSettings(saved, result);
    result.filter = saved.upscaling_filter;
    result.astc = saved.astc_textures;
    ReadPostPresets(title_id);
    result.post_processing = saved.post_processing ? PostPresetIndex(*saved.post_processing) : -1;
    return result;
}

bool EdenServices::set_game_settings(std::uint64_t title_id, const pe::ui::GameSettings& settings) {
    Eden::GameSettings value;
    CopyGameSettings(settings, value);
    value.upscaling_filter = settings.filter;
    value.astc_textures = settings.astc;
    if (settings.post_processing >= 0) {
        ReadPostPresets(title_id);
        value.post_processing = PostPresetName(settings.post_processing);
    }
    const bool saved = Eden::SaveGameSettings(title_id, value);
    if (!saved) Eden::Report("settings", "Could not write game settings");
    return saved;
}

pe::ui::Preferences EdenServices::preferences() {
    const Eden::Preferences saved = Eden::LoadPreferences();
    pe::ui::Preferences result;
    CopyPreferences(saved, result);
    result.renderer = saved.backend == Eden::GraphicsBackend::OpenGL ? 0 : 1;
    result.filter = saved.upscaling_filter;
    result.astc = saved.astc_textures;
    ReadPostPresets();
    result.post_processing = PostPresetIndex(saved.post_processing);
    result.menu_language = pe::ui::menu_language_index(saved.menu_language);
    // Settings > Performance: the general values (settings_store.h).
    const Eden::PerformanceSettings speed = Eden::LoadPerformance(0);
    result.block_list = speed.block_list;
    result.async_shaders = speed.async_shaders;
    result.fast_gpu = speed.fast_gpu;
    result.unsafe_cpu = speed.unsafe_cpu;
    result.unsafe_dma = speed.unsafe_dma;
    result.reactive_flushing = speed.reactive_flushing;
    result.skip_invalidation = speed.skip_invalidation;
    result.compact_memory = speed.compact_memory;
    result.memory_layout = speed.memory_layout;
    result.speed_limit = speed.speed_limit;
    result.slow_speed = speed.slow_speed;
    result.turbo_speed = speed.turbo_speed;
    return result;
}

bool EdenServices::set_preferences(const pe::ui::Preferences& preferences) {
    Eden::Preferences value;
    CopyPreferences(preferences, value);
    value.backend = preferences.renderer == 0 ? Eden::GraphicsBackend::OpenGL : Eden::GraphicsBackend::Vulkan;
    value.upscaling_filter = preferences.filter;
    value.astc_textures = preferences.astc;
    value.post_processing = PostPresetName(preferences.post_processing);
    value.menu_language = pe::ui::menu_language_tag(preferences.menu_language);
    Eden::PerformanceSettings speed = Eden::LoadPerformance(0);
    speed.block_list = preferences.block_list;
    speed.async_shaders = preferences.async_shaders;
    speed.fast_gpu = preferences.fast_gpu;
    speed.unsafe_cpu = preferences.unsafe_cpu;
    speed.unsafe_dma = preferences.unsafe_dma;
    speed.reactive_flushing = preferences.reactive_flushing;
    speed.skip_invalidation = preferences.skip_invalidation;
    speed.compact_memory = preferences.compact_memory;
    // One of the layouts, whatever reached the launcher: a value outside them would make the whole
    // save fail, and with it every other setting on the page (settings_store.h's SavePerformance).
    speed.memory_layout = std::clamp(preferences.memory_layout, 0,
                                     static_cast<int>(std::size(Eden::kMemoryLayoutKeys)) - 1);
    speed.speed_limit = std::clamp(preferences.speed_limit, 0,
                                   static_cast<int>(std::size(Eden::kSpeedLimitKeys)) - 1);
    speed.slow_speed = std::clamp(preferences.slow_speed, 0,
                                  static_cast<int>(std::size(Eden::kSlowSpeedKeys)) - 1);
    speed.turbo_speed = std::clamp(preferences.turbo_speed, 0,
                                   static_cast<int>(std::size(Eden::kTurboSpeedKeys)) - 1);
    const bool saved = Eden::SavePreferences(value) && Eden::SavePerformance(0, speed);
    if (!saved) Eden::Report("settings", "Could not write preferences");
    if (saved) Eden::Multiplayer::SetDetailedLogging(value.detailed_logging);
    return saved;
}

const std::vector<std::string>& EdenServices::resolution_labels() {
    static LabelCache cache;
    return cache.get(Eden::kResolutionLabels);
}

const std::vector<std::string>& EdenServices::resolution_keys() {
    static LabelCache cache;
    return cache.get(Eden::kResolutionKeys);
}

// The library is the user's own copy from Lossless Scaling: <user folder>/lossless/Lossless.dll.
int EdenServices::frame_gen_state() {
#ifdef EDEN_PS5_FRAMEGEN
    return Eden::FileExists(Eden::UserDir() + "/lossless/Lossless.dll") ? 2 : 1;
#else
    return 0;
#endif
}

// MihawkGen weights: <user folder>/mihawkgen/network.fgw, or bundled in the app.
int EdenServices::mihawkgen_state() {
#ifdef EDEN_PS5_MIHAWKGEN
    if (Eden::FileExists(Eden::UserDir() + "/mihawkgen/network.fgw")) return 2;
    if (Eden::FileExists(Eden::AppDir() + "/mihawkgen/network.fgw")) return 2;
    return 1;
#else
    return 0;
#endif
}

const std::vector<std::string>& EdenServices::filter_labels() {
    static LabelCache cache;
    return cache.get(Eden::kUpscalingFilterLabels);
}

void EdenServices::ReadPostPresets(std::optional<std::uint64_t> title_id) {
    // Eden writes its bundled presets into post_presets the first time, then lists that folder:
    // "Off", then those. A game in its own folder adds the presets of that folder's reshade/
    // (reshade_folder.h) after them. So an index means the same preset in the general settings and
    // in a game's (the general settings read again while a game's are open keep the game's list),
    // and the general settings offer the shared ones only (post_processing_shared).
    if (title_id) post_title_ = *title_id;
    const auto names = [](std::vector<std::string>& list) {
        for (const auto& preset : VideoCore::GetFxPresetCatalog())
            if (!preset.name.empty() && Eden::ValidPostProcessing(preset.name) &&
                std::find(list.begin() + 1, list.end(), preset.name) == list.end())
                list.push_back(preset.name);
    };
    (void)Eden::Reshade::SetGameFolder({});
    VideoCore::ReloadFxPresetCatalog();
    post_presets_ = {tr("Off")};
    names(post_presets_);
    post_generation_ = pe::catalog().generation();
    post_shared_ = static_cast<int>(post_presets_.size());
    const std::string folder = post_title_ ? ModPlaces(post_title_).game_folder : std::string{};
    if (Eden::Reshade::SetGameFolder(folder)) {
        VideoCore::ReloadFxPresetCatalog();
        names(post_presets_);
    }
}

int EdenServices::post_processing_shared() {
    if (post_presets_.empty()) ReadPostPresets();
    return post_shared_;
}

// "" (off) is 0; a name the console has no preset of any more reads as off.
int EdenServices::PostPresetIndex(const std::string& name) const {
    for (std::size_t i = 1; i < post_presets_.size(); ++i)
        if (post_presets_[i] == name) return static_cast<int>(i);
    return 0;
}

std::string EdenServices::PostPresetName(int index) const {
    return index > 0 && index < static_cast<int>(post_presets_.size()) ? post_presets_[index] : std::string{};
}

const std::vector<std::string>& EdenServices::post_processing_labels() {
    if (post_presets_.empty() || post_generation_ != pe::catalog().generation()) ReadPostPresets();
    return post_presets_;
}

const std::vector<std::string>& EdenServices::astc_labels() {
    static LabelCache cache;
    return cache.get(Eden::kAstcTextureLabels);
}

const std::vector<std::string>& EdenServices::language_labels() {
    static LabelCache cache;
    return cache.get(Eden::kLanguageLabels);
}

std::string EdenServices::language_region(int language) {
    static constexpr const char* kRegions[] = {TR("Japan"), TR("USA"), TR("Europe"), TR("Australia"), TR("China"),
                                               TR("Korea"), TR("Taiwan")};
    if (language < 0 || language >= int(std::size(Eden::kLanguageRegions))) return {};
    return tr(kRegions[Eden::kLanguageRegions[language]]);
}

// Where a game's mods are (headless/mods.h): the game files folder's mods/ and cheats/, and the
// game's own folder in roms/ when the Library found it in one.
Eden::Mods::Places EdenServices::ModPlaces(std::uint64_t title_id) {
    Eden::Mods::Places places{Eden::AssetsPath("mods"), Eden::AssetsPath("cheats"), {}};
    const std::lock_guard lock(game_folders_lock_);
    if (const auto found = game_folders_.find(title_id); found != game_folders_.end()) places.game_folder = found->second;
    return places;
}

// Mods (headless/mods.h): what a game has, which of them are switched off and which cheats are
// chosen (settings_store.h).
std::vector<pe::ui::Mod> EdenServices::mods(std::uint64_t title_id) {
    std::vector<pe::ui::Mod> result;
    const auto off = Eden::LoadDisabledMods(title_id);
    const auto chosen = Eden::LoadChosenCheats(title_id);
    for (const Eden::Mods::Mod& mod : Eden::Mods::List(ModPlaces(title_id), title_id)) {
        std::string kind;
        const auto add = [&kind](const char* text) {
            if (!kind.empty()) kind += ", ";
            kind += tr(text);
        };
        if (mod.kinds & Eden::Mods::kCode) add(TR("Patch"));
        if (mod.kinds & Eden::Mods::kFiles) add(TR("Files"));
        if (mod.kinds & Eden::Mods::kCheats) add(TR("Cheats"));
        result.push_back({mod.name, kind, std::find(off.begin(), off.end(), mod.name) == off.end(), {},
                          Eden::Mods::CheatsOnly(mod)});
        for (const auto& cheat : mod.cheats)
            result.back().cheats.push_back(
                {cheat.name, std::find(chosen.begin(), chosen.end(), cheat.id) != chosen.end()});
    }
    return result;
}

// Every cheat of a game (headless/mods.h), whichever of its mods holds it.
std::vector<pe::ui::GameCheat> EdenServices::cheats(std::uint64_t title_id) {
    std::vector<pe::ui::GameCheat> result;
    for (const auto& item : Eden::Mods::CheatItems(Eden::Mods::List(ModPlaces(title_id), title_id),
                                                   Eden::LoadDisabledMods(title_id), Eden::LoadChosenCheats(title_id),
                                                   Eden::LoadCheatsOff(title_id)))
        result.push_back({item.mod, item.name, item.on});
    return result;
}

// A cheat is switched where its kind keeps it: chosen among its mod's several, its mod's own
// switch for a mod of one cheat alone, or on its own beside a mod's patches or files.
bool EdenServices::set_cheat_enabled(std::uint64_t title_id, const std::string& name, const std::string& cheat,
                                     bool enabled) {
    using Switch = Eden::Mods::CheatItem::Switch;
    bool saved = false;
    const auto mods = Eden::Mods::List(ModPlaces(title_id), title_id);
    for (const auto& item : Eden::Mods::CheatItems(mods, {}, {}, {})) {
        if (item.mod != name || item.name != cheat) continue;
        if (item.by == Switch::mod) {
            saved = Eden::SaveModEnabled(title_id, name, enabled);
        } else if (item.by == Switch::own) {
            saved = Eden::SaveCheatOff(title_id, Eden::Cheats::Key(name, cheat), !enabled);
        } else {
            for (const Eden::Mods::Mod& mod : mods)
                if (mod.name == name)
                    saved = Eden::SaveChosenCheats(
                        title_id, Eden::Mods::ChooseCheat(mod, cheat, enabled, Eden::LoadChosenCheats(title_id)));
        }
        break;
    }
    if (!saved) Eden::Report("settings", "Could not write the game's cheats");
    return saved;
}

bool EdenServices::cheats_enabled(std::uint64_t title_id) { return Eden::LoadCheatsEnabled(title_id); }

bool EdenServices::set_cheats_enabled(std::uint64_t title_id, bool enabled) {
    const bool saved = Eden::SaveCheatsEnabled(title_id, enabled);
    if (!saved) Eden::Report("settings", "Could not write the game's cheats switch");
    return saved;
}

// A game in its own folder keeps its cheat files there; any other, in cheats/<title ID>/.
std::string EdenServices::cheats_folder(std::uint64_t title_id) {
    if (const std::string folder = ModPlaces(title_id).game_folder; !folder.empty())
        return "roms/" + std::filesystem::path(folder).filename().string() + "/cheats/";
    return "cheats/" + Eden::Mods::TitleName(title_id) + "/";
}

bool EdenServices::set_mod_enabled(std::uint64_t title_id, const std::string& name, bool enabled) {
    const bool saved = Eden::SaveModEnabled(title_id, name, enabled);
    if (!saved) Eden::Report("settings", "Could not write the game's mods");
    return saved;
}

bool EdenServices::mods_enabled(std::uint64_t title_id) { return Eden::LoadModsEnabled(title_id); }

bool EdenServices::set_mods_enabled(std::uint64_t title_id, bool enabled) {
    const bool saved = Eden::SaveModsEnabled(title_id, enabled);
    if (!saved) Eden::Report("settings", "Could not write the game's mods switch");
    return saved;
}

// A game in its own folder keeps its mods there; any other, in mods/<title ID>/.
std::string EdenServices::mods_folder(std::uint64_t title_id) {
    if (const std::string folder = ModPlaces(title_id).game_folder; !folder.empty())
        return "roms/" + std::filesystem::path(folder).filename().string() + "/mods/";
    return "mods/" + Eden::Mods::TitleName(title_id) + "/";
}

bool EdenServices::make_mods_folder(std::uint64_t title_id) {
    if (const std::string folder = ModPlaces(title_id).game_folder; !folder.empty())
        return mkdir((folder + "/mods").c_str(), 0777) == 0 || errno == EEXIST;
    const std::string root = Eden::AssetsPath("mods");
    if (!Eden::Mods::TitleFolder(root, title_id).empty()) return true;
    (void)mkdir(root.c_str(), 0777);
    return mkdir(Eden::Mods::TitleFolderToCreate(root, title_id).c_str(), 0777) == 0;
}
