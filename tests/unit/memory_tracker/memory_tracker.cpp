// SPDX-FileCopyrightText: Copyright 2026 NXEmu Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The page states of the buffer cache against one byte per page: what is uploaded, what the guest has
// written since, and which pages the memory manager is asked to follow.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

#include "yuzu_video_core/buffer_cache/memory_tracker_base.h"

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition);                      \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (false)

namespace {

constexpr u64 PAGE = VideoCommon::BYTES_PER_PAGE;
constexpr u64 PAGES = 4096; // Four of the 4 MiB parts the tracker is made of
constexpr VAddr BASE = 0x40000000 - 2048 * PAGE;

struct DeviceTracker {
    std::vector<int> followed = std::vector<int>(PAGES);
    void UpdatePagesCachedCount(VAddr addr, u64 size, s32 delta) {
        CHECK(addr % PAGE == 0 && size % PAGE == 0);
        for (u64 page = (addr - BASE) / PAGE; page < (addr + size - BASE) / PAGE; ++page) {
            followed[page] += delta;
            CHECK(followed[page] == 0 || followed[page] == 1);
        }
    }
};

struct Page {
    bool exists{}; ///< Its part of the tracker was used
    bool dirty = true;
    bool tracked{};
    bool preflushable{};
};

} // namespace

int main() {
    DeviceTracker device;
    const auto tracker = std::make_unique<VideoCommon::MemoryTrackerBase<DeviceTracker>>(device);
    std::vector<Page> model(PAGES);
    std::mt19937 random{3};

    for (int step = 0; step < 60000; ++step) {
        const u64 first = random() % PAGES;
        const u64 count = 1 + random() % std::min<u64>(PAGES - first, 1ull << (random() % 13));
        // Ranges don't have to start or end on a page
        const VAddr addr = BASE + first * PAGE + random() % PAGE;
        const VAddr last = BASE + (first + count - 1) * PAGE + random() % PAGE;
        const u64 size = std::max(addr, last) - addr + 1;
        const u64 end = (addr + size - 1 - BASE) / PAGE + 1;
        const auto touch = [&] {
            for (u64 page = first / 1024 * 1024; page < (end + 1023) / 1024 * 1024; ++page) {
                model[page].exists = true;
            }
        };
        std::vector<int> seen(PAGES);
        VAddr previous = 0;
        const auto note = [&](VAddr begin, u64 bytes) {
            CHECK(begin % PAGE == 0 && bytes % PAGE == 0 && bytes != 0 && begin >= previous);
            previous = begin + bytes;
            for (u64 page = (begin - BASE) / PAGE; page < (begin + bytes - BASE) / PAGE; ++page) {
                ++seen[page];
            }
        };
        switch (random() % 7) {
        case 0:
            tracker->ForEachUploadRange(addr, size, note);
            touch();
            for (u64 page = 0; page < PAGES; ++page) {
                const bool inside = page >= first && page < end;
                CHECK(seen[page] == (inside && model[page].dirty ? 1 : 0));
                if (inside) {
                    model[page].dirty = false;
                    model[page].tracked = true;
                }
            }
            break;
        case 1:
            tracker->MarkRegionAsCpuModified(addr, size);
            touch();
            for (u64 page = first; page < end; ++page) {
                model[page].dirty = true;
                model[page].tracked = false;
            }
            break;
        case 2:
            tracker->MarkRegionAsCpuModifiedKeepTracking(addr, size);
            touch();
            for (u64 page = first; page < end; ++page) {
                model[page].dirty = true;
            }
            break;
        case 3:
            tracker->ForEachTrackedRange(addr, size, note);
            for (u64 page = 0; page < PAGES; ++page) {
                CHECK(seen[page] == (page >= first && page < end && model[page].tracked ? 1 : 0));
            }
            break;
        case 4: {
            bool work = false;
            bool dirty = false;
            for (u64 page = first; page < end; ++page) {
                work |= !model[page].exists || model[page].dirty || !model[page].tracked;
                dirty |= model[page].dirty;
            }
            CHECK(tracker->HasCpuWork(addr, size) == work);
            CHECK(tracker->IsRegionCpuModified(addr, size) == dirty);
            touch();
            break;
        }
        case 5:
            if (random() % 8 == 0) {
                tracker->MarkRegionAsPreflushable(addr, size);
                touch();
                for (u64 page = first; page < end; ++page) {
                    model[page].preflushable = true;
                }
            }
            break;
        default: {
            bool preflushable = false;
            for (u64 page = first; page < end; ++page) {
                preflushable |= model[page].preflushable;
            }
            CHECK(tracker->IsRegionPreflushable(addr, size) == preflushable);
            break;
        }
        }
        for (u64 page = 0; page < PAGES; ++page) {
            CHECK(device.followed[page] == (model[page].tracked ? 1 : 0));
        }
    }
    std::puts("PASS");
}
