// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "resources.h"
#include <memory>
#include <vulkan/vulkan.h>

namespace Eden {

// Start after volk has loaded the logical device. Only the renderer polls the
// builder. The scheduler sees the finished state until Finish() and Destroy().
class Lsfg4 {
public:
    Lsfg4();
    ~Lsfg4();
    bool Start(VkPhysicalDevice physical, VkDevice device, VkExtent2D extent, uint32_t slots,
               std::shared_ptr<const Lsfg4Resources> resources);
    void Destroy();
    bool Poll();
    bool Ready() const { return state_ != nullptr; }
    void ResetHistory();
    void Record(VkCommandBuffer cmd, uint32_t slot, VkImageView previous,
                VkImageView current, VkImageView output, VkImageView raw_current);

private:
    struct State;
    struct Builder;
    std::unique_ptr<Builder> builder_;
    std::unique_ptr<State> state_;
};

} // namespace Eden
