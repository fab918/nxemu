// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>

#include "yuzu_common/alignment.h"
#include "yuzu_common/common_types.h"
#include "yuzu_common/range_sets.h"
#include "yuzu_common/range_sets.inc"
#include "yuzu_video_core/gpu_write_history.h"

namespace VideoCommon {

/// Small downloads the CPU must not read before they are published, even when readback waits
/// are skipped: games read a readback as soon as its fence signals. Their pages fault on CPU
/// reads, and the fault waits only for the bytes listed here.
/// Add, Remove and Overlaps run under the owner's mutex; Any is lock-free.
class StrictDownloadSet {
public:
    using PageBits = AtomicPageBits<34, 12>;

    void Add(DAddr addr, u64 size) {
        ranges.Add(addr, size);
        pages.Set(addr, size);
    }

    void Remove(DAddr addr, u64 size) {
        ranges.Subtract(addr, size);
        // Clear the pages between the downloads still in flight, which keep theirs. Readers
        // test the pages without a lock, so a kept page is never cleared, even briefly.
        const DAddr end = Common::AlignUp(addr + size, PageBits::PAGE_SIZE);
        DAddr cursor = Common::AlignDown(addr, PageBits::PAGE_SIZE);
        ranges.ForEachInRange(cursor, end - cursor, [&](DAddr begin, DAddr last, s32) {
            const DAddr kept = Common::AlignDown(begin, PageBits::PAGE_SIZE);
            if (kept > cursor) {
                pages.Clear(cursor, kept - cursor);
            }
            cursor = std::max(cursor, Common::AlignUp(last, PageBits::PAGE_SIZE));
        });
        if (cursor < end) {
            pages.Clear(cursor, end - cursor);
        }
    }

    [[nodiscard]] bool Overlaps(DAddr addr, u64 size) const {
        bool hit = false;
        ranges.ForEachInRange(addr, size, [&](DAddr, DAddr, s32) { hit = true; });
        return hit;
    }

    [[nodiscard]] bool Any(DAddr addr, u64 size) const noexcept {
        return pages.Any(addr, size);
    }

private:
    Common::OverlapRangeSet<DAddr> ranges;
    PageBits pages;
};

} // namespace VideoCommon
