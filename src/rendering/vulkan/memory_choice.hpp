// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <span>
#include <vulkan/vulkan_core.h>

namespace gravastar::rendering::vulkan::detail {
// The memory type for a mapped buffer, or UINT32_MAX if none is host-visible.
// `allowed` is VkMemoryRequirements::memoryTypeBits. Coherent memory is
// preferred. For buffers the CPU reads back, cached memory comes first: some
// drivers (NVIDIA among them) list an uncached type earlier, and every CPU read
// from it crosses the bus, many times slower than a normal copy.
inline std::uint32_t mapped_memory_type(std::span<const VkMemoryType> types, std::uint32_t allowed,
                                        bool read_back) {
    std::uint32_t chosen = UINT32_MAX;
    int best = -1;
    for (std::uint32_t i = 0; i < types.size() && i < 32; ++i) {
        const auto flags = types[i].propertyFlags;
        if (!(allowed & (1U << i)) || !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
            continue;
        const int score = (read_back && (flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ? 2 : 0) +
                          (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT ? 1 : 0);
        if (score > best) { // on a tie the driver's own order decides
            best = score;
            chosen = i;
        }
    }
    return chosen;
}
} // namespace gravastar::rendering::vulkan::detail
