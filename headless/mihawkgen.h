// ProsperoEden - MihawkGen neural frame generation wrapper.
// Adapts PS5_MihawkGen's C API (framegen.h) to Eden's Vulkan present path.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifdef HAS_MIHAWKGEN

#include "lsfg4/backend.h"
#include "lsfg4/pacing.h"
#include <cstddef>
#include <cstdint>
#include <vector>
#include <vulkan/vulkan.h>

struct fg_context;

namespace Eden {

class MihawkGen {
public:
    struct Config {
        PFN_vkGetInstanceProcAddr gipa;
        VkInstance instance;
        VkDevice device;
        VkPhysicalDevice physical_device;
        uint32_t width;
        uint32_t height;
        uint32_t slots;
        VkFormat output_format;
        uint32_t graphics_family;
        bool timing;
        std::shared_ptr<const Lsfg4Resources> lsfg4;
    };

    MihawkGen();
    ~MihawkGen();

    MihawkGen(const MihawkGen&) = delete;
    MihawkGen& operator=(const MihawkGen&) = delete;

    bool Create(const Config& config);
    bool LoadWeights(const void* blob, size_t size);
    bool LoadWeightsFromFile(const char* path);
    void Destroy();

    bool ShouldCapture(Display::CompositeStamp stamp);
    void TraceLsfg4(bool storage, bool room, bool presented) {
        pacer_.TraceFrame(storage, room, presented);
    }

    // Captured by value when queueing work. Only the private history survives presentation.
    struct Picture {
        VkImage image;
        VkImageView view;
    };
    struct Work {
        VkExtent2D extent;
        Picture history;
        Picture current;
        VkImageView raw_current;
        Picture output; // Empty on the first frame, which only seeds history.
        VkRect2D overlay; // Restore the launcher's own text from the real frame.
        uint32_t slot;
    };
    void RecordFrame(VkCommandBuffer cmd, const Work& work);

private:
    void InitTiming(const Config& config);
    void BeginTiming(VkCommandBuffer cmd, uint32_t slot);
    struct Timing {
        VkDevice device{};
        VkQueryPool pool{};
        uint64_t mask{};
        double period_ns{};
        uint32_t used_slots{};
        uint32_t samples{};
        double generate_ms{}, copy_ms{}, peak_ms{};
    } timing_;

    Lsfg4 lsfg4_;
    Lsfg4Pacer pacer_;
    fg_context* ctx_ = nullptr;
    bool network_loaded_ = false;
    std::vector<uint8_t> weights_data_;
};

} // namespace Eden

#endif // HAS_MIHAWKGEN
