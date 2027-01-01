// SPDX-License-Identifier: GPL-3.0-or-later
// Which memory a mapped GPU buffer gets, on memory lists shaped like those
// drivers report. No Vulkan device is used.
#include "../src/rendering/vulkan/memory_choice.hpp"
#include <iostream>
#include <vector>

int main() {
    using gravastar::rendering::vulkan::detail::mapped_memory_type;
    constexpr VkMemoryPropertyFlags device = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                    coherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    bool pass = true;
    auto expect = [&](const char *name, std::vector<VkMemoryPropertyFlags> flags,
                      std::uint32_t allowed, std::uint32_t write, std::uint32_t read) {
        std::vector<VkMemoryType> types;
        for (const auto f : flags)
            types.push_back({f, 0});
        const auto w = mapped_memory_type(types, allowed, false),
                   r = mapped_memory_type(types, allowed, true);
        if (w != write || r != read) {
            std::cerr << name << ": write " << w << " read " << r << '\n';
            pass = false;
        }
    };
    const std::vector<VkMemoryPropertyFlags> discrete{
        0, device, visible | coherent, visible | coherent | cached, device | visible | coherent};
    expect("discrete GPU", discrete, ~0U, 2, 3);
    expect("cached type not allowed for the buffer", discrete, ~0U ^ 8U, 2, 2);
    expect("one type for everything", {device | visible | coherent | cached}, ~0U, 0, 0);
    expect("cached memory only without coherence", {visible | coherent, visible | cached}, ~0U, 0, 1);
    expect("nothing the CPU can see", {device, 0}, ~0U, UINT32_MAX, UINT32_MAX);
    std::cout << (pass ? "PASS" : "FAIL") << " memory choice\n";
    return pass ? 0 : 1;
}
