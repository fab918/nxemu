// SPDX-FileCopyrightText: Copyright 2026 NXEmu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>

#include "yuzu_common/common_types.h"

namespace VideoCommon {

/// The submissions of a queue as growing ticks: the one that the next submission gets, and the last
/// one that the GPU is known to have finished. Ticks finish in order, so a finished tick means that
/// all the earlier ones are too. Hosts differ in how they learn what finished.
class GpuTicks {
public:
    /// The tick of the work recorded now
    [[nodiscard]] u64 CurrentTick() const noexcept {
        return current_tick.load(std::memory_order_acquire);
    }

    /// The last tick known to be finished. It may be late until the host refreshes it.
    [[nodiscard]] u64 KnownGpuTick() const noexcept {
        return gpu_tick.load(std::memory_order_acquire);
    }

    /// The same values, for ResourceLifetimeManager to read without a call
    [[nodiscard]] const std::atomic<u64>* CurrentTickPtr() const noexcept {
        return &current_tick;
    }
    [[nodiscard]] const std::atomic<u64>* KnownGpuTickPtr() const noexcept {
        return &gpu_tick;
    }

    /// True when the GPU finished the work of a tick
    [[nodiscard]] bool IsFree(u64 tick) const noexcept {
        return KnownGpuTick() >= tick;
    }

    /// Takes the current tick for a submission and moves to the next one
    [[nodiscard]] u64 NextTick() noexcept {
        return current_tick.fetch_add(1, std::memory_order_release);
    }

protected:
    GpuTicks() = default;
    ~GpuTicks() = default;

    std::atomic<u64> gpu_tick{0};
    std::atomic<u64> current_tick{1};
};

} // namespace VideoCommon
