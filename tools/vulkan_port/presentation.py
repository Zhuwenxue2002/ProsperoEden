# SPDX-License-Identifier: GPL-3.0-or-later
"""Presentation, HUD composition, and frame generation."""

import struct
import subprocess

from . import Port


def swapchain(port: Port):
    port.adapt('src/video_core/renderer_vulkan/vk_swapchain.cpp', 'vulkan_swapchain.cpp', [
        # An acquisition error has no usable image index. Forward it to the existing
        # renderer recovery path instead of indexing or presenting an invalid image.
        ('LOG_ERROR(Render_Vulkan, "vkAcquireNextImageKHR returned {}", string_VkResult(result));',
         'LOG_ERROR(Render_Vulkan, "vkAcquireNextImageKHR returned {}", string_VkResult(result));\n        vk::Check(result);'),
        ('LOG_CRITICAL(Render_Vulkan, "Failed to present with error {}", string_VkResult(result));',
         'LOG_CRITICAL(Render_Vulkan, "Failed to present with error {}", string_VkResult(result));\n        vk::Check(result);'),
    ])


def present_manager(port: Port):
    # Keep the overlay in the existing display composition pass (also used for
    # frontend screenshots), excluding guest applet captures. Cache its pipeline.
    # Preserve upstream ABI, including consumers whose quoted includes resolve to
    # the original header. Display/capture purpose belongs to the draw call.
    port.adapt('src/video_core/present.h', 'include/video_core/present.h', [])
    port.adapt('src/video_core/renderer_vulkan/vk_present_manager.h',
          'include/video_core/renderer_vulkan/vk_present_manager.h', [
        ('#include <mutex>', '#include <mutex>\n#include <exception>'),
        ('    std::jthread present_thread;',
         '    std::exception_ptr present_failure;\n    std::jthread present_thread;'),
    ])
    port.adapt('src/video_core/renderer_vulkan/vk_present_manager.cpp', 'vulkan_present_manager.cpp', [
        ('#include "video_core/renderer_vulkan/vk_present_manager.h"',
         '#include "video_core/renderer_vulkan/vk_present_manager.h"\n#include "gpu_failure.h"\n#include "performance.h"'),
        # GetRenderFrame runs on the GPU thread: time its free-frame and
        # present-completion waits (FIFO back-pressure on the producer).
        ('    // Wait for free presentation frames\n    std::unique_lock lock{free_mutex};',
         '    // Wait for free presentation frames\n    ::Eden::Performance::Timer present_wait_timer(::Eden::Performance::gpu_present_wait, 0, true);\n    std::unique_lock lock{free_mutex};'),
        ('PresentThread(token);', '''try {
            PresentThread(token);
        } catch (...) {
            const auto error = std::current_exception();
            {
                std::scoped_lock lock{queue_mutex, free_mutex};
                present_failure = error;
                present_queue.clear();
            }
            free_cv.notify_all();
            frame_cv.notify_all();
            Eden::RecordGpuFailure(error);
        }'''),
        ('free_cv.wait(lock, [this] { return !free_queue.empty(); });',
         '''free_cv.wait(lock, [this] { return present_failure || !free_queue.empty(); });
    if (present_failure) std::rethrow_exception(present_failure);'''),
        ('            present_queue.push_back(frame);',
         '            if (present_failure) return;\n            present_queue.push_back(frame);'),
        ('frame_cv.wait(queue_lock, [this] { return present_queue.empty(); });',
         'frame_cv.wait(queue_lock, [this] { return present_failure || present_queue.empty(); });'),
    ])


def renderer(port: Port):
    port.adapt('src/video_core/renderer_vulkan/vk_blit_screen.h',
          'include/video_core/renderer_vulkan/vk_blit_screen.h', [
        ('VkFormat current_swapchain_view_format);',
         'VkFormat current_swapchain_view_format, bool draw_hud = false);'),
    ])
    port.adapt('src/video_core/renderer_vulkan/renderer_vulkan.h',
          'include/video_core/renderer_vulkan/renderer_vulkan.h', [
        ('    void Composite(', '    void PresentLoading();\n    void Composite('),
        ('#ifdef HAS_LSFG\n#include "video_core/renderer_vulkan/present/frame_gen.h"\n#endif',
         '#ifdef HAS_LSFG\n#include "video_core/renderer_vulkan/present/frame_gen.h"\n#endif\n'
         '#ifdef HAS_MIHAWKGEN\n#include "mihawkgen.h"\n#include "mihawkgen_bridge.h"\n#endif'),
        ('#ifdef HAS_LSFG\n    FrameGen frame_gen;\n#endif',
         '#ifdef HAS_LSFG\n    FrameGen frame_gen;\n#endif\n'
         '''#ifdef HAS_MIHAWKGEN
    vk::Image mihawk_history;
    vk::ImageView mihawk_history_view;
    Eden::MihawkGen mihawkgen_;
    VkExtent2D mihawk_extent{};
    VkFormat mihawk_format{VK_FORMAT_UNDEFINED};
    bool mihawk_warm{};
#endif'''),
    ])
    port.adapt('src/video_core/renderer_vulkan/renderer_vulkan.cpp', 'vulkan_renderer.cpp', [
        ('#include "video_core/renderer_vulkan/renderer_vulkan.h"',
         '#include "video_core/renderer_vulkan/renderer_vulkan.h"\n#include "display_refresh.h"\n'
         '#include "diagnostics.h"\n#include "hud.h"'),
        # The overlay's resolution piece (hud.h): the guest's own picture, taken as it is handed to the
        # display. The OpenGL renderer does not say, so the piece stays off there (vulkan_loading.inc
        # does the same for the loading screen).
        ('void RendererVulkan::Composite(std::span<const Tegra::FramebufferConfig> framebuffers) {',
         'void RendererVulkan::Composite(std::span<const Tegra::FramebufferConfig> framebuffers) {\n'
         + (port.headless / 'vulkan_guest_resolution.inc').read_text()),
        # Fixed presenters queue callbacks that retain the renderer. Finish
        # submitting them before the device wait and member destruction.
        ('RendererVulkan::~RendererVulkan() {', """RendererVulkan::~RendererVulkan() {
#ifdef HAS_MIHAWKGEN
    if (mihawk_format != VK_FORMAT_UNDEFINED) {
        scheduler.WaitWorker();
        present_manager.WaitPresent();
    }
#endif"""),
        # The HUD counted the guest rate only: OnFrameDisplayed() runs once per Composite(), while the
        # frames frame generation adds are presented through PresentManager::Present() (hud.h). Count
        # every frame handed to the present manager.
        ('        present_manager.Present(generated);\n    }',
         '        present_manager.Present(generated);\n'
         '        Eden::CountPresentedFrame();\n'
         '    }'),
        # A frame the display has no refresh for is not presented: a game patched for more frames
        # than the output shows keeps its pace instead of waiting for a refresh per frame
        # (headless/display_refresh.h). The frame still ends as any other.
        ('    RenderScreenshot(framebuffers);\n    Frame* frame = present_manager.GetRenderFrame();',
         '    RenderScreenshot(framebuffers);\n'
         '    if (::Eden::Display::SkipFrame()) {\n'
         '        gpu.RendererFrameEndNotify();\n'
         '        rasterizer.TickFrame();\n'
         '        return;\n'
         '    }\n'
         '    Frame* frame = present_manager.GetRenderFrame();'),
        ('    Report();', '    PresentLoading();\n    Report();'),
        ('swapchain.GetImageViewFormat());', 'swapchain.GetImageViewFormat(), true);'),
        ('layout, 1, format);', 'layout, 1, format, true);'),
        ('void RendererVulkan::Report() const {',
         (port.headless / 'vulkan_loading.inc').read_text() + '\nvoid RendererVulkan::Report() const {'),
        # Present() only records the hand-off into a fresh chunk. Dispatch it now so
        # the present thread gets this frame immediately instead of after the
        # producer's next 8-draw dispatch (upstream does this only with LSFG).
        ('    present_manager.Present(frame);\n#ifdef HAS_LSFG\n    scheduler.DispatchWork();\n#endif',
         '    present_manager.Present(frame);\n    Eden::CountPresentedFrame();\n'
         '    scheduler.DispatchWork();'),
        # FrameGen::Process creates the shader modules before checking the
        # setting. Enter it only for sessions that actually requested Eden LSFG.
        ('#ifdef HAS_LSFG\n    void(frame_gen.WantedGenerations',
         '#ifdef HAS_LSFG\n'
         '#ifdef HAS_MIHAWKGEN\n'
         '    const bool use_eden_lsfg = Eden::MihawkGenBridge::route.load() == Eden::MihawkGenBridge::Route::EdenLsfg;\n'
         '#else\n'
         '    const bool use_eden_lsfg = Settings::values.frame_gen.GetValue();\n'
         '#endif\n'
         '    if (use_eden_lsfg) {\n'
         '    void(frame_gen.WantedGenerations'),
        ('        Eden::CountPresentedFrame();\n    }\n#endif',
         '        Eden::CountPresentedFrame();\n    }\n    } // LSFG gate\n#endif\n'
         + (port.headless / 'vulkan_mihawkgen.inc').read_text()),
        ('} // namespace Vulkan', '''} // namespace Vulkan
namespace Eden {
void PresentVulkanLoading(VideoCore::RendererBase& renderer) {
    static_cast<Vulkan::RendererVulkan&>(renderer).PresentLoading();
}
}'''),
    ])
    port.adapt('src/video_core/renderer_vulkan/present/window_adapt_pass.h',
          'include/video_core/renderer_vulkan/present/window_adapt_pass.h', [
        # The overlay and the loading screen are drawn in this pass when it is given the allocator
        # their picture's memory comes from (vulkan_hud_prepare.inc).
        ('class RasterizerVulkan;\n\nclass WindowAdaptPass final {',
         'class RasterizerVulkan;\nclass MemoryAllocator;\n\nclass WindowAdaptPass final {'),
        ('const Layout::FramebufferLayout& layout, Frame* dst, bool overlay_panels = false);',
         'const Layout::FramebufferLayout& layout, Frame* dst, bool overlay_panels = false, MemoryAllocator* hud_memory = nullptr);'),
        ('    vk::Pipeline coverage_pipeline;',
         '    vk::Pipeline coverage_pipeline;\n    vk::PipelineLayout hud_layout;\n    vk::Pipeline hud_pipeline;\n'
         '    vk::Image hud_art;\n    vk::ImageView hud_art_view;\n    vk::Sampler hud_sampler;\n'
         '    vk::DescriptorSetLayout hud_set_layout;\n    vk::DescriptorPool hud_pool;\n'
         '    vk::DescriptorSets hud_sets;'),
    ])
    port.adapt('src/video_core/renderer_vulkan/present/window_adapt_pass.cpp', 'vulkan_window_adapt_pass.cpp', [
        ('import common.frontend;\n',
         'import common.frontend;\n#include "hud.h"\n#include "loading_art.h"\n'
         '#include "vulkan_hud_shaders.h"\n'),
        ('const Layout::FramebufferLayout& layout, Frame* dst,\n                           bool overlay_panels) {',
         'const Layout::FramebufferLayout& layout, Frame* dst,\n                           bool overlay_panels, MemoryAllocator* hud_memory) {'),
        ('    scheduler.Record([=, this](vk::CommandBuffer cmdbuf) {',
         (port.headless / 'vulkan_hud_prepare.inc').read_text() + '\n    scheduler.Record([=](vk::CommandBuffer cmdbuf) {'),
        ('        cmdbuf.EndRenderPass();',
         (port.headless / 'vulkan_hud_draw.inc').read_text() + '\n        cmdbuf.EndRenderPass();'),
    ])
    port.adapt('src/video_core/renderer_vulkan/vk_blit_screen.cpp', 'vulkan_blit_screen.cpp', [
        ('VkFormat current_swapchain_view_format) {',
         'VkFormat current_swapchain_view_format, bool draw_hud) {'),
        ('image_index, layers, framebuffers, layout, frame,\n                       overlay_panels);',
         'image_index, layers, framebuffers, layout, frame,\n                       overlay_panels, draw_hud ? &memory_allocator : nullptr);'),
    ])


def hud_shaders(port: Port):
    compile_shaders(port, [('vulkan_hud.vert', 'EDEN_HUD_VERT'), ('vulkan_hud.frag', 'EDEN_HUD_FRAG')],
                    'vulkan_hud_shaders.h')
    compile_shaders(port, [('lsfg4/check_pair.comp', 'PE_CHECK_PAIR'),
                           ('lsfg4/repeat_real.comp', 'PE_REPEAT_REAL')], 'lsfg4_guard.h')


def compile_shaders(port: Port, sources, header):
    shader_header = '#pragma once\n#include <cstdint>\n'
    for source, name in sources:
        binary = port.output / (source.split('/')[-1] + '.spv')
        subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.0',
                        '-o', str(binary), str(port.headless / source)], check=True)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.0', str(binary)], check=True)
        data = binary.read_bytes()
        words = struct.unpack('<' + 'I' * (len(data) // 4), data)
        shader_header += f'inline constexpr uint32_t {name}_SPV[] = {{\n'
        shader_header += ','.join(hex(word) for word in words) + '\n};\n'
    port.write(header, shader_header)


def frame_generation(port: Port):
    # Reuse Eden's PE reader, keeping its native resource and cache checks for
    # the Eden method. Only the explicit LSFG 4 entry reads DXBC resources.
    port.adapt('src/video_core/frame_gen/lossless_dll.cpp', 'vulkan_lossless_dll.cpp', [
        ('\n                                              ResourceSpans& out_resources) {',
         '\n                                              ResourceSpans& out_resources, bool lsfg4 = false) {'),
        ('if (!HasNativeShaders(out_resources)) {',
         'if (!lsfg4 && !HasNativeShaders(out_resources)) {'),
        ('#include "video_core/frame_gen/lossless_dll.h"',
         '#include "video_core/frame_gen/lossless_dll.h"\n#ifdef HAS_MIHAWKGEN\n#include "lsfg4/resources.h"\n#endif'),
        ('std::vector<u8>& out_image) {', 'std::vector<u8>& out_image, size_t limit = 0) {'),
        ('    out_image.resize(static_cast<size_t>(file.GetSize()));',
         """    const auto bytes = file.GetSize();
    if (limit && bytes > limit) return LosslessStatus::UnreadableFile;
    out_image.resize(static_cast<size_t>(bytes));"""),
        ('LosslessStatus GetInstalledLosslessStatus() {', """#ifdef HAS_MIHAWKGEN
bool ReadLsfg4Resources(const std::filesystem::path& path, Eden::Lsfg4Resources* out) {
    if (out) out->clear();
    std::vector<u8> image;
    if (ReadImageFile(path, image, 64u << 20) != LosslessStatus::Ok) return false;
    ResourceSpans spans;
    return ParseShaderSpans(image, spans, true) == LosslessStatus::Ok &&
           Eden::ValidateLsfg4(spans, out);
}
#endif

LosslessStatus GetInstalledLosslessStatus() {"""),
    ])

    # Eden loads these shaders when the renderer starts, whether frames are to be generated or not:
    # the reasons are only written when the setting is on, or every session without the user's
    # Lossless.dll would say so.
    port.adapt('src/video_core/renderer_vulkan/present/lsfg_shaders.cpp', 'vulkan_lsfg_shaders.cpp', [
        ('#include "video_core/vulkan_common/vulkan_device.h"',
         '#include <string>\nimport common.settings;\n#include "video_core/vulkan_common/vulkan_device.h"\n#include "diagnostics.h"'),
        ("""    if (!device.IsVulkanMemoryModelSupported() || !device.HasNullDescriptor() ||
        !device.IsFloat16Supported()) {
        return;
    }""",
         """    const bool wanted = Settings::values.frame_gen.GetValue();
    if (!device.IsVulkanMemoryModelSupported() || !device.HasNullDescriptor() ||
        !device.IsFloat16Supported()) {
        if (wanted)
            Eden::Report("framegen",
                         ("device features: vulkanMemoryModel=" +
                          std::to_string(device.IsVulkanMemoryModelSupported()) + " nullDescriptor=" +
                          std::to_string(device.HasNullDescriptor()) + " float16=" +
                          std::to_string(device.IsFloat16Supported()) +
                          " -- all are required, and dev-settings.txt null_descriptor=off turns "
                          "the second one off").c_str());
        return;
    }"""),
        ("""    VideoCore::FrameGen::ShaderModules code;
    if (VideoCore::FrameGen::LoadShaderModules(code) != VideoCore::FrameGen::LosslessStatus::Ok) {
        return;
    }""",
         """    VideoCore::FrameGen::ShaderModules code;
    const VideoCore::FrameGen::LosslessStatus status = VideoCore::FrameGen::LoadShaderModules(code);
    if (status != VideoCore::FrameGen::LosslessStatus::Ok) {
        if (wanted)
            Eden::Report("framegen",
                         ("Lossless.dll " + VideoCore::FrameGen::GetLosslessDllPath().string() +
                          " status=" + std::to_string(static_cast<u32>(status)) +
                          " (0 ok, 1 not installed, 2 unreadable, 3 not a PE, 4 no shaders in it, "
                          "5 translation failed, 6 cache unusable)").c_str());
        return;
    }"""),
        ("""    valid = true;""",
         """    valid = true;
    if (wanted)
        Eden::Report("framegen", ("shaders ready: " + std::to_string(code.size()) + " modules").c_str());"""),
    ])
    # Two members, so that "frames are being generated" and "this image cannot take them" are said once
    # per session rather than once per process or once per frame: this object is built per renderer,
    # and the renderer is built per game session.
    port.adapt('src/video_core/renderer_vulkan/present/frame_gen.h',
          'include/video_core/renderer_vulkan/present/frame_gen.h', [
        ('    bool dumped{};', '    bool dumped{};\n    bool generation_reported{};\n    bool storage_reported{};'),
    ])
    port.adapt('src/video_core/renderer_vulkan/present/frame_gen.cpp', 'vulkan_frame_gen.cpp', [
        ('#include "video_core/vulkan_common/vulkan_device.h"',
         '#include "video_core/vulkan_common/vulkan_device.h"\n#include "diagnostics.h"'),
        ("""    if (!shaders->IsValid()) {
        unavailable = true;
        return;
    }""",
         """    if (!shaders->IsValid()) {
        Eden::Report("framegen", "LsfgShaders is not valid; see the lines above");
        unavailable = true;
        return;
    }"""),
        ("""    if (!frame->storage_view) {
        warm_streak = 0;
        return;
    }""",
         """    if (!frame->storage_view) {
        if (!storage_reported) {
            storage_reported = true;
            Eden::Report("framegen",
                         "the frame image has no storage view: the swapchain format lacks "
                         "VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT, so frames cannot be generated");
        }
        warm_streak = 0;
        return;
    }"""),
        # The gates above only say why it is not running; this says that it is.
        ("""    generated = warm && warm_streak >= LSFG_RECURRENCE_FRAMES && plan.generations > 0;""",
         """    generated = warm && warm_streak >= LSFG_RECURRENCE_FRAMES && plan.generations > 0;
    if (generated && !generation_reported) {
        generation_reported = true;
        Eden::Report("framegen",
                     ("generating " + std::to_string(plan.generations) +
                      " extra frame(s) per guest frame").c_str());
    }"""),
    ])
