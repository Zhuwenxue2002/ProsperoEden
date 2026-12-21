#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""RADV's shader cache on disk stays on whichever user the app runs as.

Mesa turns its disk cache off when the effective user or group differs from the real one: on a
desktop that is a setuid program, which must not write a cache the real user owns. On the
console it is what an elevated app looks like when a jailbreak changes only some of its ids, and
there the cache is the app's own folder (MESA_SHADER_CACHE_DIR, headless/main.cpp). Without the
cache every pipeline a game has is compiled again at every start, which for a game with many
shaders is minutes of loading each time. Applied to the driver checkout after
patch-radv-gs-compute.py; running it again changes nothing.
"""
from radv_patches import invalidate_build, patch_source
from vulkan_port import replace_exact

src = patch_source(__file__)

os_file = src / 'src/util/disk_cache_os.c'
text = os_file.read_text()
check = '''   /* If running as a users other than the real user disable cache */
   if (!__normal_user())
      return false;
'''
kept = '''   /* ProsperoEden: the console app's ids may differ after elevation; its cache folder is its
    * own, so the cache stays on (tools/patch-radv-disk-cache.py). */
'''
# Checked by its code: a tree already patched has no user check left in disk_cache_enabled().
if kept not in text:
    os_file.write_text(replace_exact(text, check, kept, 'disk_cache_enabled changed'))
    invalidate_build()
enabled = os_file.read_text().split('disk_cache_enabled()', 1)[1].split('\n}\n', 1)[0]
if '__normal_user' in enabled:
    raise RuntimeError('disk_cache_enabled still checks the user')
print('RADV disk cache: on for an elevated app')
