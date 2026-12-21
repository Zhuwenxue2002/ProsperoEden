# SPDX-License-Identifier: GPL-3.0-or-later
"""Write PS5 variants of pinned Eden sources, leaving upstream files untouched."""

from dataclasses import dataclass
from pathlib import Path


def replace_exact(text, old, new, context, expected=1):
    found = text.count(old)
    if found != expected:
        raise RuntimeError(f"{context}: expected {expected} matches, found {found} for {old[:80]!r}")
    return text.replace(old, new)


def replace_once(text, replacements, context):
    """Apply anchors in order. Later anchors can depend on earlier replacements."""
    for old, new in replacements:
        text = replace_exact(text, old, new, context)
    return text


@dataclass(frozen=True)
class Port:
    source: Path
    output: Path
    headless = Path(__file__).resolve().parents[2] / 'headless'

    def write(self, destination, text):
        path = self.output / destination
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists() or path.read_text() != text:
            path.write_text(text)

    def adapt(self, relative, destination, replacements):
        text = (self.source / relative).read_text()
        self.write(destination, replace_once(text, replacements, f"Pinned Vulkan anchor changed: {relative}"))
