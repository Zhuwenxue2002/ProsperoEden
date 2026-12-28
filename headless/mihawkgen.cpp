// ProsperoEden - MihawkGen neural frame generation wrapper.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#ifdef HAS_MIHAWKGEN

#include "mihawkgen.h"
#include "framegen.h"
#include "diagnostics.h"
#include "dev_vulkan.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace Eden {

MihawkGen::MihawkGen() = default;

MihawkGen::~MihawkGen() {
    Destroy();
}

bool MihawkGen::Create(const Config& config) {
    Destroy();

    Eden::Report("framegen",
                 (std::string(config.lsfg4 ? "LSFG 4 Create: " : "MihawkGen Create: ") +
                  std::to_string(config.width) + "x" +
                  std::to_string(config.height) + " slots=" +
                  std::to_string(config.slots)).c_str());

    if (!config.gipa) {
        Eden::Report("framegen", "Fixed 2x: null gipa in config");
        return false;
    }
    Eden::Report("framegen", "Fixed 2x: initializing volk");
    volkInitializeCustom(config.gipa);
    volkLoadInstance(config.instance);
    volkLoadDevice(config.device);
    Eden::Report("framegen", "Fixed 2x: volk ready");

    if (config.lsfg4) {
        if (!lsfg4_.Start(config.physical_device, config.device, {config.width, config.height},
                           config.slots, config.lsfg4))
            return false;
        if (config.timing || DevVulkan::gpu_time)
            InitTiming(config);
        return true;
    }

    fg_create_info info{};
    info.device = config.device;
    info.physical_device = config.physical_device;
    info.width = config.width;
    info.height = config.height;
    info.slots = config.slots;
    info.output_format = config.output_format;

    char error[256] = {};
    Eden::Report("framegen", "MihawkGen: calling fg_context_create");
    VkResult result = fg_context_create(&info, &ctx_, error, sizeof(error));
    if (result != VK_SUCCESS) {
        Eden::Report("framegen",
                     ("MihawkGen: fg_context_create failed: " + std::string(error)).c_str());
        ctx_ = nullptr;
        return false;
    }
    if (config.timing || DevVulkan::gpu_time)
        InitTiming(config);
    Eden::Report("framegen", "MihawkGen: context created OK");
    return true;
}

bool MihawkGen::LoadWeights(const void* blob, size_t size) {
    if (!ctx_) {
        return false;
    }
    char error[256] = {};
    Eden::Report("framegen",
                 ("MihawkGen: loading " + std::to_string(size) + " bytes of weights").c_str());
    VkResult result = fg_context_load_network(ctx_, blob, size, error, sizeof(error));
    if (result != VK_SUCCESS) {
        Eden::Report("framegen",
                     ("MihawkGen: load_network failed: " + std::string(error)).c_str());
        network_loaded_ = false;
        return false;
    }
    Eden::Report("framegen", "MihawkGen: weights loaded OK");
    network_loaded_ = true;
    return true;
}

bool MihawkGen::LoadWeightsFromFile(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        Eden::Report("framegen",
                     ("MihawkGen: cannot open weights: " + std::string(path)).c_str());
        return false;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0) {
        fclose(f);
        return false;
    }
    weights_data_.resize(static_cast<size_t>(len));
    size_t read = fread(weights_data_.data(), 1, weights_data_.size(), f);
    fclose(f);
    if (read != weights_data_.size()) {
        weights_data_.clear();
        return false;
    }
    bool ok = LoadWeights(weights_data_.data(), weights_data_.size());
    if (!ok) {
        weights_data_.clear();
    }
    return ok;
}

void MihawkGen::Destroy() {
    if (timing_.pool)
        vkDestroyQueryPool(timing_.device, timing_.pool, nullptr);
    timing_ = {};
    lsfg4_.Destroy();
    pacer_ = {};
    if (ctx_) {
        fg_context_destroy(ctx_);
        ctx_ = nullptr;
    }
    network_loaded_ = false;
    weights_data_.clear();
}

bool MihawkGen::ShouldCapture(Display::CompositeStamp stamp) {
    if (ctx_) return network_loaded_;
    return lsfg4_.Poll() && pacer_.Capture(stamp);
}

// Three timestamps per output slot. GetRenderFrame already waited for its present fence,
// so the previous sample can be collected without waiting for a submission on the CPU.
static constexpr uint32_t kStamps = 3;

void MihawkGen::InitTiming(const Config& config) {
    if (!vkCmdWriteTimestamp || !vkCmdResetQueryPool || !vkGetQueryPoolResults ||
        !vkCreateQueryPool || !vkDestroyQueryPool) {
        Eden::Report("framegen", "Fixed 2x: GPU queries unavailable");
        return;
    }
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(config.physical_device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(config.physical_device, &count, families.data());
    const uint32_t bits = config.graphics_family < count
        ? families[config.graphics_family].timestampValidBits : 0;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(config.physical_device, &props);
    if (!bits || props.limits.timestampPeriod <= 0) {
        Eden::Report("framegen", "MihawkGen: GPU timestamps unavailable");
        return;
    }
    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = config.slots * kStamps;
    VkQueryPool pool{};
    if (vkCreateQueryPool(config.device, &info, nullptr, &pool) != VK_SUCCESS) {
        Eden::Report("framegen", "Fixed 2x: GPU timing disabled, query pool unavailable");
        return;
    }
    timing_.device = config.device;
    timing_.pool = pool;
    timing_.mask = UINT64_MAX >> (64 - bits);
    timing_.period_ns = props.limits.timestampPeriod;
}

void MihawkGen::BeginTiming(VkCommandBuffer cmd, uint32_t slot) {
    auto& stats = timing_;
    const uint32_t first = slot * kStamps;
    const uint32_t bit = 1u << slot; // MihawkGen allows at most eight slots.
    uint64_t stamps[kStamps]{};
    if ((stats.used_slots & bit) &&
        vkGetQueryPoolResults(stats.device, stats.pool, first, kStamps, sizeof(stamps), stamps,
                              sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const double ms = stats.period_ns / 1e6;
        const double generate = ((stamps[1] - stamps[0]) & stats.mask) * ms;
        const double copy = ((stamps[2] - stamps[1]) & stats.mask) * ms;
        stats.generate_ms += generate;
        stats.copy_ms += copy;
        if (generate + copy > stats.peak_ms)
            stats.peak_ms = generate + copy;
        if (++stats.samples == 120) {
            char line[192];
            std::snprintf(line, sizeof(line),
                          "%s GPU samples=%u generate_avg_ms=%.3f history_avg_ms=%.3f total_max_ms=%.3f",
                          lsfg4_.Ready() ? "LSFG 4" : "MihawkGen", stats.samples,
                          stats.generate_ms / stats.samples, stats.copy_ms / stats.samples,
                          stats.peak_ms);
            Eden::Report("framegen", line);
            stats.samples = 0;
            stats.generate_ms = stats.copy_ms = stats.peak_ms = 0;
        }
    }
    stats.used_slots |= bit;
    vkCmdResetQueryPool(cmd, stats.pool, first, kStamps);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, stats.pool, first);
}

static void RecordBarrier(VkCommandBuffer cmd, VkImage image,
                          VkAccessFlags src_access, VkAccessFlags dst_access,
                          VkImageLayout old_layout, VkImageLayout new_layout,
                          VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.oldLayout = old_layout;
    b.newLayout = new_layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void MihawkGen::RecordFrame(VkCommandBuffer cmd, const Work& work) {
    constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
    constexpr auto color = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto general = VK_IMAGE_LAYOUT_GENERAL;
    constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    constexpr auto dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    const bool generate = work.output.image != VK_NULL_HANDLE;
    constexpr VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

    // Queued in order with all feature dispatches. A new history sample
    // invalidates both copies of the prior sequence, without reallocating.
    if (!generate && lsfg4_.Ready()) lsfg4_.ResetHistory();

    // WindowAdaptPass stores the real frame in GENERAL. Preserve it for both readers.
    RecordBarrier(cmd, work.current.image, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  generate ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_TRANSFER_READ_BIT,
                  general, generate ? sampled : src, color, generate ? compute : transfer);
    if (generate) {
        RecordBarrier(cmd, work.output.image, 0, VK_ACCESS_SHADER_WRITE_BIT,
                      VK_IMAGE_LAYOUT_UNDEFINED, general, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, compute);
        if (timing_.pool)
            BeginTiming(cmd, work.slot);
        if (lsfg4_.Ready()) {
            lsfg4_.Record(cmd, work.slot, work.history.view, work.current.view, work.output.view,
                          work.raw_current);
        } else {
            fg_frame_pair pair{};
            pair.prev_color = work.history.view;
            pair.next_color = work.current.view;
            pair.t = 0.5f;
            fg_record_generate(ctx_, cmd, work.slot, FG_METHOD_NEURAL, &pair, work.output.view);
        }
        if (timing_.pool)
            vkCmdWriteTimestamp(cmd, compute, timing_.pool, work.slot * kStamps + 1);

        RecordBarrier(cmd, work.current.image, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                      sampled, src, compute, transfer);
        // Both images support transfers. Restore only PE's known text rectangle;
        // the emulator has no separate guest HUD or depth layer.
        const auto& box = work.overlay;
        if (box.extent.width && box.extent.height) {
            RecordBarrier(cmd, work.output.image, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                          general, dst, compute, transfer);
            const VkOffset3D offset{box.offset.x, box.offset.y, 0};
            const VkImageCopy region{layer, offset, layer, offset, {box.extent.width, box.extent.height, 1}};
            vkCmdCopyImage(cmd, work.current.image, src, work.output.image, dst, 1, &region);
            RecordBarrier(cmd, work.output.image, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT, dst, general, compute | transfer, transfer);
        } else {
            RecordBarrier(cmd, work.output.image, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                          general, general, compute, transfer);
        }
    }

    // The same queue reads history before replacing it. Never retain a presented pool slot.
    RecordBarrier(cmd, work.history.image, generate ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT, generate ? sampled : VK_IMAGE_LAYOUT_UNDEFINED,
                  dst, generate ? compute : (compute | transfer), transfer);
    const VkImageCopy copy{layer, {}, layer, {}, {work.extent.width, work.extent.height, 1}};
    vkCmdCopyImage(cmd, work.current.image, src, work.history.image, dst, 1, &copy);
    RecordBarrier(cmd, work.history.image, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                  dst, sampled, transfer, compute);
    RecordBarrier(cmd, work.current.image, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                  src, general, transfer, transfer);
    if (generate && timing_.pool)
        vkCmdWriteTimestamp(cmd, transfer, timing_.pool, work.slot * kStamps + 2);
}

} // namespace Eden

#endif // HAS_MIHAWKGEN
