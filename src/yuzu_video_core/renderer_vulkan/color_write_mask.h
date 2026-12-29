// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "yuzu_video_core/engines/maxwell_3d.h"

namespace Vulkan {

using ColorRegisters = Tegra::Engines::Maxwell3D::Regs;

// Maxwell places the four channel enables in bits 0, 4, 8 and 12.
// Ignore reserved bits, including the other bits of each nibble.
constexpr uint32_t ChannelBits = 0x1111;

inline uint32_t ColorWriteTargets(
    const std::array<ColorRegisters::ColorMask, ColorRegisters::NumRenderTargets>& masks,
    bool common) noexcept {
    static_assert(ColorRegisters::NumRenderTargets == 8);
    if (common) {
        return (masks[0].raw & ChannelBits) ? 0xffU : 0U;
    }
    uint32_t targets = 0;
    for (size_t i = 0; i < masks.size(); ++i) {
        targets |= static_cast<uint32_t>((masks[i].raw & ChannelBits) != 0) << i;
    }
    return targets;
}

constexpr uint32_t ColorComponents(uint32_t raw) noexcept {
    return (raw & 1U) | ((raw >> 3) & 2U) | ((raw >> 6) & 4U) | ((raw >> 9) & 8U);
}

} // namespace Vulkan
