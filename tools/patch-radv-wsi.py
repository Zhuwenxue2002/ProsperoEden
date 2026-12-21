#!/usr/bin/env python3
"""Apply the pinned Eden display-lifetime adaptation to the Mesa build export."""
import hashlib

from radv_patches import MESA, TOOLS, WSI, invalidate_build, patch_source
from vulkan_port import replace_once

src = patch_source(__file__)
target = src / WSI
text = (MESA / WSI).read_text()

text = replace_once(text, [
    ('   bool opened;\n', '   unsigned owners;\n   bool closing, stop;\n   bool opened;\n'),
    # A set of framebuffers per output size: each remembers the memory to give back.
    ('      uint8_t *buffers;\n   } sets[VIDEOOUT_SIZES];',
     '      uint8_t *buffers;\n      int64_t physical;\n      size_t bytes;\n   } sets[VIDEOOUT_SIZES];'),
    ('static int\nsceVideoOutSetFlipRate', 'static int\nsceVideoOutClose(int32_t handle)\n{\n   return 0;\n}\n\nstatic int\nsceVideoOutSetFlipRate'),
    ('   uint8_t *buffers = NULL;\n#if defined(__PROSPERO__)\n   int64_t physical = -1;',
     '   uint8_t *buffers = NULL;\n   int64_t physical = -1;\n#if defined(__PROSPERO__)'),
    ('   out->sets[index] = (struct wsi_videoout_set){.size = size, .buffers = buffers};',
     '   out->sets[index] = (struct wsi_videoout_set){.size = size, .buffers = buffers, .physical = physical,\n'
     '                                                .bytes = bytes};'),
    ('      while (out->queue_count == 0)\n         cnd_wait(&out->changed, &out->lock);',
     '      while (out->queue_count == 0 && !out->stop)\n         cnd_wait(&out->changed, &out->lock);\n      if (out->queue_count == 0 && out->stop) {\n         mtx_unlock(&out->lock);\n         return 0;\n      }'),
    ('VkResult\nwsi_display_init_wsi',
     (TOOLS / 'radv-videoout-lifecycle.inc').read_text()+'\nVkResult\nwsi_display_init_wsi'),
], 'Pinned WSI anchor changed')
# 120 Hz: the app asks for it per game session (headless/display_refresh.h). The pinned source
# decides from the package's param.json, which the app cannot read once it has left the sandbox,
# and for the whole run; the package declares the capability (tools/package-headless-native.sh).
declares = 'videoout_title_declares_high_frame_rate(void)\n{\n'
if text.count(declares) != 1:
    raise RuntimeError('Pinned WSI anchor changed: the 120 Hz declaration')
body_start = text.index(declares) + len(declares)
body_end = text.index('\n}\n', body_start)
if 'param.json' not in text[body_start:body_end]:
    raise RuntimeError('Pinned WSI anchor changed: the 120 Hz declaration reads param.json')
text = (text[:body_start] + '   const char *const asked = getenv("EDEN_VIDEOOUT_120HZ");\n'
        '   return asked != NULL && asked[0] == \'1\';' + text[body_end:])
# The pinned source takes the 120 Hz output back unless a vblank then comes about every 8.3 ms.
# On a display with a variable refresh rate that is wrong: before the first frame is shown it
# idles at the bottom of its range (a vblank every 20.87 ms, 48 Hz, in two reports), the output
# went back to 59.94 Hz, and a game could not have 120 Hz at all. Only a display that stayed at
# 59.94 Hz (a vblank about every 16.7 ms) gives the mode back.
text = replace_once(text, [
    ('         if (period == 0 || period > VIDEOOUT_HIGH_REFRESH_LIMIT_NS) {',
     '         if (period == 0 || (period > UINT64_C(15000000) && period < UINT64_C(18500000))) {'),
    # Say so when the display follows, as the pinned source does when it does not.
    ('''                       (double)period / 1e6);
         }
      } else if (supported > 0) {''', '''                       (double)period / 1e6);
         } else {
            fprintf(stderr, "wsi/videoout: 119.88 Hz output, a vblank every %.3f ms\\n",
                    (double)period / 1e6);
         }
      } else if (supported > 0) {'''),
    ('   wsi->base.get_support =', '   videoout_ref();\n\n   wsi->base.get_support ='),
    ('   if (wsi)\n      vk_free(alloc, wsi);',
     '   if (wsi) {\n      videoout_unref();\n      vk_free(alloc, wsi);\n      wsi_device->wsi[VK_ICD_WSI_PLATFORM_DISPLAY] = NULL;\n   }'),
], 'Pinned WSI anchor changed')
changed = not target.exists() or target.read_text() != text
if changed:
    target.write_text(text)
    invalidate_build()
print(f'RADV WSI adaptation changed={changed} sha256={hashlib.sha256(text.encode()).hexdigest()}')

# Preserve the reason behind RADV's successful-but-empty device enumeration.
# These startup-only diagnostics avoid repeated full game runs for each stage.
for relative, replacements in {
    # Restore the pinned upload path: explicit CPU flush did not affect HUD corruption.
    'src/amd/vulkan/radv_cmd_buffer.c': [],
    # The winsys writes a line of submission statistics every ten seconds, on the thread that
    # submits and with the submit lock held. On the console the submission that writes it takes
    # about 85 ms where the others take a quarter of a millisecond: one frame of 115 ms every
    # ten seconds, in every game. The line is written when RADV_PS5_SUBMIT_STATS is set.
    'src/amd/vulkan/winsys/ps5/radv_ps5_cs.c': [
        ('   if (now - radv_ps5_submit_window.window_start < 10ull * 1000 * 1000 * 1000)\n      return;\n',
         '   static int statistics = -1;\n   if (statistics < 0)\n      statistics = getenv("RADV_PS5_SUBMIT_STATS") != NULL;\n'
         '   if (!statistics || now - radv_ps5_submit_window.window_start < 10ull * 1000 * 1000 * 1000)\n      return;\n'),
    ],
    'src/amd/vulkan/radv_physical_device.c': [
        ('   if (result == VK_ERROR_INCOMPATIBLE_DRIVER || result == VK_ERROR_INITIALIZATION_FAILED)\n      return VK_SUCCESS;',
         '   if (result != VK_SUCCESS) fprintf(stderr, "radv/ps5: physical device creation result=%d\\n", result);\n   if (result == VK_ERROR_INCOMPATIBLE_DRIVER || result == VK_ERROR_INITIALIZATION_FAILED)\n      return VK_SUCCESS;'),
        ('   if (!pdev->addrlib) {', '   if (!pdev->addrlib) {\n      fprintf(stderr, "radv/ps5: addrlib creation failed\\n");'),
    ],
    'src/amd/vulkan/winsys/ps5/radv_ps5_winsys.c': [
        ('   if (!radv_ps5_platform_init())\n      return;', '   if (!radv_ps5_platform_init()) {\n      fprintf(stderr, "radv/ps5: queue platform initialization failed\\n");\n      return;\n   }'),
        ('   if (!radv_ps5_memory_alloc(RADV_PS5_RING_BYTES, RADV_PS5_LARGE_BYTES, true, &queue->ring))\n      return;', '   if (!radv_ps5_memory_alloc(RADV_PS5_RING_BYTES, RADV_PS5_LARGE_BYTES, true, &queue->ring)) {\n      fprintf(stderr, "radv/ps5: queue ring allocation failed\\n");\n      return;\n   }'),
        ('      radv_ps5_memory_free(&queue->ring);', '      fprintf(stderr, "radv/ps5: queue marker allocation failed\\n");\n      radv_ps5_memory_free(&queue->ring);'),
    ],
    'src/amd/vulkan/winsys/ps5/radv_ps5_platform.c': [
        ('''bool
radv_ps5_memory_grant_gpu(void *address, uint64_t bytes)
{
   /* A title's anonymous memory takes GPU access this way, and a shader then
    * writes it through the CPU's address (HARDWARE_FINDINGS.md, 2026-09-27). */
   return sceKernelMprotect(address, bytes,
                            PS5_KERNEL_PROT_CPU_READ | PS5_KERNEL_PROT_CPU_WRITE | PS5_KERNEL_PROT_GPU_READ |
                               PS5_KERNEL_PROT_GPU_WRITE) == 0;
}''', (TOOLS / 'radv-host-memory.inc').read_text().strip()),
        ('   if (!placed) {', '   if (!placed) {\n      fprintf(stderr, "radv/ps5: mapping rejected result=%d address=%p bytes=%llu window32=%d\\n", result, address, (unsigned long long)bytes, window32);'),
    ],
}.items():
    original = MESA / relative
    destination = src / relative
    adapted = replace_once(original.read_text(), replacements, f'Pinned initialization anchor changed: {relative}')
    if destination.read_text() != adapted:
        destination.write_text(adapted)
        invalidate_build()
    print(f'RADV initialization diagnostic {relative} sha256={hashlib.sha256(adapted.encode()).hexdigest()}')
