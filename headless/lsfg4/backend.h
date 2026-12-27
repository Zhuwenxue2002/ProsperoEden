// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "resources.h"
#include <memory>
#include <vulkan/vulkan.h>

namespace Eden {

// Called from the fixed 2x presenter after volk has loaded the logical device.
// Input views are sampled, the output is a storage view in GENERAL.
class Lsfg4 {
public:
    Lsfg4();
    ~Lsfg4();
    bool Create(VkPhysicalDevice physical, VkDevice device, VkExtent2D extent, uint32_t slots,
                const Lsfg4Resources& resources);
    void Destroy();
    bool Ready() const { return state_ != nullptr; }
    void Record(VkCommandBuffer cmd, uint32_t slot, VkImageView previous,
                VkImageView current, VkImageView output);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace Eden
