// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

#include "common/uint128.h"
#include "core/wall_clock.h"
#include "nxemu-module-spec/cpu.h"

namespace Core::Timing {

// Writes the clock that native code reads (see nce/guest_clock.h for its side), and reads it the same
// way for the services, as a game compares their ticks with its own.
class NativeGuestClockSource {
public:
    const NativeGuestClock& State() const {
        return state;
    }

    // counter_frequency: of the host, in Hz
    void Reset(uint64_t counter_frequency_) {
        std::scoped_lock lock{writer};
        counter_frequency = counter_frequency_;
        Begin();
        Store(0, 0, 100);
        End();
    }

    // read_counter: the counter of the host now. change: applies the speed to the other clocks of
    // the guest, then guest_ticks: their time now, in ticks.
    template <typename Counter, typename Change, typename Ticks>
    void SetSpeed(uint32_t percent, Counter&& read_counter, Change&& change, Ticks&& guest_ticks) {
        std::scoped_lock lock{writer};
        Begin();
        // No thread keeps a later time than this one: they start again from here on.
        const uint64_t last = At(read_counter());
        change();
        uint64_t host, guest;
        int tries = 8;
        do { // A preemption between the two would set the clocks apart.
            host = read_counter();
            guest = guest_ticks();
        } while (read_counter() - host > counter_frequency / 100'000 && --tries > 0);
        Store(host, std::max(last, guest), percent);
        End();
    }

    // Moves the time, also back. Only while the game is stopped.
    void Shift(int64_t ticks) {
        std::scoped_lock lock{writer};
        Begin();
        state.guest_anchor.fetch_add(static_cast<uint64_t>(ticks), std::memory_order_relaxed);
        End();
    }

    template <typename Counter>
    uint64_t Now(Counter&& read_counter) const {
        while (true) {
            const uint32_t version = state.sequence.load(std::memory_order_acquire);
            if (version & 1) [[unlikely]] {
                std::this_thread::yield();
                continue;
            }
            const uint64_t ticks = At(read_counter());
            std::atomic_thread_fence(std::memory_order_acquire);
            if (state.sequence.load(std::memory_order_relaxed) == version) [[likely]] {
                return ticks;
            }
        }
    }

private:
    void Begin() {
        state.sequence.fetch_add(1, std::memory_order_acq_rel);
        std::atomic_thread_fence(std::memory_order_seq_cst);
    }

    void End() {
        state.sequence.fetch_add(1, std::memory_order_release);
    }

    void Store(uint64_t host, uint64_t guest, uint32_t percent) {
        const uint64_t numerator = Common::WallClock::CNTFRQ * percent;
        const uint64_t denominator = counter_frequency * 100;
        uint64_t remainder = numerator % denominator;
        uint64_t low = 0;
        for (int bit = 0; bit < 64; ++bit) {
            remainder <<= 1;
            low = low << 1 | (remainder >= denominator ? 1 : 0);
            if (remainder >= denominator) remainder -= denominator;
        }
        state.host_anchor.store(host, std::memory_order_relaxed);
        state.guest_anchor.store(guest, std::memory_order_relaxed);
        state.factor_low.store(low, std::memory_order_relaxed);
        state.factor_high.store(numerator / denominator, std::memory_order_relaxed);
    }

    uint64_t At(uint64_t counter) const {
        const uint64_t anchor = state.host_anchor.load(std::memory_order_relaxed);
        const uint64_t elapsed = counter > anchor ? counter - anchor : 0;
        return state.guest_anchor.load(std::memory_order_relaxed) +
               elapsed * state.factor_high.load(std::memory_order_relaxed) +
               Common::Multiply64Into128(elapsed, state.factor_low.load(std::memory_order_relaxed))[1];
    }

    NativeGuestClock state;
    uint64_t counter_frequency{Common::WallClock::CNTFRQ};
    std::mutex writer;
};

} // namespace Core::Timing
