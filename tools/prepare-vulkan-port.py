"""Adapt the pinned Eden Vulkan platform boundary and required renderer fixes."""

import sys
from pathlib import Path

from vulkan_port import Port, cache, device, pipelines, presentation, rasterizer, scheduling


def prepare(port: Port):
    port.adapt('src/common/frontend/emu_window.ixx', 'modules/common/frontend/emu_window.ixx',
               [('    Xcb,', '    Xcb,\n    PS5,')])
    rasterizer.commands(port)
    rasterizer.query_cache(port)
    presentation.swapchain(port)
    presentation.present_manager(port)
    device.features(port)
    scheduling.gpu_timing(port)
    pipelines.descriptors(port)
    presentation.renderer(port)
    presentation.hud_shaders(port)
    device.allocator(port)
    device.platform(port)
    cache.textures(port)
    cache.buffers(port)
    pipelines.configure(port)
    pipelines.shader_cache(port)
    # Instrument the swapchain after adapting its acquisition and presentation errors.
    scheduling.wait_sites(port)
    presentation.frame_generation(port)
    scheduling.dispatch(port)


if __name__ == '__main__':
    source, output = map(Path, sys.argv[1:])
    prepare(Port(source, output))
