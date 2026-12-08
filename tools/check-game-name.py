#!/usr/bin/env python3
# ProsperoEden - A game's name must have a character that can be seen.
# SPDX-License-Identifier: GPL-3.0-or-later
"""check-game-name.py

`UsableName` decides whether a NACP name is shown or the next language is tried. A name made
only of the byte-order mark or variation selectors has no shape; treating it as usable leaves the
Library with an empty title and stops the fallback. The console renderer already draws these
characters as nothing (headless/prosperoeden/pe/gfx/font.cpp).
"""

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix="eden-game-name-") as tmp:
        source = Path(tmp) / "test.cpp"
        binary = Path(tmp) / "test"
        source.write_text(
            '#include "game_name.h"\n'
            "#include <cassert>\n"
            "int main() {\n"
            '    assert(!Eden::UsableName("\\xef\\xbb\\xbf"));  // U+FEFF BOM\n'
            '    assert(!Eden::UsableName("\\xef\\xb8\\x80"));  // U+FE00 VS1\n'
            '    assert(!Eden::UsableName("\\xef\\xb8\\x8f"));  // U+FE0F VS16\n'
            '    assert(!Eden::UsableName("\\xf3\\xa0\\x84\\x80"));  // U+E0100 VS17\n'
            '    assert(!Eden::UsableName("\\xef\\xbb\\xbf\\xef\\xb8\\x8f"));\n'
            '    assert(Eden::UsableName("Game"));\n'
            '    assert(Eden::UsableName("\\xef\\xbb\\xbf" "Game"));\n'
            "}\n",
            encoding="utf-8",
        )
        subprocess.run(
            ["g++", "-std=c++20", "-I", str(ROOT / "headless"), str(source), "-o", str(binary)],
            check=True,
        )
        subprocess.run([str(binary)], check=True)
    print("UsableName: BOM and variation selectors alone are blank PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
