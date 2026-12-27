// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkan execution of Longshot Oberon's LSFG 4 chain on PE's presentation queue.
// The application contains no Lossless shaders. See THIRD_PARTY_NOTICES.md.
#include "backend.h"
#include "diagnostics.h"
#include "dxbc_spirv.h"
#include "lsfg4_chain.h"
#include "update_check/self_update_sha256.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <numeric>
#include <string>

namespace Eden {
namespace {

// PS5SXP LsfgShaders.cpp, Copyright (C) 2026 swordpdf, GPL-3.0-or-later.
// SHA-256 of each supported DXBC resource in Lossless.dll 3.3.0.0.
// Check before translating. The absence of a separate HUD omits 427..431.
constexpr const char* digests[] = {
    "55b499cf673031430f53e05bffc54c0b6cff47bc14161e47b4c86c3f2f509652", // 401
    "c90e8da0ce7053c306785358638134d5e7d9b89d334c8c95af72fc547eb169e3", // 402
    "36a7649a3d8f87a1f2cb3165b0336a775e7fdf24a393400783196b9cf517d366", // 403
    "8e3c2b03bacc9722ea049108154b733b44746ba1e158da4c6a0109df8b05d8a9", // 404
    "5eab20e7940fef0ad155acae7f61c23b6d0939a1571caefe65ed620a2fb352a6", // 405
    "0ac7f43b1cd6aa2e532af807a52cfadd6011a34a751d507a9f8396fabecca008", // 406
    "43b332d4043c1de360d61e76b10a03ca72f05723bd4e88c9a19113eeff9bdc3d", // 407
    "4c37e80a4927a9208f680c5ed94bd227da60102f9bebb639e9db44ef2cb2b07f", // 408
    "8514573c6508c315828ba72289fbcc3b0edc5e345355e5aea8ac07224e8cf7ee", // 409
    "36568964532d1c0cffd7354a028da87231796d06810150a750774987a0e739c2", // 410
    "046743052faaeba710454eb96ef9d7363367be32ff3cefcb3aad34e626b24580", // 411
    "45762e02c08be969aeb5a5a048ead157ccfaf85e905baa03b2c60a09b101dc00", // 412
    "148c26b6c321df77fadb4543cc14f99a3134f5066445d60cef689e2a7bdc19e0", // 413
    "4c59e1d5b277ce2049822dcd0b924e7b4d93ba83b3208a5e63305145f61b7945", // 414
    "06db879865f2bdb3cfaeb8e3aef797d7d8893e53590a3ce936b20cd53d5d3cf2", // 415
    "56c419a4055a3b8a36ebaf1b69fa4c37f61e72b80ee777139d172e465ab55b5f", // 416
    "56dc4b1552f346a3406afbbd141ba4c88350815d018530cb81deab933f6c78b4", // 417
    "3a9861757d338780bf4df9dc34badaa97370912d0d1a59d50317975d18259503", // 418
    "23a88e8614d5efa6bf359fcd4fd2a9a105b725764b343e54efd65517af729dfe", // 419
    "331faac2d47a74afd856ac4dd6afde7f0633593945dbcd0f33096bb3a2bab979", // 420
    "f2ded4dba82c87cc76e2698fe47ab079ed90e6ca8af67f4af939262bdeadd646", // 421
    "b45a6b1ddfa890d7b78900ef3c055004594545fa7a9ed3945c4834bb8bd6ac7b", // 422
    "cdd78184a6f044f36d4b5913e3d1582c11b0e3512743d160d5f63fb5df8287ee", // 423
    "401832893d714e64aba5ed6256c8cb911645502f9cd996c85a11c9b5b8acb509", // 424
    "0e8738ec99232ec70f62fab47151d301a7908a23ac83ae388972f76d2ec5fce4", // 425
    "379b4b8db80ec031a6abb1c5d003f62df7a66b1869851b203495eb0ba9d6c6c6", // 426
    "d4853d387c370dee2b3069bf4b9165f1054799dc5167323ab744b81c67a9e735", // 432
};
static_assert(std::size(digests) == std::size(lsfg4::kShapes));

bool matches(const std::vector<uint8_t>& bytes, size_t index) {
    self_update_sha256 hash{};
    unsigned char digest[32];
    self_update_sha256_start(&hash);
    self_update_sha256_add(&hash, bytes.data(), bytes.size());
    self_update_sha256_finish(&hash, digest);
    return self_update_sha256_matches(digest, digests[index]);
}

constexpr uint32_t max_bindings = 17;
constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto general = VK_IMAGE_LAYOUT_GENERAL;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto unlimited = std::numeric_limits<int>::max();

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
    Program programs[std::size(lsfg4::kShapes)]{};
    lsfg4::Chain chain;
    std::vector<Pass> passes;
    std::vector<Image> images;
    std::vector<size_t> slots;
    float scale{};
    bool first = true;
    uint32_t parity{};

    ~State();
    bool makePrograms(const Lsfg4Resources& resources);
    bool schedule();
    bool allocate(VkDeviceSize bytes, uint32_t types, VkDeviceMemory& out);
    bool makeImages();
    bool makeDescriptors(uint32_t count);
    void writeSet(size_t index, VkDescriptorSet set, uint32_t current_copy,
                  VkImageView previous, VkImageView current, VkImageView output);
    void initialize(VkCommandBuffer cmd);
    void dispatch(VkCommandBuffer cmd, uint32_t slot, VkImageView previous,
                  VkImageView current, VkImageView output, bool features_only);
};

Lsfg4::State::~State() {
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

bool Lsfg4::State::makePrograms(const Lsfg4Resources& resources) {
    for (size_t i = 0; i < std::size(programs); ++i) {
        const auto id = lsfg4::kShapes[i].id;
        const auto it = resources.find(id);
        if (it == resources.end() || !matches(it->second, i)) {
            Report("framegen", ("LSFG 4: expected Lossless.dll 3.3.0.0, mismatch at " +
                                std::to_string(id)).c_str());
            return false;
        }
    }
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    if (vkCreateSampler(device, &sampler, nullptr, &black) != VK_SUCCESS) return false;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(device, &sampler, nullptr, &edge) != VK_SUCCESS) return false;

    for (size_t i = 0; i < std::size(programs); ++i) {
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
        if (p.entries.size() > max_bindings) return false;
        VkDescriptorSetLayoutCreateInfo bindings{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        bindings.bindingCount = static_cast<uint32_t>(p.entries.size());
        bindings.pBindings = p.entries.data();
        if (vkCreateDescriptorSetLayout(device, &bindings, nullptr, &p.bindings) != VK_SUCCESS) return false;
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &p.bindings;
        if (vkCreatePipelineLayout(device, &layout, nullptr, &p.layout) != VK_SUCCESS) return false;
        VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        shader.pCode = code.data();
        shader.codeSize = code.size() * sizeof(uint32_t);
        VkShaderModule module{};
        if (vkCreateShaderModule(device, &shader, nullptr, &module) != VK_SUCCESS) return false;
        VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipeline.layout = p.layout;
        pipeline.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipeline.stage.stage = stage;
        pipeline.stage.module = module;
        pipeline.stage.pName = "main";
        const auto result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &p.pipeline);
        vkDestroyShaderModule(device, module, nullptr);
        if (result != VK_SUCCESS) {
            Report("framegen", ("LSFG 4: pipeline failed at " + std::to_string(shape.id)).c_str());
            return false;
        }
    }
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
        while (program < std::size(programs) && lsfg4::kShapes[program].id != step.shader) ++program;
        if (program == std::size(programs)) return false;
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
    return true;
}

bool Lsfg4::State::allocate(VkDeviceSize bytes, uint32_t types, VkDeviceMemory& out) {
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        if (!(types & (1u << i)) || !(memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            continue;
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = bytes;
        allocation.memoryTypeIndex = i;
        return vkAllocateMemory(device, &allocation, nullptr, &out) == VK_SUCCESS;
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
        if (vkCreateImage(device, &image, nullptr, &i.image) != VK_SUCCESS) return false;
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, i.image, &req);
        i.offset = (size + req.alignment - 1) & ~(req.alignment - 1);
        size = i.offset + req.size;
        types &= req.memoryTypeBits;
    }
    if (!allocate(size, types, image_memory)) return false;
    for (auto& i : images) {
        if (vkBindImageMemory(device, i.image, image_memory, i.offset) != VK_SUCCESS) return false;
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = i.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format(i.spec.format);
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device, &view, nullptr, &i.view) != VK_SUCCESS) return false;
    }
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size = stride * 2;
    buffer.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(device, &buffer, nullptr, &constants) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, constants, &req);
    return allocate(req.size, req.memoryTypeBits, constants_memory) &&
           vkBindBufferMemory(device, constants, constants_memory, 0) == VK_SUCCESS;
}

void Lsfg4::State::initialize(VkCommandBuffer cmd) {
    std::vector<VkImageMemoryBarrier> barriers;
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
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute | transfer, 0,
                         0, nullptr, 0, nullptr, static_cast<uint32_t>(barriers.size()), barriers.data());
    const VkClearColorValue zero{};
    vkCmdClearColorImage(cmd, images.front().image, general, &zero, 1, &barriers.front().subresourceRange);
    Constants data{};
    data.inverse_scale = 1.0f / scale;
    vkCmdUpdateBuffer(cmd, constants, 0, sizeof(data), &data);
    data.time = 0.5f;
    vkCmdUpdateBuffer(cmd, constants, stride, sizeof(data), &data);
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT;
    vkCmdPipelineBarrier(cmd, transfer, compute, 0, 1, &ready, 0, nullptr, 0, nullptr);
}

// Only shaders 401 and 404 touch frames from the presentation pool. Give them
// one set per fenced output slot, plus a separate set for the first history read.
// All other sets are immutable, alternating with the two feature copies.
bool Lsfg4::State::makeDescriptors(uint32_t count) {
    std::map<VkDescriptorType, uint32_t> totals;
    std::vector<VkDescriptorSetLayout> layouts;
    for (auto& pass : passes) {
        const auto& p = programs[pass.program];
        const uint32_t copies = pass.external ? count + 1 : 2;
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
    if (vkCreateDescriptorPool(device, &pool_info, nullptr, &pool) != VK_SUCCESS) return false;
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
                           VkImageView current, VkImageView output, bool features_only) {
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
        const auto set = pass.external ? (features_only ? pass.sets.back() : pass.sets[slot])
                                       : pass.sets[parity];
        if (pass.external) writeSet(i, set, parity, previous, current, output);
        if (program.pipeline != bound) {
            bound = program.pipeline;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bound);
        }
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program.layout, 0, 1, &set, 0, nullptr);
        vkCmdDispatch(cmd, step.groups[0], step.groups[1], 1);
    }
    parity ^= 1u;
}

Lsfg4::Lsfg4() = default;
Lsfg4::~Lsfg4() = default;
void Lsfg4::Destroy() { state_.reset(); }

bool Lsfg4::Create(VkPhysicalDevice physical, VkDevice device, VkExtent2D extent, uint32_t slots,
                   const Lsfg4Resources& resources) {
    Destroy();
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
    if (!state->makePrograms(resources)) {
        Report("framegen", "LSFG 4: shader setup failed");
        return false;
    }
    if (!state->makeImages() || !state->makeDescriptors(slots)) {
        Report("framegen", "LSFG 4: GPU resource allocation failed");
        return false;
    }
    state_ = std::move(state);
    return true;
}

void Lsfg4::Record(VkCommandBuffer cmd, uint32_t slot, VkImageView previous,
                   VkImageView current, VkImageView output) {
    if (state_->first) {
        // The shared presenter's first frame only seeds history. On the first
        // generated frame compute both feature sets, with separate descriptors.
        state_->initialize(cmd);
        state_->dispatch(cmd, slot, previous, previous, output, true);
        state_->first = false;
    }
    state_->dispatch(cmd, slot, previous, current, output, false);
}

} // namespace Eden
