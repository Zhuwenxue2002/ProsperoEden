# SPDX-License-Identifier: GPL-3.0-or-later
"""Apply RADV edits in order and track the inputs of the built driver."""
import hashlib
from pathlib import Path
import subprocess
import sys

TOOLS = Path(__file__).resolve().parent
MESA = TOOLS.parents[1] / 'mihawk-mesa-review'
DEPS = TOOLS.parents[1] / 'mihawk-vulkan-review/.deps'
SOURCE = DEPS / 'work/radv-src'
RELEASE = DEPS / 'native/radv-release'
WSI = Path('src/vulkan/wsi/wsi_common_videoout.c')

# WSI restores several files from Mesa, including radv_cmd_buffer.c. The GS and
# transfer edits must run afterwards, in the same tree.
PATCHES = (
    ('patch-radv-wsi.py', 'EDEN_WSI_SHA256'),
    ('patch-radv-gs-compute.py', 'EDEN_GS_SHA256'),
    ('patch-radv-disk-cache.py', 'EDEN_DISK_CACHE_SHA256'),
    ('patch-radv-transfer-split.py', 'EDEN_TRANSFER_SPLIT_SHA256'),
)


def fingerprint(script):
    inputs = [script, Path(__file__), TOOLS / 'vulkan_port/__init__.py']
    if script.name == 'patch-radv-wsi.py':
        inputs.extend([MESA / WSI, *sorted(TOOLS.glob('radv-*.inc'))])
    digest = hashlib.sha256()
    for path in inputs:
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return digest.hexdigest()


def matches(stamp, digest):
    return stamp.is_file() and stamp.read_text().split()[:1] == [digest]


def patch_source(script):
    """Keep each patch usable on its own, including --digest and --check FILE."""
    if sys.argv[1:2] == ['--digest']:
        print(fingerprint(Path(script)))
        raise SystemExit(0)
    if sys.argv[1:2] == ['--check']:
        raise SystemExit(0 if matches(Path(sys.argv[2]), fingerprint(Path(script))) else 1)
    return Path(sys.argv[1]) if len(sys.argv) > 1 else SOURCE


def invalidate_build(release=RELEASE):
    # Upstream skips a build while the receipt names the pinned revision.
    # Set only that receipt aside so Ninja can reuse unchanged objects.
    provenance = release / 'PROVENANCE.txt'
    if provenance.exists():
        provenance.replace(provenance.with_suffix('.base.txt'))


if __name__ == '__main__':
    if len(sys.argv) != 2 or sys.argv[1] not in ('apply', 'record', 'check'):
        raise SystemExit('usage: radv_patches.py apply|record|check')
    for name, stamp in PATCHES:
        script = TOOLS / name
        if sys.argv[1] == 'apply':
            subprocess.run([sys.executable, '-B', script], check=True)
        elif sys.argv[1] == 'record':
            (RELEASE / stamp).write_text(fingerprint(script) + '\n')
        elif not matches(RELEASE / stamp, fingerprint(script)):
            print(f'RADV: missing or stale {stamp} for {name}', file=sys.stderr)
            raise SystemExit(1)
