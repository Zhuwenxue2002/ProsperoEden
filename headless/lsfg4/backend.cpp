// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkan execution of Longshot Oberon's LSFG 4 chain on PE's presentation queue.
// The application contains no Lossless shaders. See THIRD_PARTY_NOTICES.md.
#include "backend.h"
#include "diagnostics.h"
#include "dxbc_spirv.h"
#include "lsfg4_chain.h"
#include "lsfg4_guard.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <iterator>
#include <limits>
#include <new>
#include <numeric>
#include <pthread.h>
#include <string>

namespace Eden {
namespace {

// Vulkan leaves most creation outputs undefined on failure. Only transfer a
// successful handle into State, whose destructor also runs after partial setup.
template <class Handle, class Function, class Info>
bool createHandle(Handle& target, Function create, VkDevice device, const Info& info) {
    Handle handle{};
    if (create(device, &info, nullptr, &handle) != VK_SUCCESS) return false;
    target = handle;
    return true;
}

constexpr uint32_t max_bindings = 17;
constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto general = VK_IMAGE_LAYOUT_GENERAL;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto unlimited = std::numeric_limits<int>::max();
constexpr size_t check_pair = std::size(lsfg4::kShapes);
constexpr size_t repeat_real = check_pair + 1;

struct Program {
    VkDescriptorSetLayout bindings{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    std::vector<VkDescriptorSetLayoutBinding> entries;
};

struct Image {
    lsfg4::Picture spec;
    int until;
    VkImage image{};
    VkImageView view{};
    VkDeviceSize offset{};
};

struct Pass {
    size_t program{};
    int group{};
    bool external{};
    std::vector<VkDescriptorSet> sets;
};

struct Constants {
    uint32_t offset[2]{};
    uint32_t colour_kind{}, hdr{};
    float inverse_scale{}, time{};
    uint32_t unused[2]{};
};
static_assert(sizeof(Constants) == 32);

VkFormat format(lsfg4::Format f) {
    if (f == lsfg4::kRG16F) return VK_FORMAT_R16G16_SFLOAT;
    if (f == lsfg4::kR16F) return VK_FORMAT_R16_SFLOAT;
    return VK_FORMAT_R8G8B8A8_UNORM;
}

void dependency(VkCommandBuffer cmd) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, compute, compute, 0, 1, &memory, 0, nullptr, 0, nullptr);
}

} // namespace

struct Lsfg4::State {
    VkDevice device{};
    VkPhysicalDeviceMemoryProperties memory{};
    VkDeviceMemory image_memory{}, constants_memory{};
    VkBuffer constants{};
    VkDeviceSize stride{};
    VkSampler black{}, edge{};
    VkDescriptorPool pool{};
    Program programs[repeat_real + 1]{};
    lsfg4::Chain chain;
    std::vector<Pass> passes;
    std::vector<Image> images;
    std::vector<VkImageMemoryBarrier> barriers;
    std::vector<size_t> slots;
    float scale{};
    bool first = true;
    bool seed = true;
    VkDeviceSize image_bytes{};
    uint32_t parity{};
    // One RGBA8 result per fenced presentation slot, read on its next use.
    VkBuffer results{};
    VkDeviceMemory results_memory{};
    void* mapped{};
    std::vector<bool> pending;
    unsigned checked{}, repeated{}, cuts{}, outliers{}, still{}, ghosts{};

    ~State();
    bool makePrograms(const Lsfg4Resources& resources, const std::atomic<bool>& stop);
    bool buildPipeline(Program& p, const uint32_t* words, size_t bytes);
    bool schedule();
    bool allocate(VkDeviceSize bytes, uint32_t types, VkDeviceMemory& out);
    bool makeImages();
    bool makeDescriptors(uint32_t count);
    void writeSet(size_t index, VkDescriptorSet set, uint32_t current_copy,
                  VkImageView previous, VkImageView current, VkImageView output);
    void initialize(VkCommandBuffer cmd);
    bool mapResults(uint32_t count);
    void traceDecision(VkCommandBuffer cmd, uint32_t slot);
    void dispatch(VkCommandBuffer cmd, uint32_t slot, VkImageView previous,
                  VkImageView current, VkImageView output, bool features_only, VkImageView raw_current);
};

Lsfg4::State::~State() {
    if (mapped) vkUnmapMemory(device, results_memory);
    vkDestroyBuffer(device, results, nullptr);
    vkFreeMemory(device, results_memory, nullptr);
    vkDestroyDescriptorPool(device, pool, nullptr);
    for (auto& p : programs) {
        vkDestroyPipeline(device, p.pipeline, nullptr);
        vkDestroyPipelineLayout(device, p.layout, nullptr);
        vkDestroyDescriptorSetLayout(device, p.bindings, nullptr);
    }
    vkDestroySampler(device, edge, nullptr);
    vkDestroySampler(device, black, nullptr);
    vkDestroyBuffer(device, constants, nullptr);
    vkFreeMemory(device, constants_memory, nullptr);
    for (auto& i : images) {
        vkDestroyImageView(device, i.view, nullptr);
        vkDestroyImage(device, i.image, nullptr);
    }
    vkFreeMemory(device, image_memory, nullptr);
}

bool Lsfg4::State::makePrograms(const Lsfg4Resources& resources, const std::atomic<bool>& stop) {
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    if (!createHandle(black, vkCreateSampler, device, sampler)) return false;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (!createHandle(edge, vkCreateSampler, device, sampler)) return false;

    for (size_t i = 0; i < std::size(lsfg4::kShapes); ++i) {
        if (stop.load(std::memory_order_relaxed)) return false;
        auto& p = programs[i];
        const auto& shape = lsfg4::kShapes[i];
        const auto& bytes = resources.at(shape.id);
        dxbc_spirv::Info info;
        std::string why;
        std::vector<uint32_t> code;
        if (!dxbc_spirv::translate(bytes.data(), bytes.size(), code, why, {}, &info) ||
            info.constants.size() != shape.constants || info.samplers.size() != shape.samplers ||
            info.textures.size() != shape.reads || info.uavs.size() != shape.writes) {
            Report("framegen", ("LSFG 4: translation failed at " + std::to_string(shape.id) +
                                " " + why).c_str());
            return false;
        }
        // Keep the translator's register numbers. The chain lists registers in ascending order.
        constexpr auto stage = VK_SHADER_STAGE_COMPUTE_BIT;
        for (auto n : info.constants)
            p.entries.push_back({n, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, stage, nullptr});
        for (auto n : info.samplers)
            p.entries.push_back({100 + n, VK_DESCRIPTOR_TYPE_SAMPLER, 1, stage, n ? &edge : &black});
        for (auto n : info.textures)
            p.entries.push_back({200 + n, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, stage, nullptr});
        for (auto n : info.uavs)
            p.entries.push_back({300 + n, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr});
        if (!buildPipeline(p, code.data(), code.size() * sizeof(uint32_t))) {
            Report("framegen", ("LSFG 4: pipeline failed at " + std::to_string(shape.id)).c_str());
            return false;
        }
    }
    for (size_t i : {check_pair, repeat_real}) {
        auto& p = programs[i];
        constexpr auto stage = VK_SHADER_STAGE_COMPUTE_BIT;
        p.entries.push_back({100, VK_DESCRIPTOR_TYPE_SAMPLER, 1, stage, &edge});
        for (uint32_t n = 0; n < (i == check_pair ? 3u : 2u); ++n)
            p.entries.push_back({200 + n, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, stage, nullptr});
        p.entries.push_back({300, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, stage, nullptr});
    }
    return buildPipeline(programs[check_pair], PE_CHECK_PAIR_SPV, sizeof(PE_CHECK_PAIR_SPV)) &&
           buildPipeline(programs[repeat_real], PE_REPEAT_REAL_SPV, sizeof(PE_REPEAT_REAL_SPV));
}

bool Lsfg4::State::buildPipeline(Program& p, const uint32_t* words, size_t bytes) {
    if (p.entries.size() > max_bindings) return false;
    VkDescriptorSetLayoutCreateInfo bindings{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    bindings.bindingCount = static_cast<uint32_t>(p.entries.size());
    bindings.pBindings = p.entries.data();
    if (!createHandle(p.bindings, vkCreateDescriptorSetLayout, device, bindings)) return false;
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &p.bindings;
    if (!createHandle(p.layout, vkCreatePipelineLayout, device, layout)) return false;
    VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    shader.pCode = words;
    shader.codeSize = bytes;
    VkShaderModule module{};
    if (!createHandle(module, vkCreateShaderModule, device, shader)) return false;
    VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline.layout = p.layout;
    pipeline.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline.stage.module = module;
    pipeline.stage.pName = "main";
    VkPipeline created{};
    const auto result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &created);
    vkDestroyShaderModule(device, module, nullptr);
    if (result != VK_SUCCESS) return false;
    p.pipeline = created;
    return true;
}

// As in Longshot's schedule(), collect independent dispatches into barrier groups.
// Keep two copies of recurrent features. Reuse scratch only across disjoint groups.
bool Lsfg4::State::schedule() {
    const auto count = chain.pictures.size();
    std::vector<int> from(count), until(count);
    std::vector<int> groups;
    int last_feature = 0;
    for (const auto& step : chain.steps) {
        int group = step.features ? 0 : last_feature + 1;
        for (const auto& input : step.in) {
            if (input.picture >= 0 && !input.age)
                group = std::max(group, from[input.picture] + 1);
        }
        if (step.features) last_feature = std::max(last_feature, group);
        for (int output : step.out)
            if (output >= 0) from[output] = until[output] = group;
        groups.push_back(group);
    }
    std::vector<size_t> order(chain.steps.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return groups[a] < groups[b]; });
    std::vector<lsfg4::Step> sorted;
    for (auto index : order) {
        const auto& step = chain.steps[index];
        for (const auto& input : step.in)
            if (input.picture >= 0) until[input.picture] = std::max(until[input.picture], groups[index]);
        size_t program = 0;
        while (program < std::size(lsfg4::kShapes) && lsfg4::kShapes[program].id != step.shader) ++program;
        if (program == std::size(lsfg4::kShapes)) return false;
        const auto& shape = lsfg4::kShapes[program];
        if (step.in.size() != shape.reads || step.out.size() != shape.writes ||
            bool(step.constants) != bool(shape.constants)) return false;
        passes.push_back({program, groups[index], step.shader == 401 || step.shader == 404, {}});
        sorted.push_back(step);
    }
    chain.steps = std::move(sorted);

    images.push_back({{}, unlimited}); // One cleared texel for unbound inputs.
    slots.resize(count);
    order.resize(count);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return from[a] < from[b]; });
    for (size_t index : order) {
        const auto& pic = chain.pictures[index];
        if (pic.kept) {
            slots[index] = images.size();
            images.push_back({pic, unlimited});
            images.push_back({pic, unlimited});
            continue;
        }
        const auto it = std::find_if(images.begin(), images.end(), [&](const Image& i) {
            return i.until < from[index] && i.spec.w == pic.w && i.spec.h == pic.h && i.spec.format == pic.format;
        });
        slots[index] = static_cast<size_t>(it - images.begin());
        if (it == images.end()) images.push_back({pic, until[index]});
        else it->until = until[index];
    }
    // A private one-texel decision, never aliased with scratch or recurrent
    // features. Separate groups order the generated write, check and fallback.
    const int decision = static_cast<int>(chain.pictures.size());
    chain.pictures.emplace_back();
    slots.push_back(images.size());
    images.push_back({chain.pictures.back(), unlimited});
    const int group = passes.back().group;
    chain.steps.push_back({0, 0, {{lsfg4::kBefore}, {lsfg4::kNow}, {lsfg4::kMade}}, {decision}});
    passes.push_back({check_pair, group + 1, true, {}});
    chain.steps.push_back({0, 0, {{decision}, {lsfg4::kNow}}, {lsfg4::kMade},
                           {(chain.width + 15) / 16, (chain.height + 7) / 8}});
    passes.push_back({repeat_real, group + 2, true, {}});
    return true;
}

bool Lsfg4::State::allocate(VkDeviceSize bytes, uint32_t types, VkDeviceMemory& out) {
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        if (!(types & (1u << i)) || !(memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            continue;
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = bytes;
        allocation.memoryTypeIndex = i;
        return createHandle(out, vkAllocateMemory, device, allocation);
    }
    return false;
}

bool Lsfg4::State::makeImages() {
    VkDeviceSize size = 0;
    uint32_t types = ~0u;
    for (auto& i : images) {
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = format(i.spec.format);
        image.extent = {i.spec.w, i.spec.h, 1};
        image.mipLevels = image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        if (&i == &images.front()) image.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (&i == &images.back())
            image.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (!createHandle(i.image, vkCreateImage, device, image)) return false;
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, i.image, &req);
        i.offset = (size + req.alignment - 1) & ~(req.alignment - 1);
        size = i.offset + req.size;
        types &= req.memoryTypeBits;
    }
    image_bytes = size;
    if (!allocate(size, types, image_memory)) return false;
    for (auto& i : images) {
        if (vkBindImageMemory(device, i.image, image_memory, i.offset) != VK_SUCCESS) return false;
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = i.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format(i.spec.format);
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (!createHandle(i.view, vkCreateImageView, device, view)) return false;
    }
    // Prepare transitions on the builder thread, outside command recording.
    barriers.reserve(images.size());
    for (const auto& i : images) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = general;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = i.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        barriers.push_back(b);
    }
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size = stride * 2;
    buffer.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (!createHandle(constants, vkCreateBuffer, device, buffer)) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, constants, &req);
    return allocate(req.size, req.memoryTypeBits, constants_memory) &&
           vkBindBufferMemory(device, constants, constants_memory, 0) == VK_SUCCESS;
}

void Lsfg4::State::initialize(VkCommandBuffer cmd) {
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute | transfer, 0,
                         0, nullptr, 0, nullptr, static_cast<uint32_t>(barriers.size()), barriers.data());
    const VkClearColorValue zero{};
    vkCmdClearColorImage(cmd, images.front().image, general, &zero, 1, &barriers.front().subresourceRange);
    vkCmdClearColorImage(cmd, images.back().image, general, &zero, 1, &barriers.back().subresourceRange);
    Constants data{};
    data.inverse_scale = 1.0f / scale;
    vkCmdUpdateBuffer(cmd, constants, 0, sizeof(data), &data);
    data.time = 0.5f;
    vkCmdUpdateBuffer(cmd, constants, stride, sizeof(data), &data);
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT;
    vkCmdPipelineBarrier(cmd, transfer, compute, 0, 1, &ready, 0, nullptr, 0, nullptr);
}

bool Lsfg4::State::mapResults(uint32_t count) {
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size = count * 4;
    buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (!createHandle(results, vkCreateBuffer, device, buffer)) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, results, &req);
    constexpr auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) || (memory.memoryTypes[i].propertyFlags & flags) != flags)
            continue;
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = req.size;
        allocation.memoryTypeIndex = i;
        void* address{};
        if (!createHandle(results_memory, vkAllocateMemory, device, allocation) ||
            vkBindBufferMemory(device, results, results_memory, 0) != VK_SUCCESS ||
            vkMapMemory(device, results_memory, 0, req.size, 0, &address) != VK_SUCCESS) return false;
        pending.resize(count);
        mapped = address;
        return true;
    }
    return false;
}

void Lsfg4::State::traceDecision(VkCommandBuffer cmd, uint32_t slot) {
    if (!mapped || slot >= pending.size()) return;
    // GetRenderFrame waited for this slot's present_done fence. No CPU wait
    // or read of a decision still in flight on another slot.
    if (pending[slot]) {
        const auto* rgba = static_cast<const uint8_t*>(mapped) + 4 * slot;
        repeated += rgba[0] != 0;
        cuts += rgba[1] != 0;
        outliers += rgba[2] != 0;
        still += (rgba[3] & 4u) != 0;
        ghosts += (rgba[3] & 8u) != 0;
        if (++checked == 120) {
            char line[144];
            std::snprintf(line, sizeof(line), "LSFG 4 guard checked=%u interpolated=%u repeated=%u cuts=%u outliers=%u still=%u ghosts=%u",
                          checked, checked - repeated, repeated, cuts, outliers, still, ghosts);
            Report("framegen", line);
            checked = repeated = cuts = outliers = still = ghosts = 0;
        }
    }
    pending[slot] = true;
    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    before.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, compute, transfer, 0, 1, &before, 0, nullptr, 0, nullptr);
    VkBufferImageCopy region{};
    region.bufferOffset = 4 * slot;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(cmd, images.back().image, general, results, 1, &region);
    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    after.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, transfer, compute | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &after,
                         0, nullptr, 0, nullptr);
}

// Shaders 401, 404 and the guard touch frames from the presentation pool. Give them
// one set per fenced output slot, plus its own history set for restart after a gap.
// All other sets are immutable, alternating with the two feature copies.
bool Lsfg4::State::makeDescriptors(uint32_t count) {
    std::map<VkDescriptorType, uint32_t> totals;
    std::vector<VkDescriptorSetLayout> layouts;
    for (auto& pass : passes) {
        const auto& p = programs[pass.program];
        const uint32_t copies = pass.external ? count * 2 : 2;
        pass.sets.resize(copies);
        layouts.insert(layouts.end(), copies, p.bindings);
        for (const auto& entry : p.entries) totals[entry.descriptorType] += copies;
    }
    std::vector<VkDescriptorPoolSize> sizes;
    for (const auto& [type, total] : totals) sizes.push_back({type, total});
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = static_cast<uint32_t>(layouts.size());
    pool_info.poolSizeCount = static_cast<uint32_t>(sizes.size());
    pool_info.pPoolSizes = sizes.data();
    if (!createHandle(pool, vkCreateDescriptorPool, device, pool_info)) return false;
    std::vector<VkDescriptorSet> sets(layouts.size());
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = pool_info.maxSets;
    alloc.pSetLayouts = layouts.data();
    if (vkAllocateDescriptorSets(device, &alloc, sets.data()) != VK_SUCCESS) return false;
    size_t next = 0;
    for (size_t index = 0; index < passes.size(); ++index) {
        auto& pass = passes[index];
        for (uint32_t i = 0; i < pass.sets.size(); ++i) {
            pass.sets[i] = sets[next++];
            if (!pass.external) writeSet(index, pass.sets[i], i, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE);
        }
    }
    return true;
}

void Lsfg4::State::writeSet(size_t index, VkDescriptorSet set, uint32_t current_copy,
                            VkImageView previous, VkImageView current, VkImageView output) {
    const auto& step = chain.steps[index];
    const auto& program = programs[passes[index].program];
    const auto view = [&](int id, int age) -> VkImageView {
        if (id == lsfg4::kNow) return current;
        if (id == lsfg4::kBefore) return previous;
        if (id == lsfg4::kMade) return output;
        if (id == lsfg4::kNone) return images.front().view;
        const auto copy = chain.pictures[id].kept ? current_copy ^ static_cast<uint32_t>(age) : 0u;
        return images[slots[id] + copy].view;
    };
    const VkDescriptorBufferInfo block{constants, step.constants == 2 ? stride : 0, sizeof(Constants)};
    VkDescriptorImageInfo pictures[max_bindings]{};
    VkWriteDescriptorSet writes[max_bindings]{};
    uint32_t n = 0;
    size_t read = 0, write = 0;
    for (const auto& entry : program.entries) {
        if (entry.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) continue; // immutable
        auto& w = writes[n];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = set;
        w.dstBinding = entry.binding;
        w.descriptorType = entry.descriptorType;
        w.descriptorCount = 1;
        if (entry.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
            w.pBufferInfo = &block;
        } else {
            auto& picture = pictures[n];
            picture.imageLayout = general;
            if (entry.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) {
                const auto& input = step.in[read++];
                picture.imageView = view(input.picture, input.age);
                if (input.picture == lsfg4::kBefore || input.picture == lsfg4::kNow)
                    picture.imageLayout = sampled;
            } else {
                picture.imageView = view(step.out[write++], 0);
            }
            w.pImageInfo = &picture;
        }
        ++n;
    }
    vkUpdateDescriptorSets(device, n, writes, 0, nullptr);
}

void Lsfg4::State::dispatch(VkCommandBuffer cmd, uint32_t slot, VkImageView previous,
                           VkImageView current, VkImageView output, bool features_only, VkImageView raw_current) {
    int group = -1;
    VkPipeline bound{};
    for (size_t i = 0; i < passes.size(); ++i) {
        const auto& pass = passes[i];
        const auto& step = chain.steps[i];
        if (features_only && !step.features) break;
        if (pass.group != group) {
            dependency(cmd);
            group = pass.group;
        }
        const auto& program = programs[pass.program];
        const auto set = pass.external ? pass.sets[2 * slot + unsigned(features_only)]
                                       : pass.sets[parity];
        // Copy through matching storage formats even if the display view
        // swaps R and B. Use the normal sampled views for motion estimation.
        if (pass.external)
            writeSet(i, set, parity, previous, pass.program == repeat_real ? raw_current : current, output);
        if (program.pipeline != bound) {
            bound = program.pipeline;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bound);
        }
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program.layout, 0, 1, &set, 0, nullptr);
        vkCmdDispatch(cmd, step.groups[0], step.groups[1], 1);
    }
    parity ^= 1u;
}

// PS5SXP gives the shader compiler a dedicated 8 MiB stack. As in Longshot,
// continue presenting real frames until the entire chain has been published.
struct Lsfg4::Builder {
    pthread_t thread{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkExtent2D extent{};
    uint32_t slots{};
    std::shared_ptr<const Lsfg4Resources> resources;
    std::atomic<bool> stop{}, done{};
    std::unique_ptr<State> result;

    bool build();
    static void* run(void* opaque) noexcept {
        auto& job = *static_cast<Builder*>(opaque);
        const auto start = std::chrono::steady_clock::now();
        try {
            if (job.build()) {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start).count();
                char line[192];
                std::snprintf(line, sizeof(line),
                    "LSFG 4: setup %lld ms, scene guard on, %zu passes, %zu images, %.1f MiB scratch and features",
                    static_cast<long long>(ms), job.result->passes.size(), job.result->images.size(),
                    job.result->image_bytes / 1048576.0);
                Report("framegen", line);
            }
        } catch (...) {
            Report("framegen", "LSFG 4: setup exception, presenting original frames");
        }
        job.done.store(true, std::memory_order_release);
        return nullptr;
    }

    void join() {
        // A live builder still owns device resources. Never detach it on teardown.
        if (pthread_join(thread, nullptr) != 0) std::terminate();
    }
};

bool Lsfg4::Builder::build() {
    auto state = std::make_unique<State>();
    state->device = device;
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical, &properties);
    vkGetPhysicalDeviceMemoryProperties(physical, &state->memory);
    state->stride = std::max<VkDeviceSize>(properties.limits.minUniformBufferOffsetAlignment, sizeof(Constants));
    for (auto f : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16_SFLOAT}) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physical, f, &props);
        constexpr auto required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                  VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((props.optimalTilingFeatures & required) != required) {
            Report("framegen", "LSFG 4: required storage or sampling format unavailable");
            return false;
        }
    }
    state->scale = extent.height > 1200 ? 0.5f : 0.75f;
    if (!lsfg4::describe(extent.width, extent.height, state->scale, state->chain) || !state->schedule()) {
        Report("framegen", "LSFG 4: cannot schedule passes at this resolution");
        return false;
    }
    const auto& chain = state->chain;
    char mapping[160];
    std::snprintf(mapping, sizeof(mapping),
                  "LSFG 4: input/output=%ux%u flow=%ux%u inverse_scale=%.4f offset=0,0 t=0.5",
                  chain.width, chain.height, chain.flow_w, chain.flow_h, 1.0f / state->scale);
    Report("framegen", mapping);
    if (!state->makePrograms(*resources, stop)) {
        if (stop.load(std::memory_order_relaxed)) return false;
        Report("framegen", "LSFG 4: shader setup failed");
        return false;
    }
    if (stop.load(std::memory_order_relaxed)) return false;
    if (!state->makeImages() || stop.load(std::memory_order_relaxed) || !state->makeDescriptors(slots)) {
        if (stop.load(std::memory_order_relaxed)) return false;
        Report("framegen", "LSFG 4: GPU resource allocation failed");
        return false;
    }
    if (!state->mapResults(slots))
        Report("framegen", "LSFG 4: guard active, decision readback unavailable");
    result = std::move(state);
    return true;
}

Lsfg4::Lsfg4() = default;
Lsfg4::~Lsfg4() { Destroy(); }

bool Lsfg4::Start(VkPhysicalDevice physical, VkDevice device, VkExtent2D extent, uint32_t slots,
                  std::shared_ptr<const Lsfg4Resources> resources) {
    Destroy();
    std::unique_ptr<Builder> job{new (std::nothrow) Builder{}};
    if (!job) return false;
    job->physical = physical;
    job->device = device;
    job->extent = extent;
    job->slots = slots;
    job->resources = std::move(resources);
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) return false;
    const bool started = pthread_attr_setstacksize(&attr, 8 * 1024 * 1024) == 0 &&
                         pthread_create(&job->thread, &attr, Builder::run, job.get()) == 0;
    pthread_attr_destroy(&attr);
    if (!started) return false;
    builder_ = std::move(job);
    Report("framegen", "LSFG 4: preparing in background, presenting original frames");
    return true;
}

bool Lsfg4::Poll() {
    if (!builder_ || !builder_->done.load(std::memory_order_acquire)) return Ready();
    builder_->join();
    state_ = std::move(builder_->result);
    builder_.reset();
    Report("framegen", Ready() ? "LSFG 4 (PE): ready, fixed 2x"
                               : "LSFG 4: setup failed, presenting original frames");
    return Ready();
}

void Lsfg4::Destroy() {
    if (builder_) {
        builder_->stop.store(true, std::memory_order_relaxed);
        builder_->join();
        builder_.reset();
    }
    state_.reset();
}

void Lsfg4::ResetHistory() {
    state_->seed = true;
}

void Lsfg4::Record(VkCommandBuffer cmd, uint32_t slot, VkImageView previous,
                   VkImageView current, VkImageView output, VkImageView raw_current) {
    if (state_->first) {
        // The shared presenter's first frame only seeds history. On the first
        // generated frame compute both feature sets, with separate descriptors.
        state_->initialize(cmd);
        state_->first = false;
    }
    if (state_->seed) {
        state_->dispatch(cmd, slot, previous, previous, output, true, raw_current);
        state_->seed = false;
    }
    state_->dispatch(cmd, slot, previous, current, output, false, raw_current);
    state_->traceDecision(cmd, slot);
}

} // namespace Eden
