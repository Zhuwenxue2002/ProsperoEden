# SPDX-License-Identifier: GPL-3.0-or-later
"""Descriptor handling, shader timings and driver pipeline cache writes."""

from . import Port, replace_exact, replace_once


def descriptors(port: Port):
    # Descriptor buffers: Eden's null buffer (nullDescriptor devices) has device address 0,
    # but WriteDescriptorBuffer passed it with the binding's range. RADV then builds a real
    # descriptor at GPU address 0; desktop kernels only log the resulting page fault, the PS5
    # kills the title (TCP read at VA 0).
    # The spec requires a null pAddressInfo (or VK_WHOLE_SIZE) for a null descriptor.
    port.adapt('src/video_core/renderer_vulkan/pipeline_helper.h',
          'include/video_core/renderer_vulkan/pipeline_helper.h', [
        ('            VkDescriptorGetInfoEXT get_info{',
         '            const VkDescriptorAddressInfoEXT* const buffer_info{\n'
         '                entry.address.address != 0 ? &address_info : nullptr};\n'
         '            VkDescriptorGetInfoEXT get_info{'),
        ('get_info.data.pUniformBuffer = &address_info;', 'get_info.data.pUniformBuffer = buffer_info;'),
        ('get_info.data.pStorageBuffer = &address_info;', 'get_info.data.pStorageBuffer = buffer_info;'),
        ('get_info.data.pUniformTexelBuffer = &address_info;', 'get_info.data.pUniformTexelBuffer = buffer_info;'),
        ('get_info.data.pStorageTexelBuffer = &address_info;', 'get_info.data.pStorageTexelBuffer = buffer_info;'),
    ])


def configure(port: Port):
    # These costs sit outside vkCreateGraphicsPipelines: guest shader translation,
    # worker readiness, and background serialization can block different threads.
    # The six phases inside Configure. draw_config is all of Configure but SetEngine's two pointer
    # assignments, and ConfigureImpl is ~210 lines; without these the 2.78 us a draw spends
    # configuring arrives as one number with nothing to aim at. One running clock, marked at the
    # boundaries the source already has.
    configure_phases = [
        ('bool GraphicsPipeline::ConfigureImpl(bool is_indexed) {',
         'bool GraphicsPipeline::ConfigureImpl(bool is_indexed) {\n'
         '    long long since = ::Eden::Performance::MarkStart();'),
        ('    buffer_cache.SetUniformBuffersState(enabled_uniform_buffer_masks, &uniform_buffer_sizes);',
         '    buffer_cache.SetUniformBuffersState(enabled_uniform_buffer_masks, &uniform_buffer_sizes);\n'
         '    // Sampler and image tables synced, uniform-buffer state set.\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::cfg_sync, since);'),
        ('    texture_cache.FillImageViews(std::span(views.data(), views.size()), false, Spec::has_images);',
         '    texture_cache.FillImageViews(std::span(views.data(), views.size()), false, Spec::has_images);\n'
         '    // Every texture handle read out of guest memory, every sampler and view filled.\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::cfg_read, since);\n'
         '    long long since_bind = ::Eden::Performance::MarkStart();'),
        ('    if (regs.transform_feedback_enabled != 0) {',
         '    // The texture-buffer loop over every enabled stage.\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::bind_tbo, since_bind);\n'
         '    if (regs.transform_feedback_enabled != 0) {'),
        ('    buffer_cache.UpdateGraphicsBuffers(is_indexed);',
         '    buffer_cache.UpdateGraphicsBuffers(is_indexed);\n'
         '    // Index, vertex, transform-feedback and per-stage buffer updates done.\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::bind_update, since_bind);'),
        ('    buffer_cache.BindHostGeometryBuffers(is_indexed);',
         '    buffer_cache.BindHostGeometryBuffers(is_indexed);\n'
         '    // Storage, texture and geometry buffers bound.\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::bind_geometry, since_bind);\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::cfg_bind, since);'),
        ('    texture_cache.UpdateRenderTargets(false);',
         '    // Descriptor queue acquired, image descriptors pushed, uploads barriered.\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::cfg_desc, since);\n'
         '    texture_cache.UpdateRenderTargets(false);'),
        ('    if (IsBuilt() && !pipeline) {',
         '    // Render targets current, feedback loops checked.\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::cfg_rt, since);\n'
         '    if (IsBuilt() && !pipeline) {'),
        ('    return ConfigureDraw(rescaling, render_area);',
         '    // Compare the descriptor payload against last draw\'s and record the bindings.\n'
         '    const bool configured = ConfigureDraw(rescaling, render_area);\n'
         '    ::Eden::Performance::Mark(::Eden::Performance::cfg_draw, since);\n'
         '    return configured;'),
    ]
    for name in ('vk_graphics_pipeline', 'vk_compute_pipeline'):
        anchors = [
            ('#include <algorithm>', '#include <algorithm>\n#include "performance.h"'),
            ('            std::unique_lock lock{build_mutex};',
             '            auto timer = Eden::Performance::VulkanTimer(16);\n            std::unique_lock lock{build_mutex};'),
        ]
        if name == 'vk_graphics_pipeline':
            anchors += configure_phases
        port.adapt(f'src/video_core/renderer_vulkan/{name}.cpp', name + '_cost.cpp', anchors)


def shader_cache(port: Port):
    shader_costs = [
        ('#include <algorithm>', '#include <algorithm>\n#include <cstdio>\n#include <set>\n#include <unordered_set>\n'
         '#include "performance.h"\n#include "dev_vulkan.h"\n#include "diagnostics.h"'),
        # Development crash probes: report each pipeline's first use (stage hashes) to klog,
        # which survives a GPU fault that kills the title.
        ('    current_pipeline = pipeline.get();\n    return BuiltPipeline(current_pipeline);\n}',
         '    current_pipeline = pipeline.get();\n'
         '    if (::Eden::DevVulkan::trace_pipelines) {\n'
         '        static std::unordered_set<const void*> traced;\n'
         '        if (traced.insert(current_pipeline).second) {\n'
         '            const auto& h = graphics_key.unique_hashes;\n'
         '            char text[256];\n'
         '            std::snprintf(text, sizeof(text), "G%zu p=%p new=%d va=%llx vb=%llx tc=%llx te=%llx gs=%llx fs=%llx",\n'
         '                          traced.size(), (const void*)current_pipeline, int(is_new), (unsigned long long)h[0], (unsigned long long)h[1],\n'
         '                          (unsigned long long)h[2], (unsigned long long)h[3], (unsigned long long)h[4],\n'
         '                          (unsigned long long)h[5]);\n'
         '            ::Eden::Report("pipeline", text);\n'
         '            LOG_INFO(Render_Vulkan, "EDEN_PIPELINE_FIRST_USE {}", text);\n'
         '        }\n'
         '    }\n'
         '    return BuiltPipeline(current_pipeline);\n}'),
        # Keep Eden's large-storage variant selection after tracing the base pipeline.
        ('        pipeline = CreateComputePipeline(key, shader);\n    }\n',
         '        pipeline = CreateComputePipeline(key, shader);\n    }\n'
         '    if (::Eden::DevVulkan::trace_pipelines && pipeline) {\n'
         '        static std::unordered_set<const void*> traced;\n'
         '        if (traced.insert(pipeline.get()).second) {\n'
         '            char text[160];\n'
         '            std::snprintf(text, sizeof(text), "C%zu p=%p new=%d cs=%llx shared=%u wg=%u,%u,%u", traced.size(),\n'
         '                          (const void*)pipeline.get(), int(is_new), (unsigned long long)key.unique_hash, unsigned(key.shared_memory_size),\n'
         '                          unsigned(key.workgroup_size[0]), unsigned(key.workgroup_size[1]),\n'
         '                          unsigned(key.workgroup_size[2]));\n'
         '            ::Eden::Report("pipeline", text);\n'
         '            LOG_INFO(Render_Vulkan, "EDEN_PIPELINE_FIRST_USE {}", text);\n'
         '        }\n'
         '    }\n'),
        ('std::unique_ptr<GraphicsPipeline> PipelineCache::CreateGraphicsPipeline() {',
         'std::unique_ptr<GraphicsPipeline> PipelineCache::CreateGraphicsPipeline() {\n    auto timer = Eden::Performance::VulkanTimer(17);'),
        ('    const ComputePipelineCacheKey& key, const ShaderInfo* shader) {',
         '    const ComputePipelineCacheKey& key, const ShaderInfo* shader) {\n    auto timer = Eden::Performance::VulkanTimer(17);'),
        ('                                                 u32 cache_version) try {',
         '                                                 u32 cache_version) try {\n    auto timer = Eden::Performance::VulkanTimer(18);'),
        ('}\n\nPipelineCache::~PipelineCache()',
         '    if (Eden::Performance::vulkan_cost_enabled.load(std::memory_order_relaxed))\n'
         '        std::printf("EDEN_VULKAN_DYNAMIC blend=%u enables=%u vertex=%u\\n",\n'
         '                    unsigned(dynamic_features.has_extended_dynamic_state_3_blend),\n'
         '                    unsigned(dynamic_features.has_extended_dynamic_state_3_enables),\n'
         '                    unsigned(dynamic_features.has_dynamic_vertex_input));\n'
         '}\n\nPipelineCache::~PipelineCache()'),
        # Static vertex input (no attribute) for pipelines whose vertex shader reads no vertex attribute
        # (dev_vulkan.h static_vertex_input): with VK_EXT_vertex_input_dynamic_state the console's
        # driver drew them wrong (a full-screen triangle from the vertex index covering a game's
        # cutscenes with a flat colour). Building a pipeline records whether its vertex shader reads
        # attributes; the static key has no attribute, so the disk cache keeps loading it.
        ('#include "video_core/engines/maxwell_3d.h"',
         '#include "video_core/engines/maxwell_3d.h"\n#include "video_core/dirty_flags.h"\n'
         '#include <atomic>\n#include <mutex>\n#include <set>\n#include <unordered_set>\n'
         '#include "video_core/renderer_vulkan/vk_state_tracker.h"'),
        ('GraphicsPipeline* PipelineCache::CurrentGraphicsPipeline() {',
         """namespace {
std::mutex eden_attributeless_mutex;
using EdenVertexIdentity = std::array<u64, 2>;
std::set<EdenVertexIdentity> eden_attributeless_vertex;
std::atomic<u32> eden_attributeless_generation{0};
bool eden_static_vertex_input_bound = false;

void EdenRecordAttributeless(EdenVertexIdentity vertex_hash, const Shader::Info& info) {
    for (size_t index = 0; index < Shader::IR::NUM_GENERICS; ++index) {
        if (info.loads.Generic(index)) {
            return;
        }
    }
    std::scoped_lock lock{eden_attributeless_mutex};
    if (eden_attributeless_vertex.insert(vertex_hash).second) {
        eden_attributeless_generation.fetch_add(1, std::memory_order_release);
    }
}

// GPU thread: whether the vertex shader reads no attribute, as far as built pipelines tell.
bool EdenAttributeless(EdenVertexIdentity vertex_hash) {
    static EdenVertexIdentity last_hash{};
    static u32 last_generation = ~0u;
    static bool last_result = false;
    const u32 generation = eden_attributeless_generation.load(std::memory_order_acquire);
    if (vertex_hash != last_hash || generation != last_generation) {
        std::scoped_lock lock{eden_attributeless_mutex};
        last_hash = vertex_hash;
        last_generation = generation;
        last_result = eden_attributeless_vertex.contains(vertex_hash);
    }
    return last_result;
}

// A static key without attributes (what the loader takes back from the disk cache).
bool EdenAttributelessStaticKey(const FixedPipelineState& state) {
    return state.dynamic_vertex_input == 0 &&
           std::ranges::none_of(state.attributes,
                                [](const auto& attribute) { return attribute.raw != 0; });
}
} // Anonymous namespace

GraphicsPipeline* PipelineCache::CurrentGraphicsPipeline() {"""),
        ('    graphics_key.state.Refresh(*maxwell3d, dynamic_features);\n',
         """    graphics_key.state.Refresh(*maxwell3d, dynamic_features);
    const bool static_vertex_input = graphics_key.state.dynamic_vertex_input != 0 &&
                                     ::Eden::DevVulkan::static_vertex_input &&
                                     EdenAttributeless({graphics_key.unique_hashes[0], graphics_key.unique_hashes[1]});
    if (static_vertex_input) {
        // Instance-rate streams as the registers set them (with every stream per vertex the
        // driver drew these wrong too); no attribute, so the key does not depend on what the
        // registers hold for attributes the shader does not read.
        const auto& regs = maxwell3d->regs;
        graphics_key.state.dynamic_vertex_input.Assign(0);
        graphics_key.state.enabled_divisors = 0;
        graphics_key.state.attributes = {};
        graphics_key.state.binding_divisors = {};
        for (size_t index = 0; index < Maxwell::NumVertexArrays; ++index) {
            const bool is_enabled = regs.vertex_stream_instances.IsInstancingEnabled(index);
            graphics_key.state.binding_divisors[index] =
                is_enabled ? regs.vertex_streams[index].frequency : 0;
            graphics_key.state.enabled_divisors |= (is_enabled ? u64{1} : 0) << index;
        }
        // The union's attribute_types now holds divisors: the next dynamic draw recomputes them
        // and sets its vertex input again (a static pipeline replaced it).
        maxwell3d->dirty.flags[Dirty::VertexInput] = true;
    }
    if (static_vertex_input && !eden_static_vertex_input_bound) {
        // Rebind the vertex buffers with their strides, dynamic state of the static pipeline.
        auto& flags = maxwell3d->dirty.flags;
        flags[VideoCommon::Dirty::VertexBuffers] = true;
        for (size_t index = 0; index < Maxwell::NumVertexArrays; ++index) {
            flags[VideoCommon::Dirty::VertexBuffer0 + index] = true;
        }
    }
    eden_static_vertex_input_bound = static_vertex_input;
"""),
        ('            (key.state.dynamic_vertex_input != 0) !=\n                dynamic_features.has_dynamic_vertex_input) {',
         '            ((key.state.dynamic_vertex_input != 0) !=\n'
         '                 dynamic_features.has_dynamic_vertex_input &&\n'
         '             !(dynamic_features.has_dynamic_vertex_input &&\n'
         '               ::Eden::DevVulkan::static_vertex_input &&\n'
         '               EdenAttributelessStaticKey(key.state)))) {'),
        ('    std::array<const Shader::Info*, Maxwell::MaxShaderStage> infos{};\n',
         '    if (uses_vertex_b) {\n'
         '        EdenRecordAttributeless({key.unique_hashes[0], key.unique_hashes[1]}, programs[1].info);\n'
         '    }\n'
         '    std::array<const Shader::Info*, Maxwell::MaxShaderStage> infos{};\n'),
    ]
    # Time both graphics and compute preparation, without modifying the compiler or
    # reading guest state on another thread. These intervals overlap shader_prepare.
    shader_source = (port.source / 'src/video_core/renderer_vulkan/vk_pipeline_cache.cpp').read_text()
    for expression, index, count in (
        ('main_pools.ReleaseContents()', 19, 4),
        ('TranslateProgram(pools.inst, pools.block, env, cfg, graphics_host_info)', 21, 2),
        ('TranslateProgram(pools.inst, pools.block, env, cfg, host_info)', 21, 1),
        ('EmitSPIRV(large_storage ? large_profile : profile, runtime_info,\n'
         '                                              program, binding)', 22, 1),
        ('EmitSPIRV(large_storage ? large_profile : profile, program)', 22, 1),
        ('BuildShader(device, code)', 23, 2),
    ):
        shader_source = replace_exact(shader_source, expression,
            f'([&] {{ auto cost = Eden::Performance::VulkanTimer({index}); '
            f'return {expression}; }}())', 'Shader cost anchor changed', expected=count)
    for statement in (
        'Shader::Maxwell::Flow::CFG cfg(env, pools.flow_block, cfg_offset, index == 0);',
        'Shader::Maxwell::Flow::CFG cfg{env, pools.flow_block, env.StartAddress()};',
    ):
        expected = 2 if 'cfg_offset' in statement else 1  # graphics exception dump too
        shader_source = replace_exact(shader_source, statement,
            'auto cfg_cost = Eden::Performance::VulkanTimer(20);\n        ' + statement +
            '\n        cfg_cost.reset();', 'Shader CFG anchor changed', expected=expected)
    shader_source = replace_once(shader_source, shader_costs, 'Shader pipeline anchor changed')
    # The driver's pipeline cache file (vulkan_pipelines.bin). Eden rewrote it in place: opening it
    # emptied it, and a large game's cache takes seconds to write, so a session that ended during the
    # write (the ten-second limit on leaving a game, a crash, rest mode) left it empty or cut off, and
    # every pipeline was compiled again at the next start (#170). It is now written beside the old
    # file and renamed over it once whole, and leaving a game rewrites it only when pipelines were
    # added since it was last written.
    # The anchors include the timer the cost patches above add to the function.
    pipeline_cache_writes = [
        ('PipelineCache::~PipelineCache() {\n'
         '    if (use_vulkan_pipeline_cache && !vulkan_pipeline_cache_filename.empty()) {\n'
         '        SerializeVulkanPipelineCache(vulkan_pipeline_cache_filename, vulkan_pipeline_cache,\n'
         '                                     CACHE_VERSION);\n'
         '    }\n'
         '}\n',
         'PipelineCache::~PipelineCache() {\n'
         '    if (use_vulkan_pipeline_cache && !vulkan_pipeline_cache_filename.empty()) {\n'
         '        // A flush still being written would race this one for the same file.\n'
         '        serialization_thread.WaitForRequests();\n'
         '        // Written after the game loaded and at each flush: with no pipeline added since,\n'
         '        // the file already holds everything, and writing it again only delays leaving.\n'
         '        const bool written = last_flush.time_since_epoch().count() != 0;\n'
         '        if (!written || pipelines_since_flush != 0) {\n'
         '            SerializeVulkanPipelineCache(vulkan_pipeline_cache_filename, vulkan_pipeline_cache,\n'
         '                                         CACHE_VERSION);\n'
         '        }\n'
         '    }\n'
         '}\n'),
        ('''void PipelineCache::SerializeVulkanPipelineCache(const std::filesystem::path& filename,
                                                 const vk::PipelineCache& pipeline_cache,
                                                 u32 cache_version) try {
    auto timer = Eden::Performance::VulkanTimer(18);
    std::ofstream file(filename, std::ios::binary);
    file.exceptions(std::ifstream::failbit);
    if (!file.is_open()) {
        LOG_ERROR(Common_Filesystem, "Failed to open Vulkan driver pipeline cache file {}",
                  Common::FS::PathToUTF8String(filename));
        return;
    }
    file.write(VULKAN_CACHE_MAGIC_NUMBER.data(), VULKAN_CACHE_MAGIC_NUMBER.size())
        .write(reinterpret_cast<const char*>(&cache_version), sizeof(cache_version));

    size_t cache_size = 0;
    std::vector<char> cache_data;
    if (pipeline_cache) {
        pipeline_cache.Read(&cache_size, nullptr);
        cache_data.resize(cache_size);
        pipeline_cache.Read(&cache_size, cache_data.data());
    }
    file.write(cache_data.data(), cache_size);

    LOG_INFO(Render_Vulkan, "Vulkan driver pipelines cached at: {}",
             Common::FS::PathToUTF8String(filename));

} catch (const std::ios_base::failure& e) {
    LOG_ERROR(Common_Filesystem, "{}", e.what());
    if (!Common::FS::RemoveFile(filename)) {
        LOG_ERROR(Common_Filesystem, "Failed to delete Vulkan driver pipeline cache file {}",
                  Common::FS::PathToUTF8String(filename));
    }
}
''',
    '''void PipelineCache::SerializeVulkanPipelineCache(const std::filesystem::path& filename,
                                                 const vk::PipelineCache& pipeline_cache,
                                                 u32 cache_version) {
    auto timer = Eden::Performance::VulkanTimer(18);  // as the port times the write it replaces
    // Written whole beside the cache, then renamed over it: until the rename the previous cache
    // stays as it was, and a write that fails or is cut short leaves it alone.
    auto partial = filename;
    partial += ".part";
    std::error_code error;
    try {
        size_t cache_size = 0;
        std::vector<char> cache_data;
        if (pipeline_cache) {
            pipeline_cache.Read(&cache_size, nullptr);
            cache_data.resize(cache_size);
            pipeline_cache.Read(&cache_size, cache_data.data());
        }
        {
            std::ofstream file(partial, std::ios::binary | std::ios::trunc);
            if (!file.is_open()) {
                LOG_ERROR(Common_Filesystem, "Failed to open Vulkan driver pipeline cache file {}",
                          Common::FS::PathToUTF8String(partial));
                return;
            }
            file.exceptions(std::ofstream::failbit | std::ofstream::badbit);
            file.write(VULKAN_CACHE_MAGIC_NUMBER.data(), VULKAN_CACHE_MAGIC_NUMBER.size())
                .write(reinterpret_cast<const char*>(&cache_version), sizeof(cache_version))
                .write(cache_data.data(), static_cast<std::streamsize>(cache_size));
            file.flush();
        }
        std::filesystem::rename(partial, filename, error);
        if (error) {
            LOG_ERROR(Common_Filesystem, "Failed to replace Vulkan driver pipeline cache file {}: {}",
                      Common::FS::PathToUTF8String(filename), error.message());
            std::filesystem::remove(partial, error);
            return;
        }
        LOG_INFO(Render_Vulkan, "Vulkan driver pipelines cached at: {}",
                 Common::FS::PathToUTF8String(filename));
    } catch (const std::ios_base::failure& e) {
        LOG_ERROR(Common_Filesystem, "{}", e.what());
        std::filesystem::remove(partial, error);
    } catch (const std::bad_alloc&) {
        // A copy of a large cache did not fit in memory: keep the one on disk.
        LOG_ERROR(Render_Vulkan, "No memory to copy the Vulkan driver pipeline cache; kept the previous file");
        std::filesystem::remove(partial, error);
    }
}
'''),
    ]
    shader_source = replace_once(shader_source, pipeline_cache_writes, 'Pipeline cache write anchor changed')
    port.write('vk_pipeline_cache_cost.cpp', shader_source)
