// ProsperoEden - The launcher's text in the player's language.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Marks English text that is translated where it is used (in tables that cannot call tr()).
// tools/launcher/strings.py collects it for the catalogs.
#define TR(text) text

namespace pe
{

// The code holds the English text. A catalog (ui/lang/<code>.po, gettext's msgid/msgstr pairs)
// gives another language; text a catalog does not have stays English.
class Catalog
{
  public:
    struct Hash
    {
        using is_transparent = void;
        std::size_t operator()(std::string_view text) const
        {
            return std::hash<std::string_view>{}(text);
        }
    };
    // One catalog's entries, by their English text. Immutable once built, so a snapshot can keep
    // it while the menu loads another one (Settings > Appearance > Menu language).
    using Text = std::unordered_map<std::string, std::string, Hash, std::equal_to<>>;

    // Replaces the entries with those of a .po file; returns how many it holds.
    std::size_t load(std::string_view po, std::string_view tag = {});
    void clear(std::string_view tag = {});
    // The translation, or the English text itself. A thread holding a CatalogSnapshot reads its
    // entries; the menu thread reads the one in use.
    std::string_view find(std::string_view english) const;
    std::size_t size() const;
    // A number that changes whenever the catalog is loaded or cleared: what caches text built
    // from it (a list of labels, say) compare to know they are out of date.
    std::size_t generation() const;
    // The entries in use now, with their language tag when requested.
    std::shared_ptr<const Text> snapshot(std::string* tag = nullptr) const;
    // Whether check(translation) holds for every entry.
    template <typename Check> bool every(Check &&check) const
    {
        const std::shared_ptr<const Text> entries = snapshot();
        for (const auto &entry : *entries)
            if (!check(std::string_view{entry.second}))
                return false;
        return true;
    }

  private:
    mutable std::mutex lock_;
    std::shared_ptr<const Text> entries_ = std::make_shared<const Text>();
    std::string tag_;
    std::size_t generation_ = 0;
};

// Holds the catalog a thread translates with, from its construction to its destruction: the menu
// can load another one meanwhile, and this thread keeps the text it started with. Construct one at
// the start of work that reads tr() on a thread other than the menu's (a library scan).
class CatalogSnapshot
{
  public:
    CatalogSnapshot();
    ~CatalogSnapshot();
    CatalogSnapshot(const CatalogSnapshot &) = delete;
    CatalogSnapshot &operator=(const CatalogSnapshot &) = delete;
    std::string_view language_tag() const { return tag_; }

  private:
    std::string tag_;
    std::shared_ptr<const Catalog::Text> held_;
    const Catalog::Text *outer_ = nullptr;
};

// The catalog every tr() reads. Load it before the first screen is built.
Catalog &catalog();

// The catalogs to try for a system language tag, the best first: the tag itself, then the same
// language as written elsewhere ("fr-CA": fr-CA, fr-FR). English ("en-US", "en-GB") needs none.
std::vector<std::string> catalog_candidates(std::string_view tag);

// The text in the player's language. The pointer is the catalog's (or english itself): it stays
// valid while the calling thread's CatalogSnapshot lives, or until the menu thread loads the
// catalog again when it holds none.
const char *tr(const char *english);
std::string tr(const std::string &english);

// Puts values where the pattern says {0}, {1}...: fill(tr("{0} OF {1}"), {"3", "12"}).
std::string fill(std::string_view pattern, std::initializer_list<std::string_view> values);

} // namespace pe
