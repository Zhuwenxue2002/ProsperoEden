#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the active Ninja objects agree on sparse storage and multiplayer declarations."""
from pathlib import Path
import subprocess
import sys


# The sparse vector's inline memory operations and the multiplayer class layouts
# must be identical across all their consumers.
MODULES = {
    'common/memory/sparse_large_vector.ixx': 'headless/modules',
    'network/packet.ixx': 'headless/multiplayer',
    'network/room_member.ixx': 'headless/multiplayer',
}
SOCKET_HEADERS = (
    'core/internal_network/sockets.h',
    'core/internal_network/socket_proxy.h',
    'core/hle/service/sockets/bsd.h',
)


def ninja(build, *args):
    return subprocess.check_output(['ninja', '-C', build, '-t', *args], text=True).splitlines()


def module_built(build, active, source):
    # An importer may record only the compiled module (.pcm). In that case use
    # the source edge of a built object in this graph, ignoring stale files.
    suffix = '/' + Path(source).name + '.o'
    for target in active:
        if target.endswith(suffix) and (build / target).is_file():
            for line in ninja(build, 'query', target):
                if ('/' + line.strip()).endswith('/' + source):
                    return True
    return False


def check(build):
    active = {line.split(': ', 1)[0] for line in ninja(build, 'targets', 'all')}
    expected = {**MODULES, **dict.fromkeys(SOCKET_HEADERS, 'headless/multiplayer/socket-headers')}
    seen = dict.fromkeys(expected, 0)
    wrong = []
    target = None
    for line in ninja(build, 'deps'):
        if line and not line.startswith(' '):
            target = line.split(': ', 1)[0]
            continue
        if target not in active or not line:
            continue
        path = '/' + line.strip().replace('\\', '/').lstrip('/')
        if path.endswith('/common/sparse_large_vector.h'):
            wrong.append(f'{target}: {path} (obsolete header)')
        for header, prefix in expected.items():
            if path.endswith('/' + header):
                if path.endswith(f'/{prefix}/{header}'):
                    seen[header] += 1
                else:
                    wrong.append(f'{target}: {path} (expected {prefix}/{header})')
                break

    missing = []
    for header, count in seen.items():
        if count:
            continue
        if header in MODULES and module_built(build, active, f'{MODULES[header]}/{header}'):
            continue
        missing.append(header)
    if wrong or missing:
        print('\n'.join(wrong[:20]), file=sys.stderr)
        sys.exit(f'Derived headers: {len(wrong)} unexpected dependencies, missing {missing}')
    print('Sparse storage and multiplayer declarations: all active dependencies use derived files PASS')


if __name__ == '__main__':
    check(Path(sys.argv[1]))
