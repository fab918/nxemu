// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <limits>
#include <span>

#include "yuzu_video_core/ir/buffer_access.h"

namespace VideoCommon {

using IR::BufferCopy;

// MemoryTracker splits contiguous spans at 4 MiB boundaries. Merge only
// within a single buffer pair, preserving staging padding and GPU-owned holes.
inline bool ExtendCopy(BufferCopy& last, const BufferCopy& next) {
    if (last.size == 0 || next.size == 0 || next.src_offset < last.src_offset ||
        next.dst_offset < last.dst_offset || next.src_offset - last.src_offset != last.size ||
        next.dst_offset - last.dst_offset != last.size ||
        next.size > std::numeric_limits<size_t>::max() - last.size) {
        return false;
    }
    last.size += next.size;
    return true;
}

template <class Copies>
void AppendCopy(Copies& copies, const BufferCopy& copy, uint64_t& largest) {
    if (copies.empty() || !ExtendCopy(copies.back(), copy)) {
        copies.push_back(copy);
    }
    largest = std::max<uint64_t>(largest, copies.back().size);
}

// Preserve order and per-range bookkeeping. Send non-contiguous regions from
// one source to the same staging allocation together, up to Vulkan's inline
// region capacity. Flush before changing destination or recording a barrier.
template <class Id>
class ReadbackBatch {
public:
    template <class Emit>
    void Add(Id id, const BufferCopy& copy, const Emit& emit) {
        if (count && (id != source || count == regions.size())) {
            Flush(emit);
        }
        source = id;
        regions[count++] = copy;
    }

    template <class Emit>
    void Flush(const Emit& emit) {
        if (count) {
            emit(source, std::span<const BufferCopy>{regions.data(), count});
            count = 0;
        }
    }

private:
    std::array<BufferCopy, 8> regions;
    Id source{};
    size_t count{};
};

} // namespace VideoCommon
