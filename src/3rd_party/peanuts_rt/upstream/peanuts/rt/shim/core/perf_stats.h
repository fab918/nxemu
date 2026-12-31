// PNRT shim for Eden's core/perf_stats.h: the runtime 21 @perf.* source reads GetTotals(), which
// returns the host's frame counters (PnShim::ReadPerfTotals over pn_host_perf_totals; zero, so no
// @perf values, on a host that does not define it).
#pragma once

#include <chrono>

#include "common/common_types.h"
#include "pnrt_services.h"

namespace Core {

class PerfStats {
public:
    using Clock = std::chrono::steady_clock;
    struct Totals {
        u64 game_frames{};
        u64 system_frames{};
        Clock::duration frametime{};
    };
    [[nodiscard]] Totals GetTotals() const {
        const auto t = PnShim::ReadPerfTotals();
        return {t.game_frames, t.system_frames, std::chrono::nanoseconds{t.frametime_ns}};
    }
};

} // namespace Core
