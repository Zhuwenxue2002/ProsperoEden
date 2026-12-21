#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Every compiled file must have seen the derived common/sparse_large_vector module.

The interface's inline functions decide how Eden's large tables take their memory. The port
replaces it for all targets by its file set (headless/cmake/common.cmake). A source file that still
saw the original would announce a table's first write with mprotect while the others give the
slot memory of its own: this reads the build's dependency records and fails when any object
depends on the original interface.

  check-sparse-header.py <build folder>
"""
import pathlib
import subprocess
import sys

build = pathlib.Path(sys.argv[1])
deps = subprocess.run(['ninja', '-C', str(build), '-t', 'deps'], capture_output=True, text=True, check=True).stdout
original, derived, target = [], 0, None
for line in deps.splitlines():
    if line and not line.startswith(' '):
        target = line.split(':', 1)[0]
        continue
    path = line.strip().replace('\\', '/')
    if not (path.endswith('common/sparse_large_vector.h')
            or path.endswith('common/memory/sparse_large_vector.ixx')):
        continue
    if '/headless/sparse/' in path or '/headless/modules/common/memory/' in path:
        derived += 1
    else:
        original.append(f'{target}: {path}')
if original:
    for line in original[:20]:
        print('  saw the original header:', line)
    sys.exit(f'sparse header check failed: {len(original)} objects saw the original, {derived} the derived one')
if derived == 0:
    # CXX modules: importers depend on the compiled module interface (.pcm), not the .ixx
    # source text, so no dependency line names it. The derived interface is built as
    # .../headless/modules/common/memory/sparse_large_vector.ixx.o; require that object.
    objects = list(build.glob('**/sparse_large_vector.ixx.o'))
    if not objects:
        sys.exit('sparse header check failed: derived sparse_large_vector.ixx was not built')
    print(f'Sparse table header: derived module {objects[0]} built, none saw the original PASS')
else:
    print(f'Sparse table header: {derived} objects compiled with the derived header, none with the original PASS')
