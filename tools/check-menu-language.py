#!/usr/bin/env python3
# ProsperoEden - Settings > Appearance > Menu language offers the catalogs the app ships.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later
"""check-menu-language.py

The menu language list (headless/prosperoeden/pe/ui/menu_languages.hpp) names, for each row, the
catalog its text is read from (headless/prosperoeden/ui/lang/<tag>.po). This fails when

  - a row names a catalog the app does not ship (the menu would show English for it),
  - a catalog the app ships is not offered (only the console's language could reach it),
  - the setting is not carried through the settings file and the services between the menu and
    the launcher (the choice would be lost or never applied).
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LAUNCHER = ROOT / "headless/prosperoeden"
LANGUAGES = LAUNCHER / "pe/ui/menu_languages.hpp"
CATALOGS = LAUNCHER / "ui/lang"


def main():
    problems = []
    text = LANGUAGES.read_text(encoding="utf-8")
    tags = re.findall(r'\{"([a-zA-Z0-9-]+)",', text)
    shipped = {path.stem for path in CATALOGS.glob("*.po")}
    # English is the text in the code: it has no catalog.
    offered = {tag for tag in tags if tag != "en-US"}
    for tag in sorted(offered - shipped):
        problems.append(f"{LANGUAGES.name}: {tag} has no {CATALOGS.relative_to(ROOT)}/{tag}.po")
    for tag in sorted(shipped - offered):
        problems.append(f"{LANGUAGES.name}: {tag}.po is not offered in the menu")

    store = (ROOT / "headless/settings_store.h").read_text(encoding="utf-8")
    if '"/launcher/menu_language"' not in store or "std::string menu_language;" not in store:
        problems.append("settings_store.h does not carry menu_language")
    services = (LAUNCHER / "eden_services.cpp").read_text(encoding="utf-8")
    settings_service = (LAUNCHER / "eden_settings.cpp").read_text(encoding="utf-8")
    for statement in ("menu_language_index(saved.menu_language)", "menu_language_tag(preferences.menu_language)"):
        if statement not in settings_service:
            problems.append(f"eden_settings.cpp does not map {statement}")
    # A scan translates on its own thread: it must keep the catalog it started with.
    if "const pe::CatalogSnapshot text;" not in services:
        problems.append("eden_services.cpp lets a scan translate from the catalog the menu can reload")
    # Follow the metadata from the scan to the home screen. Only a cache miss
    # should read the last ROM. A new language selects from the existing names.
    home = services.partition("EdenServices::home()")[2].partition("if (history.empty()")[0]
    scan = services.partition("EdenServices::games()")[2].partition("lock.unlock()")[0]
    if not re.search(r"if \(file == last_file\)\s*\{\s*scanned_ = std::move\(metadata\);"
                     r"\s*scanned_file_ = file;", scan):
        problems.append("eden_services.cpp does not retain the last game's names from the scan")
    miss = re.search(r"if \(scanned_file_ != home\.last_file\)\s*\{([^{}]*)\}", home)
    if (not miss or "ReadLocalGame(last_path," not in miss.group(1) or
            home.count("ReadLocalGame(") != 1 or "LocalizeGame(scanned_," not in home[miss.end():]):
        problems.append("eden_services.cpp must reuse the last game's metadata when the menu language changes")
    frontend = (LAUNCHER / "frontend.cpp").read_text(encoding="utf-8")
    for statement in ("ApplyInitialLanguage(font, preferred_language)",
                      "ApplyLanguage(font, RequestedLanguageTag(chosen))",
                      "LanguageCandidates(menu_language)"):
        if statement not in frontend:
            problems.append(f"frontend.cpp does not apply the choice: {statement}")
    runtime = (LAUNCHER / "pe/ui/runtime_launcher.cpp").read_text(encoding="utf-8")
    if not re.search(r"\bv\.menu_language\s*=\s*before\.menu_language;", runtime):
        problems.append("runtime_launcher.cpp lets a pack's preference patch reset the menu language")

    # The list animates: move() only sets the springs' targets, so the frame update must advance it.
    launcher = (LAUNCHER / "pe/ui/launcher.cpp").read_text(encoding="utf-8")
    settings = (LAUNCHER / "pe/ui/settings.cpp").read_text(encoding="utf-8")
    if ("options_.update(dt, dialogs_, prefs_, t.cursor_spring);" not in launcher or
            "options_.reset(modal, selected, count, prefs_);" not in launcher or
            "OptionList::layout_for(modal).visible > 0 ? dialog_rows(modal) : 0" not in launcher or
            not re.search(r"void OptionList::update\([^{}]*\{[^}]*rows\.update\(dt\);", settings) or
            not re.search(r"void OptionList::reset\([^}]*rows\.reset\(count, selected\);", settings) or
            "open_modal(Modal::menu_language, prefs_.menu_language);" not in settings or
            not re.search(r"case Modal::menu_language:\s*case Modal::accent:\s*"
                          r"return \{[^}]*kAccentRowsShown\};", settings)):
        problems.append("the menu language list must open and animate with the scrolling settings dialogs")
    # read_home() waits for the metadata reader, which a scan holds: the frame must not call it.
    if "home_.text_stale" not in launcher or "if (!library_.scanning())" not in launcher:
        problems.append("launcher.cpp reads the home text while a scan can hold the metadata reader")
    library = (LAUNCHER / "pe/ui/library.cpp").read_text(encoding="utf-8")
    if "home_.text_stale = true;" not in library:
        problems.append("library.cpp lets read_home() wait for a scan that holds the metadata reader")
    for problem in problems:
        print(f"check-menu-language: {problem}", file=sys.stderr)
    if problems:
        return 1
    print("check-menu-language: every offered language has its catalog, and the choice reaches the launcher")
    return 0


if __name__ == "__main__":
    sys.exit(main())
