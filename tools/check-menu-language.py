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
    for statement in ("menu_language_index(saved.menu_language)", "menu_language_tag(preferences.menu_language)"):
        if statement not in services:
            problems.append(f"eden_services.cpp does not map {statement}")
    # A scan translates on its own thread: it must keep the catalog it started with.
    if "const pe::CatalogSnapshot text;" not in services:
        problems.append("eden_services.cpp lets a scan translate from the catalog the menu can reload")
    # The home text comes from what the scan read, not another metadata read on the menu thread.
    if "ScannedFacts(home.last_file, &facts)" not in services:
        problems.append("eden_services.cpp rereads the last game's metadata for the home screen")
    frontend = (LAUNCHER / "frontend.cpp").read_text(encoding="utf-8")
    for statement in ("ApplyInitialLanguage(font, preferred_language)",
                      "ApplyLanguage(font, RequestedLanguageTag(chosen))",
                      "LanguageCandidates(menu_language)"):
        if statement not in frontend:
            problems.append(f"frontend.cpp does not apply the choice: {statement}")
    runtime = (LAUNCHER / "pe/ui/runtime_launcher.cpp").read_text(encoding="utf-8")
    if "v.menu_language=before.menu_language;" not in runtime:
        problems.append("runtime_launcher.cpp lets a pack's preference patch reset the menu language")

    # The list animates: move() only sets the springs' targets, so the frame update must advance it.
    launcher = (LAUNCHER / "pe/ui/launcher.cpp").read_text(encoding="utf-8")
    if "menu_language_rows_.update(dt);" not in launcher:
        problems.append("launcher.cpp does not animate the menu language list (menu_language_rows_.update)")
    # read_home() waits for the metadata reader, which a scan holds: the frame must not call it.
    if "home_text_stale_" not in launcher or "if (!scan_.valid())" not in launcher:
        problems.append("launcher.cpp reads the home text while a scan can hold the metadata reader")
    library = (LAUNCHER / "pe/ui/library.cpp").read_text(encoding="utf-8")
    if "home_text_stale_ = true;" not in library:
        problems.append("library.cpp lets read_home() wait for a scan that holds the metadata reader")
    # An update's Control replaces the game's. Its titles must reach the display chooser, or a game
    # whose menu-language name only an update carries (Mario Kart 8, Breath of the Wild) keeps the
    # English name it showed before.
    bridge = (ROOT / "headless/metadata_bridge.cpp").read_text(encoding="utf-8")
    if "ReadDisplayTitles" not in bridge or "&addons.titles" not in bridge:
        problems.append("metadata_bridge.cpp does not read an update's NACP titles")
    if "ScannedUpdateTitles(metadata.title_id" not in services:
        problems.append("eden_services.cpp does not offer an update's titles to LocalizedGameTitle")
    for problem in problems:
        print(f"check-menu-language: {problem}", file=sys.stderr)
    if problems:
        return 1
    print("check-menu-language: every offered language has its catalog, and the choice reaches the launcher")
    return 0


if __name__ == "__main__":
    sys.exit(main())
