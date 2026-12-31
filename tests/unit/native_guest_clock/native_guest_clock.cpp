// SPDX-License-Identifier: GPL-2.0-or-later
// Fast-forward for native code: a game that reads the counter of the host by itself must see the
// guest time run at the chosen speed, and never go back, on any thread, while the speed changes.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "core/native_guest_clock.h"

#if defined(__aarch64__)
#include <oaknut/code_block.hpp>
#include <oaknut/oaknut.hpp>

#include "nxemu-cpu/nce/guest_clock.h"
#endif

namespace {

using Core::Timing::NativeGuestClockSource;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

void TestSpeed(uint64_t frequency) {
    constexpr uint64_t second = Common::WallClock::CNTFRQ;
    uint64_t counter = frequency * 86'400; // a host that has been on for a day
    uint64_t guest = second * 86'400;
    NativeGuestClockSource clock;
    clock.Reset(frequency);
    const auto read = [&] { return counter; };
    const auto near = [&](uint64_t expected) {
        const uint64_t now = clock.Now(read);
        return now + 2 >= expected && now <= expected + 2;
    };
    Require(near(guest), "The normal speed must give the counter of the host at the rate of the guest");
    for (const uint32_t percent : {400u, 100u, 150u, 300u, 100u}) {
        clock.SetSpeed(percent, read, [] {}, [&] { return guest; });
        Require(near(guest), "A new speed must not change the elapsed time");
        counter += frequency * 3600;
        guest += second * 3600 * percent / 100;
        Require(near(guest), "The time must run at the new speed");
    }
    clock.Shift(-static_cast<int64_t>(second));
    Require(near(guest - second), "A loaded state must be able to move the time back");
    clock.SetSpeed(200, read, [] {}, [] { return 0; });
    Require(near(guest - second), "A late clock elsewhere must not take the time back");
}

// read(clock) runs on many threads while the speed changes.
template <typename Read, typename Counter>
void TestThreads(NativeGuestClockSource& clock, Counter&& counter, Read&& read, const char* what) {
    std::atomic<uint64_t> latest{};
    std::atomic<uint64_t> reads{};
    std::atomic<bool> stop{};
    std::atomic<bool> went_back{};
    std::vector<std::thread> readers;
    for (int i = 0; i < 4; ++i) {
        readers.emplace_back([&] {
            uint64_t count = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                uint64_t seen = latest.load();
                const uint64_t now = read();
                if (now < seen) went_back = true;
                while (seen < now && !latest.compare_exchange_weak(seen, now)) {}
                ++count;
            }
            reads += count;
        });
    }
    constexpr uint32_t speeds[] = {200, 100, 400, 150, 100, 300};
    const std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now() + std::chrono::seconds{1};
    size_t changes = 0;
    for (; std::chrono::steady_clock::now() < end; ++changes) {
        clock.SetSpeed(speeds[changes % std::size(speeds)], counter, [] {}, [] { return 0; });
        std::this_thread::sleep_for(std::chrono::microseconds{20});
    }
    stop = true;
    for (std::thread& reader : readers) reader.join();
    std::printf("%s: %llu reads, %zu changes of speed\n", what, static_cast<unsigned long long>(reads.load()), changes);
    Require(!went_back, "The time went back while the speed changed");
}

#if defined(__aarch64__)
uint64_t HostCounter() {
    uint64_t counter;
    asm volatile("dsb ish\n\tmrs %0, cntvct_el0\n\tdsb ish" : "=r"(counter));
    return counter;
}

// The code that games run, for every register that can take the result
void TestGuestCode() {
    uint64_t frequency;
    asm("mrs %0, cntfrq_el0" : "=r"(frequency));
    NativeGuestClockSource clock;
    clock.Reset(frequency);

    using namespace oaknut::util;
    oaknut::CodeBlock memory{65536};
    oaknut::CodeGenerator code{memory.ptr()};
    memory.unprotect();
    uint64_t (*read[29])(uint64_t* registers){};
    for (int reg = 0; reg < 29; ++reg) {
        if (reg == 18) continue; // reserved by some systems
        read[reg] = code.xptr<uint64_t (*)(uint64_t*)>();
        // Known values in every register and in the flags, and what is left of them after the read
        for (int i = 19; i < 31; i += 2) code.STP(oaknut::XReg{i}, oaknut::XReg{i == 29 ? 30 : i + 1}, SP, PRE_INDEXED, -16);
        code.STP(X0, XZR, SP, PRE_INDEXED, -16);
        code.MOV(X1, 0xA0000000);
        code.MSR(oaknut::SystemReg::NZCV, X1);
        for (int i = 0; i < 31; ++i)
            if (i != 18) code.MOV(oaknut::XReg{i}, 0x1000 + i);
        EmitGuestClockRead(code, oaknut::XReg{reg}, [&](oaknut::XReg into) { code.MOV(into, reinterpret_cast<uint64_t>(&clock.State())); });
        code.STP(X0, X1, SP, PRE_INDEXED, -16);
        code.LDR(X0, SP, 16);
        for (int i = 2; i < 31; ++i)
            if (i != 18) code.STR(oaknut::XReg{i}, X0, i * 8);
        code.MRS(X2, oaknut::SystemReg::NZCV);
        code.STR(X2, X0, 31 * 8);
        code.LDP(X2, X3, SP, POST_INDEXED, 16);
        code.STP(X2, X3, X0);
        code.ADD(SP, SP, 16);
        code.LDR(X0, X0, reg * 8);
        for (int i = 29; i >= 19; i -= 2) code.LDP(oaknut::XReg{i}, oaknut::XReg{i == 29 ? 30 : i + 1}, SP, POST_INDEXED, 16);
        code.RET();
    }
    memory.protect();
    memory.invalidate_all();

    for (const uint32_t percent : {100u, 400u, 150u}) {
        clock.SetSpeed(percent, HostCounter, [] {}, [] { return 0; });
        for (int reg = 0; reg < 29; ++reg) {
            if (reg == 18) continue;
            uint64_t registers[32]{};
            const uint64_t before = clock.Now(HostCounter);
            const uint64_t now = read[reg](registers);
            Require(before <= now && now <= clock.Now(HostCounter), "The game and the services must read the same time");
            for (int i = 0; i < 31; ++i)
                Require(i == reg || i == 18 || registers[i] == 0x1000u + i, "The read must keep the other registers");
            Require((registers[31] & 0xF0000000) == 0xA0000000, "The read must keep the flags");
        }
    }
    TestThreads(clock, HostCounter, [&] { uint64_t registers[32]; return read[9](registers); }, "code of the game");
    TestThreads(clock, HostCounter, [&] { uint64_t registers[32]; thread_local bool game; return (game = !game) ? read[3](registers) : clock.Now(HostCounter); }, "game and services");
}
#endif

} // namespace

int main() {
    for (const uint64_t frequency : {19'200'000ull, 24'000'000ull, 54'000'000ull, 1'000'000'000ull}) {
        TestSpeed(frequency);
    }
    NativeGuestClockSource clock;
    clock.Reset(1'000'000'000);
    const auto counter = [] { return static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds{1}); };
    TestThreads(clock, counter, [&] { return clock.Now(counter); }, "services");
#if defined(__aarch64__)
    TestGuestCode();
#endif
    std::puts("native guest clock: OK");
    return 0;
}
