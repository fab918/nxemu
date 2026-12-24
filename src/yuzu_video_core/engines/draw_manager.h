// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include "yuzu_common/common_types.h"
#include "yuzu_video_core/engines/maxwell_3d.h"

#include <vector>

namespace Tegra::Engines {

/// Decode side: turns the methods that draw and clear into complete commands
class DrawManager {
public:
    explicit DrawManager(Maxwell3D& maxwell3d);

    void ProcessMethodCall(u32 method, u32 argument);

    void Clear(u32 layer_count);

    /// Draws the instances counted since the first one. Call it before something they must not
    /// see, and at the end of a macro.
    void DrawDeferred();

private:
    using PrimitiveTopology = Maxwell3D::Regs::PrimitiveTopology;
    enum class DrawMode : u32 { General = 0, Instance, InlineIndex };

    void DrawBegin();
    void DrawEnd(u32 instance_count = 1, bool force_draw = false);
    void DrawIndexSmall(u32 argument);
    void DrawArrayInstanced(PrimitiveTopology topology, u32 first, u32 count, bool subsequent);
    void DrawIndexed(PrimitiveTopology draw_topology, u32 first, u32 count, u32 instance_count);

    /// The topology of a draw, which a register can replace
    PrimitiveTopology Topology(PrimitiveTopology draw_topology) const;

    Maxwell3D& maxwell3d;
    PrimitiveTopology topology{};
    DrawMode draw_mode{};
    bool draw_indexed{};
    u32 instance_count{};
    std::vector<u32> inline_indices;
};
} // namespace Tegra::Engines
