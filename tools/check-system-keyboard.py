#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise keyboard callbacks and native parameters without opening a dialog."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="eden-keyboard-") as directory:
    # Keep Eden's callback and parameter declarations. The fixture supplies
    # only the service types and base applet normally provided by its modules.
    cache = Path((root / ".local/headless-cache").read_text().strip())
    header = Path("core/frontend/applets/software_keyboard.h")
    interface = (cache / "source/src" / header).read_text()
    shim = Path(directory) / header
    shim.parent.mkdir(parents=True)
    shim.write_text("\n".join(line for line in interface.splitlines()
                              if not line.startswith(('#include "core/', 'import common.'))) + "\n")
    executable = Path(directory) / "keyboard-check"
    subprocess.run(["c++", "-std=c++20", "-pthread", "-Wall", "-Wextra", "-Werror",
                    "-I", directory, "-I", str(root / "headless"),
                    str(root / "headless/system_keyboard_check.cpp"),
                    str(root / "tools/ci/check-keyboard-applet.cpp"), "-o", str(executable)],
                   check=True)
    subprocess.run([str(executable)], check=True, timeout=10)
print("Native keyboard: parameters, cancellation, inline reopen and UTF-16 fallback PASS")
