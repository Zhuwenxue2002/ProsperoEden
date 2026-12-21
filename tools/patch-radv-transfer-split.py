#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""RADV on the PS5 may also split a long command stream before a transfer or a barrier.

One AGC submission carries at most about a million words, and each starts from reset GPU state,
so a stream is split only where its state can be re-emitted: radv_split_cmd_stream_if_due, which
RADV called before draws and dispatches only. A game that loads a new area records long runs of
buffer uploads, copies and barriers with hardly a draw between them; such a run grew past one
submission with nowhere to split it, and the winsys gave up ("a submission holds more words
between two splits than one AGC submission can", then VK_ERROR_DEVICE_LOST). The same check now
runs where a transfer command or a barrier starts, under the same conditions as before a draw.
Applied to the driver checkout after patch-radv-disk-cache.py; running it again changes nothing.
"""
from radv_patches import invalidate_build, patch_source
from vulkan_port import replace_exact

src = patch_source(__file__)
vulkan = src / 'src/amd/vulkan'
prototype = 'void radv_split_cmd_stream_if_due(struct radv_cmd_buffer *cmd_buffer);\n'
call = '   radv_split_cmd_stream_if_due(cmd_buffer); /* ProsperoEden: tools/patch-radv-transfer-split.py */\n'


def patch(path, edits):
    text = path.read_text()
    new = text
    for old, replacement, marker in edits:
        if marker in new:
            continue  # already patched
        new = replace_exact(new, old, replacement, f'{path.name}: pinned code changed')
    if new == text:
        return False
    path.write_text(new)
    return True


def entry(signature):
    head = signature + '{\n   VK_FROM_HANDLE(radv_cmd_buffer, cmd_buffer, commandBuffer);\n'
    return (head, head + call, head + call)


# The check, callable from the transfer commands (it was static to radv_cmd_buffer.c).
changed = patch(vulkan / 'radv_cmd_buffer.c', [
    ('static void\nradv_split_cmd_stream_if_due(struct radv_cmd_buffer *cmd_buffer)\n',
     prototype + '\nvoid\nradv_split_cmd_stream_if_due(struct radv_cmd_buffer *cmd_buffer)\n',
     '\nvoid\nradv_split_cmd_stream_if_due('),
    entry('radv_CmdPipelineBarrier2(VkCommandBuffer commandBuffer, const VkDependencyInfo *pDependencyInfo)\n'),
])


includes = '#include "radv_meta.h"\n'
changed |= patch(vulkan / 'meta/radv_meta_buffer.c', [
    (includes, includes + prototype, includes + prototype),
    entry('radv_CmdFillBuffer(VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset, VkDeviceSize fillSize,\n'
          '                   uint32_t data)\n'),
    entry('radv_CmdCopyBuffer2(VkCommandBuffer commandBuffer, const VkCopyBufferInfo2 *pCopyBufferInfo)\n'),
    entry('radv_CmdUpdateBuffer(VkCommandBuffer commandBuffer, VkBuffer dstBuffer, VkDeviceSize dstOffset, VkDeviceSize dataSize,\n'
          '                     const void *pData)\n'),
])
changed |= patch(vulkan / 'meta/radv_meta_copy.c', [
    (includes, includes + prototype, includes + prototype),
    entry('radv_CmdCopyBufferToImage2(VkCommandBuffer commandBuffer, const VkCopyBufferToImageInfo2 *pCopyBufferToImageInfo)\n'),
    entry('radv_CmdCopyImageToBuffer2(VkCommandBuffer commandBuffer, const VkCopyImageToBufferInfo2 *pCopyImageToBufferInfo)\n'),
    entry('radv_CmdCopyImage2(VkCommandBuffer commandBuffer, const VkCopyImageInfo2 *pCopyImageInfo)\n'),
])

if changed:
    invalidate_build()
print(f'RADV transfer split: changed={changed}')
