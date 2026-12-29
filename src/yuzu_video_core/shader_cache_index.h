// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cassert>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cstdint>
#include "yuzu_video_core/address_types.h"

namespace VideoCommon {

struct ShaderInfo {
    uint64_t unique_hash{};
    size_t size_bytes{};
    std::shared_ptr<const std::vector<uint64_t>> code;
    // Vertex B keeps the declared attribute types. Other stages mask nothing.
    uint64_t vertex_input_type_mask{~0ULL};
    bool writes_memory{};
};

// ShaderCache holds lookup_mutex for Find, invalidation_mutex for Invalidate
// and HasPending, and both for Insert and RemovePending. Rehashing a node-based
// unordered_map preserves the pointers held by page lists and shader stages.
class ShaderCacheIndex {
    static constexpr unsigned PageBits = 14;

    struct Entry {
        DAddr start;
        ShaderInfo info;

        DAddr End() const noexcept {
            return start + info.size_bytes;
        }
    };

public:
    const ShaderInfo* Find(DAddr addr) const {
        const auto it = shaders.find(addr);
        return it == shaders.end() ? nullptr : &it->second.info;
    }

    // Copy under the lookup lock. The draw owns the small descriptor and shares
    // immutable code even after an invalidation removes its address from the index.
    std::optional<ShaderInfo> Snapshot(DAddr addr) const {
        if (const auto* info = Find(addr)) {
            return *info;
        }
        return std::nullopt;
    }

    std::pair<const ShaderInfo*, bool> Insert(DAddr addr, ShaderInfo info) {
        const auto [it, inserted] = shaders.try_emplace(addr, Entry{addr, std::move(info)});
        const auto& entry = it->second;
        if (inserted && entry.info.size_bytes != 0) {
            for (uint64_t page = addr >> PageBits; page <= (entry.End() - 1) >> PageBits; ++page) {
                pages[page].push_back(&entry);
            }
        }
        return {&entry.info, inserted};
    }

    template <class Unmark>
    void Invalidate(DAddr addr, size_t size, Unmark unmark) {
        if (!size) {
            return;
        }
        const DAddr end = addr + size;
        for (uint64_t page = addr >> PageBits; page <= (end - 1) >> PageBits; ++page) {
            const auto it = pages.find(page);
            if (it == pages.end()) {
                continue;
            }
            auto& entries = it->second;
            for (size_t i = 0; i < entries.size();) {
                const auto* entry = entries[i];
                if (addr >= entry->End() || entry->start >= end) {
                    ++i;
                    continue;
                }
                // Detach from every page now. Even overlapping invalidations
                // can only unmark and enqueue this shader once before sync.
                pending.push_back(entry->start);
                unmark(entry->start, entry->info.size_bytes);
                for (uint64_t p = entry->start >> PageBits; p <= (entry->End() - 1) >> PageBits; ++p) {
                    if (p == page) {
                        continue;
                    }
                    auto& others = pages.at(p);
                    const auto pos = std::find(others.begin(), others.end(), entry);
                    assert(pos != others.end());
                    *pos = others.back();
                    others.pop_back();
                    if (others.empty()) pages.erase(p);
                }
                entries[i] = entries.back();
                entries.pop_back();
            }
            if (entries.empty()) pages.erase(it);
        }
    }

    bool HasPending() const noexcept {
        return !pending.empty();
    }

    void RemovePending() {
        for (const auto addr : pending) {
            shaders.erase(addr);
        }
        pending.clear();
    }

private:
    std::unordered_map<DAddr, Entry> shaders;
    std::unordered_map<uint64_t, std::vector<const Entry*>> pages;
    std::vector<DAddr> pending;
};

} // namespace VideoCommon
