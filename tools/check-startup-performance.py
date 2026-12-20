#!/usr/bin/env python3
"""Startup performance source checks (host compile retired with the common module).

After upstream turned performance.h into a module interface (`import common;`), the old
standalone host compile of performance.cpp can no longer run: it needs the built common
module. These source assertions stay: the generated thread hook, the start sequence, and the
dev-profile-only sampling.
"""
import os
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
assert not re.search(r'\b(?:__syscall|syscall)\s*\(', (root / 'headless/performance.cpp').read_text()), 'Native titles reject direct syscalls; use imported APIs'
cache = Path((root / '.local/headless-cache').read_text().strip())
source = cache / 'source/src'
original = (source / 'common/thread/thread.cpp').read_text()
derived = (cache / 'native-local/headless/thread.cpp').read_text()
# The include after the module; declaration names the port folder as the build was configured
# (a symlinked checkout differs).
include = next(line for line in derived.splitlines() if line.startswith('#include "') and 'performance.h' in line)
assert Path(include[10:-1]).resolve() == root / 'headless/performance.h', include
assert derived == original.replace(
    'void SetCurrentThreadName(const char* name) {',
    'void SetCurrentThreadName(const char* name) {\n    ::Eden::Performance::RegisterWorker(name);').replace(
    'module;\n', 'module;\n' + include + '\n', 1)
main = (root / 'headless/main.cpp').read_text()
assert main.index('Performance::PlatformChecks()') < main.index('Common::Log::Initialize()')
# Periodic sampling is allowed only in the explicit development profile branch.
wait = main.split('void WaitForGame(', 1)[1].split('bool WaitForExit(', 1)[0]
development_wait = wait.split('#ifdef EDEN_DEV_PROFILE', 1)[1].split('#elif defined(EDEN_DEV_ROM_ID)', 1)[0]
assert main.count('Performance::Snapshot()') == development_wait.count('Performance::Snapshot()') == 1
assert 'completion->wake.wait(lock,' in main
assert 'completion->wake.wait(lock, completed);' in main
assert 'completion->return_to_menu' in main
print('Startup performance source checks PASS')
