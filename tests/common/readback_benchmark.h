// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <span>
#include <vector>

#include "paired_benchmark.h"
#include "yuzu_video_core/buffer_cache/copy_ranges.h"

namespace PairedBench {
// Wall time includes recording, worker, driver and completion of one submission.
// Exclude setup and byte verification. Disjoint destinations need no extra
// barriers between regions, so only the number of CopyBuffer calls changes.
template <class Usage, class Runtime, class Pool, class Scheduler>
void MeasureReadback(Runtime& buffers, Pool& staging, Scheduler& scheduler) {
  using Clock = std::chrono::steady_clock;
  constexpr size_t count = 4096;
  constexpr size_t bytes = count * 64;
  auto input = staging.Request(bytes, Usage::Upload, true);
  auto output = staging.Request(bytes, Usage::Download, true);
  std::vector<VideoCommon::BufferCopy> copies;
  for (size_t i = 0; i < count; ++i) {
    copies.push_back({input.offset + (count - 1 - i) * 64, output.offset + i * 64, 32});
  }
  for (size_t i = 0; i < bytes; ++i) {
    input.mapped_span[i] = static_cast<uint8_t>(i ^ (i >> 5) ^ (i >> 13));
  }
  const auto emit = [&](decltype(input.buffer) src, std::span<const VideoCommon::BufferCopy> regions) {
    buffers.CopyBuffer(output.buffer, src, regions, false);
  };
  const auto measure = [&](bool grouped) {
    std::fill_n(output.mapped_span.begin(), bytes, 0xa5);
    const auto start = Clock::now();
    buffers.PreCopyBarrier();
    if (grouped) {
      VideoCommon::ReadbackBatch<decltype(input.buffer)> batch;
      for (const auto &copy : copies) batch.Add(input.buffer, copy, emit);
      batch.Flush(emit);
    } else {
      for (const auto &copy : copies) emit(input.buffer, {&copy, 1});
    }
    buffers.PostCopyBarrier();
    scheduler.Finish();
    const auto elapsed = Clock::now() - start;
    for (size_t i = 0; i < bytes; ++i) {
      const auto expected = i % 64 < 32
                                ? input.mapped_span[(count - 1 - i / 64) * 64 + i % 64]
                                : 0xa5;
      Check(output.mapped_span[i] == expected, "benchmark bytes and padding");
    }
    return std::chrono::duration<double, std::micro>(elapsed).count();
  };
  measure(false);
  measure(true);
  std::puts("pass,regions,before_us,after_us,speedup");
  for (int pass = 0; pass < 10; ++pass) {
    const bool grouped_first = pass % 2 != 0;
    const auto first = measure(grouped_first);
    const auto second = measure(!grouped_first);
    const auto before = grouped_first ? second : first;
    const auto after = grouped_first ? first : second;
    std::printf("%d,%zu,%.3f,%.3f,%.3f\n", pass + 1, count, before, after, before / after);
  }
  staging.FreeDeferred(input);
  staging.FreeDeferred(output);
  scheduler.Finish();
}

} // namespace PairedBench
