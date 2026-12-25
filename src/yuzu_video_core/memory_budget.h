// SPDX-FileCopyrightText: Copyright 2026 NXEmu Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>

#include "common/literals.h"
#include "yuzu_common/common_types.h"

namespace VideoCommon {

using namespace Common::Literals;

/// Levels of video memory use at which the caches free more and more. The buffer cache, the
/// texture cache and the pipelines built ahead of time all read them from here, so that they
/// agree on what "nearly full" means.
struct MemoryBudget {
    /// The least a cache keeps for itself, whatever the size of the device
    struct Floor {
        s64 expected;
        s64 critical;
    };

    /// Part of the budget the levels are taken from
    static constexpr s64 Target = 4_GiB;

    u64 minimum;   ///< Below this nothing is evicted
    u64 expected;  ///< From here, what was not used lately goes, written back if needed
    u64 critical;  ///< From here, even what is costly to load goes
    u64 emergency; ///< From here, nothing is kept for being costly to load

    [[nodiscard]] static constexpr MemoryBudget From(u64 device_memory, Floor floor) noexcept {
        const s64 budget = static_cast<s64>(device_memory);
        const s64 target = std::min(budget, Target);
        const s64 expected = std::min(budget - 6 * target / 10, budget - s64{1_GiB});
        const s64 critical = std::min(budget - Vacancy(budget), budget - s64{512_MiB});
        MemoryBudget levels{};
        levels.minimum = static_cast<u64>((budget - target) / 2);
        levels.expected = static_cast<u64>(std::max(expected, floor.expected));
        levels.critical = static_cast<u64>(std::max(critical, floor.critical));
        levels.emergency = std::max(levels.critical, static_cast<u64>(std::max<s64>(budget - s64{256_MiB}, 0)));
        return levels;
    }

    /// Work done ahead of time stops here, a little before the caches evict what is in use
    [[nodiscard]] static constexpr bool HoldsBackSpeculation(u64 usage, u64 device_memory) noexcept {
        if (device_memory == 0) {
            return false; // Unknown
        }
        const s64 budget = static_cast<s64>(device_memory);
        const s64 margin = std::min<s64>(budget / 16, 256_MiB);
        return static_cast<s64>(usage) >= budget - Vacancy(budget) - margin;
    }

private:
    [[nodiscard]] static constexpr s64 Vacancy(s64 budget) noexcept {
        return 2 * std::min(budget, Target) / 10;
    }
};

} // namespace VideoCommon
