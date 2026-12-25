// SPDX-FileCopyrightText: Copyright 2026 NXEmu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>

#include "yuzu_common/common_types.h"
#include "yuzu_shader_recompiler/vtg_as_compute.h"
#include "yuzu_video_core/ir/draw_blocks.h"

namespace VideoCommon {

/// Size of what the vertex and geometry stages write when they run as compute
struct VtgScratch {
    static constexpr u32 MAX_INVOCATIONS = 1U << 20;
    static constexpr u64 MAX_SIZE = 256ULL << 20;

    [[nodiscard]] bool Fits(u64 vertices, u64 primitives) const noexcept {
        return vertices <= MAX_INVOCATIONS && primitives <= MAX_INVOCATIONS &&
               (vertices * vertex_stride +
                primitives * (u64{vertices_per_primitive} * geometry_stride +
                              indices_per_primitive)) *
                       sizeof(u32) <=
                   MAX_SIZE;
    }

    /// The counts of an indirect draw are only known on the GPU. The buffers are sized for twice
    /// the largest draw seen with known counts or requested by earlier draws; a primitive uses at
    /// least one vertex.
    [[nodiscard]] u32 IndirectCapacity(u32 current, u64 largest) const noexcept {
        u32 capacity = static_cast<u32>(std::min<u64>(
            std::max<u64>(current, 2 * std::bit_ceil(largest)), MAX_INVOCATIONS));
        while (capacity > Shader::VTG_LOCAL_SIZE && !Fits(capacity, capacity)) {
            capacity /= 2;
        }
        return capacity;
    }

    u32 vertex_stride;
    u32 geometry_stride;
    u32 vertices_per_primitive;
    u32 indices_per_primitive;
};

using VtgDrawWords = std::array<u32, Shader::VtgDrawInfo::NUM_WORDS>;

struct VtgDraw {
    u32 vertex_count;
    u32 instance_count;
    u32 base_vertex;
    u32 base_instance;
    u32 first_index;
    /// Zero on a draw without indices
    u32 index_bytes;
    /// Bytes between the start of the bound index buffer and the one of the guest
    u32 index_misalignment;
};

/// Tells a stage running as compute what the draw is and where its vertex attributes are.
/// misalignments has, for each vertex stream, the bytes between the start of the bound buffer and
/// the one of the guest.
inline void DescribeVtgDraw(const IR::DrawBlocks& blocks, const VtgDraw& draw,
                            const std::array<u32, IR::VertexBuffersBlock::Count>& misalignments,
                            VtgDrawWords& words) {
    namespace DrawInfo = Shader::VtgDrawInfo;
    words[DrawInfo::VERTEX_COUNT] = draw.vertex_count;
    words[DrawInfo::INSTANCE_COUNT] = draw.instance_count;
    words[DrawInfo::BASE_VERTEX] = draw.base_vertex;
    words[DrawInfo::BASE_INSTANCE] = draw.base_instance;
    words[DrawInfo::INDEX_SIZE] = draw.index_bytes;
    words[DrawInfo::INDEX_OFFSET] = draw.index_misalignment + draw.first_index * draw.index_bytes;
    words[DrawInfo::INDEX_MASK] =
        draw.index_bytes == 1 ? 0xffU : (draw.index_bytes == 2 ? 0xffffU : 0xffffffffU);
    const IR::VertexInputBlock& input = *blocks.vertex_input;
    for (size_t index = 0; index < DrawInfo::NUM_ATTRIBUTES; ++index) {
        const IR::VertexInputBlock::Attribute& attribute = input.attributes[index];
        const u32 stream = attribute.buffer;
        u32* const attribute_words =
            &words[DrawInfo::ATTRIBUTES + index * DrawInfo::ATTRIBUTE_WORDS];
        attribute_words[DrawInfo::ATTRIBUTE_OFFSET] = misalignments[stream] + attribute.offset;
        attribute_words[DrawInfo::ATTRIBUTE_STRIDE] = blocks.vertex_buffers->buffers[stream].stride;
        attribute_words[DrawInfo::ATTRIBUTE_INSTANCED] = (input.instanced_mask >> stream) & 1;
        attribute_words[DrawInfo::ATTRIBUTE_DIVISOR] = input.divisors[stream];
    }
}

} // namespace VideoCommon
