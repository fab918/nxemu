// SPDX-License-Identifier: GPL-2.0-or-later
// Frame times of the performance overlay: measured for as long as the overlay asks for them.
#include "core/perf_stats.h"
#include "os_settings.h"

#include <cstdio>
#include <cstdlib>
#include <thread>

OSSettings osSettings;

namespace {
void Check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "failed: %s\n", message);
        std::exit(1);
    }
}

void Present(Core::PerfStats& stats, unsigned frames) {
    for (unsigned i = 0; i < frames; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        stats.EndGameFrame();
    }
}
} // namespace

int main() {
    static Core::PerfStats stats; // an hour of frame times, too large for the stack
    float times[1024];

    Present(stats, 3);
    Check(stats.GameFrameTimes(times, 1024) == 0, "times recorded while nothing measures");

    // The overlay asks again at every refresh, which must not restart the measure.
    stats.MeasureGameFrames(true);
    stats.GetAndResetStats(std::chrono::microseconds{0});
    for (unsigned refresh = 1; refresh <= 3; ++refresh) {
        Present(stats, 5);
        stats.MeasureGameFrames(true);
        const auto results = stats.GetAndResetStats(std::chrono::microseconds{refresh * 1000});
        // The first frame has no previous one to be timed from.
        const std::uint32_t expected = refresh == 1 ? 4 : 5;
        Check(stats.GameFrameTimes(times, 1024) == expected, "number of frame times");
        for (std::uint32_t i = 0; i < expected; ++i) {
            Check(times[i] > 0.0f, "frame time");
        }
        Check(results.longest_game_frame > 0.0, "longest frame");
        Check(results.average_game_fps > 0.0, "game fps");
    }

    stats.MeasureGameFrames(false);
    Present(stats, 3);
    Check(stats.GameFrameTimes(times, 1024) == 0, "times recorded after the overlay closed");
    std::puts("Perf stats: pass");
}
