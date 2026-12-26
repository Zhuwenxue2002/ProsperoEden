#!/usr/bin/env python3
"""RADV's geometry-shader-as-compute passes: no null pointer for a dropped draw.

The pinned driver initializes the fallback pointers. Keep the PS5 setup guard
for a dropped draw without reserving another upload block.
"""
from radv_patches import invalidate_build, patch_source
from vulkan_port import replace_exact

src = patch_source(__file__)
vulkan = src / 'src/amd/vulkan'
# Check upstream's protection before relying on it for the first dispatch.
fallback = '''   vp->output_buffer = sink;
   vp->index_buffer = sink;
   gp->count_buffer = sink;
   gp->output_index_buffer = sink;'''
if (vulkan / 'radv_cmd_buffer.c').read_text().count(fallback) != 1:
    raise RuntimeError('Review RADV GS fallback pointers before updating Mesa')

cl = vulkan / 'cl/radv_gs_compute.cl'
text = cl.read_text()
anchor = '''   if (!ok) {
      vertex_count = 0;
      instance_count = 0;
'''
sink = '''      /* ProsperoEden: nothing must read through a null pointer when the draw is dropped. */
      vp->output_buffer = (uintptr_t)block->ro_sink;
      p->count_buffer = (global uint *)block->ro_sink;
      p->output_index_buffer = (global uint *)block->ro_sink;
'''
if sink not in text:
    cl.write_text(replace_exact(text, anchor, anchor + sink, 'radv_gs_compute_setup changed'))
    invalidate_build(src.parents[1] / 'native/radv-release')
print('RADV geometry-shader compute: dropped draws use the sinks')
