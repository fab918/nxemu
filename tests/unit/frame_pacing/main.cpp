// SPDX-License-Identifier: GPL-2.0-or-later
#include <random>
#include "../../common/paired_benchmark.h"
#include "yuzu_common/frame_timing.h"
#include "yuzu_video_core/frame_hold.h"

int main() {
    using namespace std::chrono_literals;
    using PairedBench::Check;
    Common::GameFrameTrace<3> trace;
    const auto start = decltype(trace)::Clock::time_point{};
    VideoCore::FrameHold policy{nullptr, nullptr};
    Check(!policy.ShouldHold(10, 10, true, start), "never hide the first image");
    policy.Submitted();
    Check(!policy.ShouldHold(100, 9, false, start + 5ms), "small draw deficit");
    Check(policy.ShouldHold(100, 10, false, start + 10ms), "scene threshold");
    Check(policy.ShouldHold(100, 70, true, start + 1509ms), "within default hold");
    Check(!policy.ShouldHold(100, 70, true, start + 1510ms), "no extension by new targets");
    Check(!policy.ShouldHold(0, 0, false, start + 1520ms), "complete frame resets run");
    Check(!policy.ShouldHold(10, 1, false, start + 2510ms), "scene window expired");
    Check(!policy.ShouldHold(10, 1, true, start + 2520ms), "no mid-run hold");
    VideoCore::FrameHold burst{"1200", nullptr, nullptr};
    burst.Submitted();
    Check(!burst.ShouldHold(2, 1, false, start), "isolated skips outside transitions");
    Check(!burst.ShouldHold(20, 0, false, start + 10ms), "end of isolated skip");
    Check(burst.ShouldHold(629, 104, false, start + 20ms), "reused scene targets");
    Check(burst.ShouldHold(1771, 605, false, start + 98ms), "shader burst");
    Check(burst.ShouldHold(985, 66, false, start + 169ms), "incomplete tail below 10 percent");
    Check(!burst.ShouldHold(985, 66, false, start + 170ms), "short hold without new targets");
    Check(!burst.ShouldHold(985, 66, true, start + 1220ms), "no extension of a burst by new targets");
    Check(!burst.ShouldHold(629, 120, true, start + 1230ms), "no repeated timeout");
    Check(!burst.ShouldHold(1000, 9, false, start + 1240ms), "tail recovered");
    Check(burst.ShouldHold(300, 32, false, start + 3000ms), "second independent scene");
    Check(!burst.ShouldHold(400, 3, false, start + 3040ms), "resume early at under one percent");
    for (const char* limit : {"100", "0", "100x", "-1", "1501", ""}) {
        VideoCore::FrameHold adjusted{limit, nullptr};
        adjusted.Submitted();
        Check(adjusted.ShouldHold(10, 1, true, start) == (std::string_view{limit} != "0"),
              "optional bypass");
        Check(adjusted.ShouldHold(10, 1, false, start + 100ms) ==
                  (std::string_view{limit} != "0" && std::string_view{limit} != "100"),
              "invalid hold limits fall back to default");
    }
    trace.Record(start);
    trace.Record(start + 16ms);
    trace.Restart();
    trace.Record(start + 6s);
    trace.Record(start + 6033ms);
    trace.Record(start + 6113ms);
    trace.Record(start + 6153ms);
    const auto timings = trace.Samples();
    Check(timings.size() == 3 && timings[0] == 16 && timings[1] == 33 && timings[2] == 80,
          "first frame, pause, clock conversion and capture limit");

    std::array<float, 1000> frames{};
    std::mt19937 rng{2026};
    for (auto& ms : frames) ms = (1 + rng() % 600) / 10.0f;
    Check(Common::LowFrameRates(frames, 0) == std::array<double, 2>{}, "empty ring");
    for (size_t count = 1; count <= frames.size(); ++count) {
        auto sorted = frames;
        std::sort(sorted.begin(), sorted.begin() + count, std::greater<float>{});
        const auto expected = [&](size_t share) {
            const size_t n = std::max<size_t>(1, count / share);
            return 1000.0 / (std::accumulate(sorted.begin(), sorted.begin() + n, 0.0) / n);
        };
        const auto [low, rare] = Common::LowFrameRates(frames, count);
        Check(low == expected(100) && rare == expected(1000), "overlay and sorted samples");
    }
}
