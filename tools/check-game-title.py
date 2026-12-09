#!/usr/bin/env python3
# ProsperoEden - The Library shows a game's name in the language it will use.
# SPDX-License-Identifier: GPL-3.0-or-later
"""check-game-title.py

`PickTitle` decides which of a game's NACP names the Library shows. An update's control data
replaces the game's at run time, so its name for the game's language comes first; the game's own
name for that language is the fallback when the update has none, and the game's first usable name
is the last resort. The game's names are checked with `UsableName` (game_name.h) before one is
shown, and an update can have a name that is empty or is not text.
"""

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix="eden-game-title-") as tmp:
        source = Path(tmp) / "test.cpp"
        binary = Path(tmp) / "test"
        source.write_text(
            '#include "game_title.h"\n'
            "#include <cassert>\n"
            "#include <string>\n"
            "#include <vector>\n"
            "int main() {\n"
            "    const std::vector<std::string> none;\n"
            "    std::vector<std::string> base(16);\n"
            "    std::vector<std::string> update(16);\n"
            '    base[0] = "Base English";\n'
            '    base[14] = "\u7b80\u4f53\u4e2d\u6587";\n'
            "\n"
            "    // An update without a name for the language leaves the game's own name.\n"
            "    assert(Eden::PickTitle(update, base, 14) == \"\u7b80\u4f53\u4e2d\u6587\");\n"
            "    // The update's name for that language comes first.\n"
            '    update[14] = "\u66f4\u65b0\u7b80\u4f53";\n'
            "    assert(Eden::PickTitle(update, base, 14) == \"\u66f4\u65b0\u7b80\u4f53\");\n"
            "    // The update's first usable name does not win over the game's name for the language.\n"
            '    update[0] = "Update English";\n'
            "    assert(Eden::PickTitle(update, base, 14) == \"\u66f4\u65b0\u7b80\u4f53\");\n"
            "\n"
            "    // No name for the language anywhere: the game's first usable name, as before.\n"
            "    update[14].clear();\n"
            "    base[14].clear();\n"
            '    assert(Eden::PickTitle(update, base, 14) == "Base English");\n'
            "    assert(Eden::PickTitle(none, base, 14) == \"Base English\");\n"
            "    assert(Eden::PickTitle(none, base, -1) == \"Base English\");\n"
            "\n"
            "    // No game name at all: the update's first usable name, then nothing.\n"
            "    const std::vector<std::string> only_update = [] {\n"
            "        std::vector<std::string> names(16);\n"
            '        names[0] = "Update English";\n'
            "        return names;\n"
            "    }();\n"
            '    assert(Eden::PickTitle(only_update, none, -1) == "Update English");\n'
            "    assert(Eden::PickTitle(only_update, none, 14) == \"Update English\");\n"
            "    assert(Eden::PickTitle(none, none, 14).empty());\n"
            "\n"
            "    // Names that are not text are skipped; an out-of-range language has no preference.\n"
            "    std::vector<std::string> blank(16, \"\\xef\\xbb\\xbf\");\n"
            "    assert(Eden::PickTitle(blank, blank, 14).empty());\n"
            '    base[0] = "Base English";\n'
            "    assert(Eden::PickTitle(blank, base, 99) == \"Base English\");\n"
            "\n"
            "    // Look-alike characters are written as the plain letters they stand for.\n"
            "    std::vector<std::string> roman(16);\n"
            '    roman[0] = "\\xe2\\x85\\xa1";\n'
            '    assert(Eden::PickTitle(roman, none, -1) == "II");\n'
            "}\n",
            encoding="utf-8",
        )
        subprocess.run(
            ["g++", "-std=c++20", "-I", str(ROOT / "headless"), str(source), "-o", str(binary)],
            check=True,
        )
        subprocess.run([str(binary)], check=True)
    print("PickTitle: update name, game name and first usable fallback PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
