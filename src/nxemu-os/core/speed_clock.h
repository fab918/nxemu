// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>
#include "core/wall_clock.h"

namespace Core::Timing {

// The host clock, running faster than real time when the player fast-forwards. A new speed only
// applies from the moment it is set: the time already elapsed never changes, so the clock neither
// jumps nor goes back. Everything the guest can measure must come from here, or some of its timers
// would keep the old speed.
class SpeedClock final : public Common::WallClock {
public:
    static constexpr uint32_t NormalSpeed = 100;

    explicit SpeedClock(const Common::WallClock& host_) : host{host_} {}

    uint32_t Speed() const {
        return static_cast<uint32_t>(speed.load(std::memory_order_relaxed));
    }

    // In percent of real time
    void SetSpeed(uint32_t percent) {
        std::scoped_lock lock{writer};
        if (percent == 0 || percent == Speed()) return;
        sequence.fetch_add(1, std::memory_order_acq_rel);
        // Pairs with the fence of the readers: one that sees a new field also sees the odd sequence.
        std::atomic_thread_fence(std::memory_order_release);
        const uint64_t now = HostNow();
        const uint64_t elapsed = now - host_anchor.load(std::memory_order_relaxed);
        guest_anchor.store(guest_anchor.load(std::memory_order_relaxed) + Scale(elapsed, Speed()),
                           std::memory_order_relaxed);
        host_anchor.store(now, std::memory_order_relaxed);
        speed.store(percent, std::memory_order_relaxed);
        sequence.fetch_add(1, std::memory_order_release);
    }

    // Host time that a guest duration lasts at the current speed, rounded up
    int64_t ToHostNs(int64_t guest_ns) const {
        const int64_t percent = Speed();
        // In two parts, as a wait with no end would overflow
        return guest_ns / percent * NormalSpeed +
               (guest_ns % percent * NormalSpeed + percent - 1) / percent;
    }

    std::chrono::nanoseconds GetTimeNS() const override {
        return std::chrono::nanoseconds{Now()};
    }
    std::chrono::microseconds GetTimeUS() const override {
        return std::chrono::duration_cast<std::chrono::microseconds>(GetTimeNS());
    }
    std::chrono::milliseconds GetTimeMS() const override {
        return std::chrono::duration_cast<std::chrono::milliseconds>(GetTimeNS());
    }
    int64_t GetCNTPCT() const override {
        return static_cast<int64_t>(NSToCNTPCT(Now()));
    }
    int64_t GetGPUTick() const override {
        return static_cast<int64_t>(NSToGPUTick(Now()));
    }
    int64_t GetUptime() const override {
        return host.GetUptime();
    }
    bool IsNative() const override {
        return host.IsNative();
    }

private:
    uint64_t HostNow() const {
        return static_cast<uint64_t>(host.GetTimeNS().count());
    }

    static uint64_t Scale(uint64_t elapsed, uint64_t percent) {
        return percent == NormalSpeed ? elapsed : elapsed * percent / NormalSpeed;
    }

    uint64_t Now() const {
        while (true) {
            const uint64_t version = sequence.load(std::memory_order_acquire);
            if (version & 1) [[unlikely]] {
                std::this_thread::yield();
                continue;
            }
            const uint64_t from_host = host_anchor.load(std::memory_order_relaxed);
            const uint64_t from_guest = guest_anchor.load(std::memory_order_relaxed);
            const uint64_t percent = speed.load(std::memory_order_relaxed);
            // Read before the check: a time read after a change must use the new speed.
            const uint64_t now = HostNow();
            std::atomic_thread_fence(std::memory_order_acquire);
            if (sequence.load(std::memory_order_acquire) == version) [[likely]] {
                return from_guest + Scale(now - from_host, percent);
            }
        }
    }

    const Common::WallClock& host;
    std::mutex writer;
    std::atomic<uint64_t> sequence{};
    std::atomic<uint64_t> host_anchor{};
    std::atomic<uint64_t> guest_anchor{};
    std::atomic<uint64_t> speed{NormalSpeed};
};

} // namespace Core::Timing
