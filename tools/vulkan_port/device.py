# SPDX-License-Identifier: GPL-3.0-or-later
"""Device features, allocator accounting and PS5 platform entry points."""

from . import Port


def features(port: Port):
    # Development A/B switches for device features (headless/dev_vulkan.h, dev-settings).
    port.adapt('src/video_core/vulkan_common/vulkan_device.cpp', 'vulkan_device.cpp', [
        ('#include <algorithm>', '#include <algorithm>\n#include <cstdio>\n#include "dev_vulkan.h"\n#include "performance.h"'),
        # The allocator counts what it holds itself instead of asking the driver. The driver's figures
        # are wrong on the console: it counts each allocation of graphics memory twice (as VRAM and as
        # visible VRAM), so the allocator saw the budget of the 8 GiB heap used up at 4 GiB. From there
        # it could make no more of its 256 MiB blocks and gave every image memory of its own: 926
        # allocations where 40 blocks had done, a third of what it held unused (1.3 of 3.9 GiB in a large
        # open-world game at 2x), and the shared pool cut into hundreds of pieces. Without the driver's
        # budget its own count stands against four fifths of the heap.
        ('    if (extensions.memory_budget) {\n        flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;\n    }\n',
         '    // The driver\'s budget is not asked for: its count is double (tools/prepare-vulkan-port.py).\n'),
        # "Memory in use" for the texture and buffer caches: on the console, the budget less what is
        # left of the pool the CPU shares with the GPU (performance.h, graphics_memory_free).
        ('u64 Device::GetDeviceMemoryUsage() const {\n',
         'namespace {\n'
         '// The largest block of the shared pool that was free when the device was made: about the most\n'
         '// graphics can be given in this session.\n'
         'u64 graphics_capacity = 0;\n'
         '}\n\n'
         'u64 Device::GetDeviceMemoryUsage() const {\n'
         '    if (const auto free_memory = ::Eden::Performance::graphics_memory_free.load(std::memory_order_relaxed);\n'
         '        free_memory && ::Eden::Performance::graphics_usage_from_pool.load(std::memory_order_relaxed)) {\n'
         '        // The caches evict what is unused 1.6 GiB under the budget and evict hard 0.8 GiB under\n'
         '        // it. Where the pool could never give graphics 6.4 GiB, those marks become a quarter\n'
         '        // and an eighth of what it could give.\n'
         '        const double scale = graphics_capacity != 0 && graphics_capacity < 6400_MiB\n'
         '                                 ? static_cast<double>(6400_MiB) / static_cast<double>(graphics_capacity)\n'
         '                                 : 1.0;\n'
         '        const u64 free_bytes = static_cast<u64>(static_cast<double>(free_memory()) * scale);\n'
         '        return device_access_memory > free_bytes ? device_access_memory - free_bytes : 0;\n'
         '    }\n'),
        ('    extensions.descriptor_buffer = features.descriptor_buffer.descriptorBuffer;',
         '    extensions.descriptor_buffer = features.descriptor_buffer.descriptorBuffer &&\n'
         '        !::Eden::DevVulkan::disable_descriptor_buffer;'),
        ('    features.robustness2.robustBufferAccess2 = VK_FALSE;\n'
         '    features.robustness2.robustImageAccess2 = VK_FALSE;\n'
         '    extensions.robustness_2 = features.robustness2.nullDescriptor;',
         '    if (!::Eden::DevVulkan::robustness2) {\n'
         '        features.robustness2.robustBufferAccess2 = VK_FALSE;\n'
         '        features.robustness2.robustImageAccess2 = VK_FALSE;\n'
         '    }\n'
         '    if (::Eden::DevVulkan::disable_null_descriptor) {\n'
         '        features.robustness2.nullDescriptor = VK_FALSE;\n'
         '    }\n'
         '    extensions.robustness_2 = features.robustness2.nullDescriptor;'),
        ('            (queue_family_properties[*graphics].queueFlags & VK_QUEUE_SPARSE_BINDING_BIT) != 0;',
         '            (queue_family_properties[*graphics].queueFlags & VK_QUEUE_SPARSE_BINDING_BIT) != 0 &&\n'
         '            !::Eden::DevVulkan::disable_sparse;'),
        ('            features.custom_border_color.customBorderColorWithoutFormat;\n    }\n'
         '    RemoveExtensionFeatureIfUnsuitable(extensions.custom_border_color',
         '            features.custom_border_color.customBorderColorWithoutFormat &&\n'
         '            !::Eden::DevVulkan::disable_custom_border;\n    }\n'
         '    RemoveExtensionFeatureIfUnsuitable(extensions.custom_border_color'),
        # dev-settings conditional_rendering=off: guest render-enable conditions are resolved
        # without VK_EXT_conditional_rendering (the path Eden takes on drivers without it).
        ('    // VK_EXT_border_color_swizzle\n',
         '    if (::Eden::DevVulkan::disable_conditional_rendering) {\n'
         '        extensions.conditional_rendering = false;\n    }\n'
         '    // VK_EXT_border_color_swizzle\n'),
        # The heaps and the budget the texture/buffer caches size themselves from.
        ('            device_access_memory = std::min<u64>(device_access_memory, normal_memory + scaler_memory);\n'
         '        }\n    }\n}\n',
         '            device_access_memory = std::min<u64>(device_access_memory, normal_memory + scaler_memory);\n'
         '        }\n    }\n'
         '    if (const auto free_memory = ::Eden::Performance::graphics_memory_free.load(std::memory_order_relaxed)) {\n'
         '        graphics_capacity = free_memory();\n'
         '    }\n'
         '    std::printf("EDEN_VULKAN_MEMORY integrated=%d heaps=%zu local=%llu initial_usage=%llu device_access=%llu "\n'
         '                "capacity=%llu\\n",\n'
         '                int(is_integrated), valid_heap_memory.size(), static_cast<unsigned long long>(local_memory),\n'
         '                static_cast<unsigned long long>(device_initial_usage),\n'
         '                static_cast<unsigned long long>(device_access_memory),\n'
         '                static_cast<unsigned long long>(graphics_capacity));\n}\n'),
    ])


def allocator(port: Port):
    # The allocator's budget is the driver's, and on the console it does not say what is available: the
    # driver counts each allocation of graphics memory twice (as VRAM and as visible VRAM), so the budget
    # of the 8 GiB heap is used up at 4 GiB, and it knows nothing of the pool the CPU shares. Eden asks
    # for images and buffers within the budget and takes a refusal as final (its Commit paths do not:
    # they ask again outside the budget). A large open-world game at 2x ended with "ran out of graphics
    # memory" while the pool had 0.75 GiB in one block and 1.5 GiB free. An image or a buffer the budget
    # refuses is asked for again outside it, as Commit does; the driver refuses when the pool has no
    # room, and that is still the session's end.
    allocator = (port.source / 'src/video_core/vulkan_common/vulkan_memory_allocator.cpp').read_text()
    for call in ('vmaCreateImage(allocator, &ci, &alloc_ci, &handle, &allocation, &alloc_info)',
                 'vmaCreateBuffer(allocator, &ci, &alloc_ci, &handle, &allocation, &alloc_info)',
                 'vmaCreateBufferWithAlignment(allocator, &ci, &alloc_ci, min_alignment, &handle,\n'
                 '                                           &allocation, &alloc_info)'):
        old = '    vk::Check(' + call + ');\n'
        if allocator.count(old) != 1:
            raise RuntimeError(f'Pinned Vulkan allocator changed: {call[:28]} is there {allocator.count(old)} times')
        allocator = allocator.replace(old, (
            '    VkResult created = CALL;\n'
            '    if (created != VK_SUCCESS) {\n'
            '        VmaAllocationCreateInfo outside_budget = alloc_ci;\n'
            '        outside_budget.flags &= ~static_cast<VmaAllocationCreateFlags>(VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT);\n'
            '        created = AGAIN;\n'
            '        const auto times = ::Eden::Performance::outside_budget.fetch_add(1, std::memory_order_relaxed) + 1;\n'
            '        if ((times & (times - 1)) == 0)  // the 1st, 2nd, 4th, 8th ... time\n'
            '            std::fprintf(stderr, "[ProsperoEden] graphics memory: the allocator\'s budget refused %llu requests; "\n'
            '                         "asked again outside it (result %d): DETAIL\\n", static_cast<unsigned long long>(times), int(created),\n'
            '                         VALUES);\n'
            # Refused outside the budget too: the session ends here, and its log says what there was.
            '        if (created != VK_SUCCESS) {\n'
            '            VmaBudget held[VK_MAX_MEMORY_HEAPS]{};\n'
            '            vmaGetHeapBudgets(allocator, held);\n'
            '            unsigned long long blocks = 0, used = 0;\n'
            '            for (const VmaBudget& heap : held) {\n'
            '                blocks += heap.statistics.blockBytes;\n'
            '                used += heap.statistics.allocationBytes;\n'
            '            }\n'
            '            const auto free_block = ::Eden::Performance::graphics_memory_free.load(std::memory_order_relaxed);\n'
            '            std::fprintf(stderr, "[ProsperoEden] graphics memory: refused outside the budget too (result %d): the pool\'s "\n'
            '                         "largest free block is %llu MiB; the allocator holds %llu MiB in blocks, %llu MiB of it in use\\n",\n'
            '                         int(created), free_block ? free_block() >> 20 : 0ull, blocks >> 20, used >> 20);\n'
            '        }\n'
            '    }\n'
            '    vk::Check(created);\n'
            ).replace('CALL', call).replace('AGAIN', call.replace('&alloc_ci', '&outside_budget'))
            .replace('DETAIL', 'image %ux%ux%u, %u layers, %u levels, %u samples, format %d' if 'Image' in call
                     else 'buffer of %llu bytes, usage 0x%x')
            .replace('VALUES', 'ci.extent.width, ci.extent.height, ci.extent.depth, ci.arrayLayers, ci.mipLevels, '
                     'unsigned(ci.samples), int(ci.format)' if 'Image' in call
                     else 'static_cast<unsigned long long>(ci.size), unsigned(ci.usage)'))
    # What the allocator holds in its blocks, for the FPS overlay (performance.h, graphics_memory_held):
    # asked while there is an allocator, a sum of counters it keeps.
    held_ctor = ('MemoryAllocator::MemoryAllocator(const Device &device_)\n', 'MemoryAllocator::~MemoryAllocator() = default;\n',
                 '                    device_.GetPhysical().GetProperties().limits.bufferImageGranularity} {\n')
    for anchor in held_ctor:
        if allocator.count(anchor) != 1:
            raise RuntimeError(f'Pinned Vulkan allocator changed: {anchor[:40]} is there {allocator.count(anchor)} times')
    allocator = allocator.replace(held_ctor[0], (
        'namespace {\n'
        'std::atomic<VmaAllocator> overlay_allocator{nullptr};\n'
        'unsigned long long GraphicsMemoryHeld() {\n'
        '    const VmaAllocator allocator = overlay_allocator.load(std::memory_order_acquire);\n'
        '    if (allocator == nullptr) return 0;\n'
        '    VmaBudget held[VK_MAX_MEMORY_HEAPS]{};\n'
        '    vmaGetHeapBudgets(allocator, held);\n'
        '    unsigned long long blocks = 0;\n'
        '    for (const VmaBudget& heap : held) blocks += heap.statistics.blockBytes;\n'
        '    return blocks;\n'
        '}\n'
        '} // namespace\n\n') + held_ctor[0])
    allocator = allocator.replace(held_ctor[2], held_ctor[2] + (
        '    overlay_allocator.store(allocator, std::memory_order_release);\n'
        '    ::Eden::Performance::graphics_memory_held.store(&GraphicsMemoryHeld, std::memory_order_release);\n'))
    allocator = allocator.replace(held_ctor[1], (
        'MemoryAllocator::~MemoryAllocator() {\n'
        '    ::Eden::Performance::graphics_memory_held.store(nullptr, std::memory_order_release);\n'
        '    overlay_allocator.store(nullptr, std::memory_order_release);\n'
        '}\n'))
    include = '#include "video_core/vulkan_common/vulkan_memory_allocator.h"\n'
    if allocator.count(include) != 1:
        raise RuntimeError('Pinned Vulkan allocator changed: its own include')
    allocator = allocator.replace(include, include + '#include <atomic>\n#include <cstdio>\n#include "performance.h"\n')
    port.write('vulkan_memory_allocator.cpp', allocator)


def platform(port: Port):
    # vulkan.h's PS5_NATIVE X11 guard is in tools/eden-patches/09-vulkan-no-x11.diff: the source
    # file is picked before include/video_core on the video_core compilation (and clang-scan-deps).
    port.adapt('src/video_core/vulkan_common/vulkan_instance.cpp', 'vulkan_instance.cpp', [
        ('namespace Vulkan {', 'extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char*);\n\nnamespace Vulkan {'),
        ('    case Core::Frontend::WindowSystemType::Headless:', '    case Core::Frontend::WindowSystemType::PS5:\n        extensions.push_back(VK_KHR_DISPLAY_EXTENSION_NAME);\n        break;\n    case Core::Frontend::WindowSystemType::Headless:'),
        ('#else\n    case Core::Frontend::WindowSystemType::X11:', '#elif !defined(PS5_NATIVE)\n    case Core::Frontend::WindowSystemType::X11:'),
        ('''    if (!library.IsOpen()) {
        LOG_ERROR(Render_Vulkan, "Vulkan library not available");
        throw vk::Exception(VK_ERROR_INITIALIZATION_FAILED);
    }
    if (!library.GetSymbol("vkGetInstanceProcAddr", &dld.vkGetInstanceProcAddr)) {
        LOG_ERROR(Render_Vulkan, "vkGetInstanceProcAddr not present in Vulkan");
        throw vk::Exception(VK_ERROR_INITIALIZATION_FAILED);
    }''', '    (void)library;\n    dld.vkGetInstanceProcAddr = &::vkGetInstanceProcAddr;'),
    ])
    port.adapt('src/video_core/vulkan_common/vulkan_library.cpp', 'vulkan_library.cpp', [
        ('#if defined(__ANDROID__) && defined(ARCHITECTURE_arm64)', '#if defined(PS5_NATIVE)\n    return std::make_shared<Common::DynamicLibrary>();\n#elif defined(__ANDROID__) && defined(ARCHITECTURE_arm64)'),
    ])
    port.adapt('src/video_core/vulkan_common/vulkan_wrapper.h', 'include/video_core/vulkan_common/vulkan_wrapper.h', [
        ('#include <array>', '#include <array>\n#include <cstdio>\n#include "performance.h"'),
        ('return dld->vkQueueSubmit(queue,', 'auto timer = Eden::Performance::VulkanTimer(2);\n        return dld->vkQueueSubmit(queue,'),
        ('return dld->vkQueueSubmit2(queue,', 'auto timer = Eden::Performance::VulkanTimer(2);\n        return dld->vkQueueSubmit2(queue,'),
        ('return dld->vkWaitForFences(owner,', 'auto timer = Eden::Performance::VulkanTimer(3);\n        return dld->vkWaitForFences(owner,'),
        ('const VkResult result = dld->vkWaitSemaphores(owner,', 'auto timer = Eden::Performance::VulkanTimer(4);\n        const VkResult result = dld->vkWaitSemaphores(owner,'),
        ('return dld->vkDeviceWaitIdle(handle);', 'auto timer = Eden::Performance::VulkanTimer(5);\n        return dld->vkDeviceWaitIdle(handle);'),
        ('''inline void Check(VkResult result) {
    if (result != VK_SUCCESS) {
        throw Exception(result);''', '''inline void Check(VkResult result, const char* file = __builtin_FILE(),
                  int line = __builtin_LINE(), const char* operation = __builtin_FUNCTION()) {
    if (result != VK_SUCCESS) {
        std::fprintf(stderr, "[ProsperoEden] Vulkan failure: %s:%d (%s) VkResult=%d\\n",
                     file, line, operation, static_cast<int>(result));
        throw Exception(result);'''),
    ])
    port.adapt('src/video_core/vulkan_common/vulkan_wrapper.cpp', 'vulkan_wrapper.cpp', [
        ('#include "video_core/vulkan_common/vulkan_wrapper.h"', '#include "video_core/vulkan_common/vulkan_wrapper.h"\n#include "performance.h"'),
        ('auto const result = dld->vkCreateGraphicsPipelines(', 'auto timer = Eden::Performance::VulkanTimer(0);\n    auto const result = dld->vkCreateGraphicsPipelines('),
        ('Check(dld->vkCreateComputePipelines(', 'auto timer = Eden::Performance::VulkanTimer(1);\n    Check(dld->vkCreateComputePipelines('),
    ])
