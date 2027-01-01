// ProsperoEden - Settings screens and the option list shared with game settings.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pe/ui/navigation.hpp"
#include "pe/ui/services.hpp"
#include "pe/ui/widgets.hpp"

#include <array>
#include <string>
#include <tuple>
#include <vector>

namespace pe::ui
{

struct SettingsPage
{
    ListView categories;
    std::array<tween::Spring, 13> highlights{};
    tween::Spring section;
    ListView language;
    ListView hud; // nested under Video, which keeps its position
    std::vector<std::string> wallpapers;

    void reset_categories(int selected);
    void update(float dt, bool rail_focus, float responsiveness);
};

struct OptionList
{
    struct Layout
    {
        float top;
        float pitch;
        float height;
        int visible = 0; // zero if all rows fit
    };

    static Layout layout_for(Modal modal);
    static constexpr std::size_t switch_count = std::tuple_size_v<decltype(GameSettings::performance)>;
    static std::array<bool, switch_count> switch_states(Modal modal, const Preferences &prefs);
    float row_top(Modal modal, int index) const;
    void reset(Modal modal, int selected, int count, const Preferences &prefs);
    void update(float dt, const DialogState &dialogs, const Preferences &prefs, float responsiveness);

    int row = 0;
    ListView rows;
    tween::Spring cursor;
    std::array<tween::Spring, switch_count> switches{};
};

enum class MappingTarget { all_games, game, menu };

struct MappingPage
{
    MappingTarget target = MappingTarget::all_games;
    ListView rows;
    void open(MappingTarget selected);
};

struct ProfilePage
{
    std::vector<Profile> profiles;
    std::string playing;
    ListView rows;
    int remove = -1; // Square must be pressed twice on the same row

    int read(ProfileService &service);
    int row_count() const;
    void open(ProfileService &service);
};

struct FileBrowser
{
    std::string path;
    std::vector<std::string> entries; // ".." first unless at "/", then subfolders
    ListView rows;
    FolderInfo info;

    void open(FileService &service);
    bool browse_to(FileService &service, const std::string &directory);
    bool enter_selected(FileService &service);
};

} // namespace pe::ui
