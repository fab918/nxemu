// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>

#include "common/alignment.h"
#include "common/bit_util.h"
#include <cstdint>
#include "common/div_ceil.h"
#include "module_common/assert_format.h"
#include "yuzu_video_core/gpu.h"
#include "yuzu_video_core/textures/decoders.h"
#include "yuzu_video_core/textures/unswizzle_workers.h"
#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
#include <arm_neon.h>
#elif (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
#include "yuzu_video_core/textures/swizzle_x64.h"
#endif

namespace Tegra::Texture {
namespace {
#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
template <bool TO_TILED>
inline void CopyNeonGob(uint8_t* output, const uint8_t* input, size_t tiled, size_t linear,
                        size_t pitch, uint32_t count, uint32_t x_shift) {
    for (uint32_t gob = 0; gob < count; ++gob) {
        for (uint32_t row = 0; row < 8; row += 2) {
            const size_t t0 = tiled + row * 32;
            const size_t t1 = t0 + 256;
            const size_t l0 = linear + row * pitch;
            const size_t l1 = l0 + pitch;
#if defined(__aarch64__) && !defined(_MSC_VER)
            if constexpr (TO_TILED) {
                const uint8x16x4_t a = vld1q_u8_x4(input + l0);
                const uint8x16x4_t b = vld1q_u8_x4(input + l1);
                const uint8x16x4_t out0{{a.val[0], b.val[0], a.val[1], b.val[1]}};
                const uint8x16x4_t out1{{a.val[2], b.val[2], a.val[3], b.val[3]}};
                vst1q_u8_x4(output + t0, out0);
                vst1q_u8_x4(output + t1, out1);
            } else {
                const uint8x16x4_t in0 = vld1q_u8_x4(input + t0);
                const uint8x16x4_t in1 = vld1q_u8_x4(input + t1);
                const uint8x16x4_t out_l0{{in0.val[0], in0.val[2], in1.val[0], in1.val[2]}};
                const uint8x16x4_t out_l1{{in0.val[1], in0.val[3], in1.val[1], in1.val[3]}};
                vst1q_u8_x4(output + l0, out_l0);
                vst1q_u8_x4(output + l1, out_l1);
            }
#else
            if constexpr (TO_TILED) {
                const uint8x16_t a0 = vld1q_u8(input + l0 + 0);
                const uint8x16_t a1 = vld1q_u8(input + l0 + 16);
                const uint8x16_t a2 = vld1q_u8(input + l0 + 32);
                const uint8x16_t a3 = vld1q_u8(input + l0 + 48);
                const uint8x16_t b0 = vld1q_u8(input + l1 + 0);
                const uint8x16_t b1 = vld1q_u8(input + l1 + 16);
                const uint8x16_t b2 = vld1q_u8(input + l1 + 32);
                const uint8x16_t b3 = vld1q_u8(input + l1 + 48);
                vst1q_u8(output + t0 + 0, a0);
                vst1q_u8(output + t0 + 16, b0);
                vst1q_u8(output + t0 + 32, a1);
                vst1q_u8(output + t0 + 48, b1);
                vst1q_u8(output + t1 + 0, a2);
                vst1q_u8(output + t1 + 16, b2);
                vst1q_u8(output + t1 + 32, a3);
                vst1q_u8(output + t1 + 48, b3);
            } else {
                const uint8x16_t a0 = vld1q_u8(input + t0 + 0);
                const uint8x16_t b0 = vld1q_u8(input + t0 + 16);
                const uint8x16_t a1 = vld1q_u8(input + t0 + 32);
                const uint8x16_t b1 = vld1q_u8(input + t0 + 48);
                const uint8x16_t a2 = vld1q_u8(input + t1 + 0);
                const uint8x16_t b2 = vld1q_u8(input + t1 + 16);
                const uint8x16_t a3 = vld1q_u8(input + t1 + 32);
                const uint8x16_t b3 = vld1q_u8(input + t1 + 48);
                vst1q_u8(output + l0 + 0, a0);
                vst1q_u8(output + l0 + 16, a1);
                vst1q_u8(output + l0 + 32, a2);
                vst1q_u8(output + l0 + 48, a3);
                vst1q_u8(output + l1 + 0, b0);
                vst1q_u8(output + l1 + 16, b1);
                vst1q_u8(output + l1 + 32, b2);
                vst1q_u8(output + l1 + 48, b3);
            }
#endif
        }
        tiled += size_t{1} << x_shift;
        linear += 64;
    }
}
#endif
// Waking the helpers costs tens of microseconds
constexpr uint64_t MIN_PARALLEL_UNSWIZZLE_SIZE = 512 * 1024;
constexpr uint32_t UNSWIZZLE_PART_SIZE = 128 * 1024;

template <uint32_t mask>
constexpr uint32_t pdep(uint32_t value) {
    uint32_t result = 0;
    uint32_t m = mask;
    for (uint32_t bit = 1; m; bit += bit) {
        if (value & bit)
            result |= m & (~m + 1);
        m &= m - 1;
    }
    return result;
}

template <uint32_t mask, uint32_t incr_amount>
void incrpdep(uint32_t& value) {
    static constexpr uint32_t swizzled_incr = pdep<mask>(incr_amount);
    value = ((value | ~mask) + swizzled_incr) & mask;
}

template <bool TO_LINEAR, uint32_t BYTES_PER_PIXEL>
void SwizzleImpl(std::span<uint8_t> output, std::span<const uint8_t> input, uint32_t width, uint32_t height, uint32_t depth,
                 uint32_t block_height, uint32_t block_depth, uint32_t stride) {
    // The origin of the transformation can be configured here, leave it as zero as the current API
    // doesn't expose it.
    static constexpr uint32_t origin_x = 0;
    static constexpr uint32_t origin_y = 0;
    static constexpr uint32_t origin_z = 0;

    // We can configure here a custom pitch
    // As it's not exposed 'width * BYTES_PER_PIXEL' will be the expected pitch.
    const uint32_t pitch = width * BYTES_PER_PIXEL;

    const uint32_t gobs_in_x = Common::DivCeilLog2(stride, GOB_SIZE_X_SHIFT);
    const uint32_t block_size = gobs_in_x << (GOB_SIZE_SHIFT + block_height + block_depth);
    const uint32_t slice_size =
        Common::DivCeilLog2(height, block_height + GOB_SIZE_Y_SHIFT) * block_size;

    const uint32_t block_height_mask = (1U << block_height) - 1;
    const uint32_t block_depth_mask = (1U << block_depth) - 1;
    const uint32_t x_shift = GOB_SIZE_SHIFT + block_height + block_depth;

    if constexpr (BYTES_PER_PIXEL == 16) {
        if (width % 4 == 0) {
#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
            if (height % GOB_SIZE_Y == 0) {
                for (uint32_t z = 0; z < depth; ++z) {
                    const size_t offset_z = size_t{z >> block_depth} * slice_size +
                        ((z & block_depth_mask) << (GOB_SIZE_SHIFT + block_height));
                    for (uint32_t line = 0; line < height; line += GOB_SIZE_Y) {
                        const uint32_t row = line >> GOB_SIZE_Y_SHIFT;
                        const size_t offset_y = size_t{row >> block_height} * block_size +
                            ((row & block_height_mask) << GOB_SIZE_SHIFT);
                        CopyNeonGob<TO_LINEAR>(output.data(), input.data(), offset_z + offset_y,
                                               (size_t{z} * height + line) * pitch, pitch,
                                               width / 4, x_shift);
                    }
                }
                return;
            }
#elif (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
            // Use the widest supported SIMD kernel for whole 64-byte rows and complete GOBs.
            // Each worker already receives the correct base for its block rows.
            static const auto kernel = X64::SelectKernel();
            if (kernel != X64::Kernel::Sse2 && height % GOB_SIZE_Y == 0) {
                const auto copy = kernel == X64::Kernel::Avx512 ? X64::CopyAvx512<TO_LINEAR>
                                                               : X64::CopyAvx2<TO_LINEAR>;
                for (uint32_t z = 0; z < depth; ++z) {
                    const size_t offset_z = size_t{z >> block_depth} * slice_size +
                        ((z & block_depth_mask) << (GOB_SIZE_SHIFT + block_height));
                    for (uint32_t line = 0; line < height; line += GOB_SIZE_Y) {
                        const uint32_t row = line >> GOB_SIZE_Y_SHIFT;
                        const size_t offset_y = size_t{row >> block_height} * block_size +
                            ((row & block_height_mask) << GOB_SIZE_SHIFT);
                        copy(output.data(), input.data(), offset_z + offset_y,
                             (size_t{z} * height + line) * pitch, pitch, width / 4, x_shift);
                    }
                }
                return;
            }
#endif
            // Four 16-byte sectors cover a GOB row. Adjacent rows share its
            // cache lines, so process each pair before advancing to the next GOB.
            for (uint32_t slice = 0; slice < depth; ++slice) {
                const uint32_t offset_z =
                    (slice >> block_depth) * slice_size +
                    ((slice & block_depth_mask) << (GOB_SIZE_SHIFT + block_height));
                for (uint32_t line = 0; line < height; line += 2) {
                    const uint32_t block_y = line >> GOB_SIZE_Y_SHIFT;
                    const uint32_t offset_y = (block_y >> block_height) * block_size +
                                         ((block_y & block_height_mask) << GOB_SIZE_SHIFT) +
                                         pdep<SWIZZLE_Y_BITS>(line);
                    for (uint32_t gob_x = 0; gob_x < width / 4; ++gob_x) {
                        const uint32_t base = offset_z + offset_y + (gob_x << x_shift);
                        const uint32_t linear = (slice * height + line) * pitch + gob_x * GOB_SIZE_X;
                        const uint32_t rows = line + 1 < height ? 2 : 1;
                        for (uint32_t row = 0; row < rows; ++row) {
                            const uint32_t swizzled = base + row * 16;
                            const uint32_t unswizzled = linear + row * pitch;
                            const auto copy_sector = [&](uint32_t tiled_offset, uint32_t linear_offset) {
                                uint8_t* const dst = &output[TO_LINEAR ? swizzled + tiled_offset
                                                                  : unswizzled + linear_offset];
                                const uint8_t* const src = &input[TO_LINEAR ? unswizzled + linear_offset
                                                                       : swizzled + tiled_offset];
                                std::memcpy(dst, src, 16);
                            };
                            copy_sector(0, 0);
                            copy_sector(32, 16);
                            copy_sector(256, 32);
                            copy_sector(288, 48);
                        }
                    }
                }
            }
            return;
        }
    }

    for (uint32_t slice = 0; slice < depth; ++slice) {
        const uint32_t z = slice + origin_z;
        const uint32_t offset_z = (z >> block_depth) * slice_size +
                             ((z & block_depth_mask) << (GOB_SIZE_SHIFT + block_height));
        for (uint32_t line = 0; line < height; ++line) {
            const uint32_t y = line + origin_y;
            const uint32_t swizzled_y = pdep<SWIZZLE_Y_BITS>(y);

            const uint32_t block_y = y >> GOB_SIZE_Y_SHIFT;
            const uint32_t offset_y = (block_y >> block_height) * block_size +
                                 ((block_y & block_height_mask) << GOB_SIZE_SHIFT);

            uint32_t swizzled_x = pdep<SWIZZLE_X_BITS>(origin_x * BYTES_PER_PIXEL);
            for (uint32_t column = 0; column < width;
                 ++column, incrpdep<SWIZZLE_X_BITS, BYTES_PER_PIXEL>(swizzled_x)) {
                const uint32_t x = (column + origin_x) * BYTES_PER_PIXEL;
                const uint32_t offset_x = (x >> GOB_SIZE_X_SHIFT) << x_shift;

                const uint32_t base_swizzled_offset = offset_z + offset_y + offset_x;
                const uint32_t swizzled_offset = base_swizzled_offset + (swizzled_x | swizzled_y);

                const uint32_t unswizzled_offset =
                    slice * pitch * height + line * pitch + column * BYTES_PER_PIXEL;

                uint8_t* const dst = &output[TO_LINEAR ? swizzled_offset : unswizzled_offset];
                const uint8_t* const src = &input[TO_LINEAR ? unswizzled_offset : swizzled_offset];

                std::memcpy(dst, src, BYTES_PER_PIXEL);
            }
        }
    }
}

template <bool TO_LINEAR, uint32_t BYTES_PER_PIXEL>
void SwizzleSubrectImpl(std::span<uint8_t> output, std::span<const uint8_t> input, uint32_t width, uint32_t height,
                        uint32_t depth, uint32_t origin_x, uint32_t origin_y, uint32_t extent_x, uint32_t num_lines,
                        uint32_t block_height, uint32_t block_depth, uint32_t pitch_linear, uint32_t origin_z) {
    // We can configure here a custom pitch
    // As it's not exposed 'width * BYTES_PER_PIXEL' will be the expected pitch.
    const uint32_t pitch = pitch_linear;
    const uint32_t stride = Common::AlignUpLog2(width * BYTES_PER_PIXEL, GOB_SIZE_X_SHIFT);

    const uint32_t gobs_in_x = Common::DivCeilLog2(stride, GOB_SIZE_X_SHIFT);
    const uint32_t block_size = gobs_in_x << (GOB_SIZE_SHIFT + block_height + block_depth);
    const uint32_t slice_size =
        Common::DivCeilLog2(height, block_height + GOB_SIZE_Y_SHIFT) * block_size;

    const uint32_t block_height_mask = (1U << block_height) - 1;
    const uint32_t block_depth_mask = (1U << block_depth) - 1;
    const uint32_t x_shift = GOB_SIZE_SHIFT + block_height + block_depth;

    // No line of the surface is at such an origin, and the lines left in a slice would wrap
    if (origin_y >= height || origin_z >= depth) {
        return;
    }
    // Pixels past the last GOB of a row belong to the next blocks, or to nothing after the last ones
    const uint32_t row_pixels = stride / BYTES_PER_PIXEL;
    if (origin_x >= row_pixels) {
        return;
    }
    extent_x = std::min(extent_x, row_pixels - origin_x);

    uint32_t unprocessed_lines = num_lines;
    const uint32_t extent_y = std::min(num_lines, height - origin_y);
    size_t slice_linear = 0;

    if constexpr (BYTES_PER_PIXEL == 16) {
        if ((origin_x % 4 == 0) && (extent_x % 4 == 0)) {
            const uint32_t gob_origin_x = origin_x / 4;
            const uint32_t gob_count_x = extent_x / 4;
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
            static const auto kernel = X64::SelectKernel();
#endif
            for (uint32_t slice = 0; origin_z + slice < depth; ++slice) {
                const uint32_t z = slice + origin_z;
                const uint32_t offset_z = (z >> block_depth) * slice_size +
                                          ((z & block_depth_mask) << (GOB_SIZE_SHIFT + block_height));
                const uint32_t lines_in_y = std::min(unprocessed_lines, extent_y);
                uint32_t line = 0;
#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
                if ((origin_y % GOB_SIZE_Y == 0) && lines_in_y >= GOB_SIZE_Y) {
                    const uint32_t aligned_lines = lines_in_y & ~(GOB_SIZE_Y - 1U);
                    for (; line < aligned_lines; line += GOB_SIZE_Y) {
                        const uint32_t row = (origin_y + line) >> GOB_SIZE_Y_SHIFT;
                        const size_t offset_y = size_t{row >> block_height} * block_size +
                                                ((row & block_height_mask) << GOB_SIZE_SHIFT);
                        CopyNeonGob<TO_LINEAR>(
                            output.data(), input.data(),
                            offset_z + offset_y + (size_t{gob_origin_x} << x_shift),
                            slice_linear + size_t{line} * pitch, pitch, gob_count_x, x_shift);
                    }
                }
#elif (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
                if (kernel != X64::Kernel::Sse2 && (origin_y % GOB_SIZE_Y == 0) &&
                    lines_in_y >= GOB_SIZE_Y) {
                    const auto copy = kernel == X64::Kernel::Avx512 ? X64::CopyAvx512<TO_LINEAR>
                                                                    : X64::CopyAvx2<TO_LINEAR>;
                    const uint32_t aligned_lines = lines_in_y & ~(GOB_SIZE_Y - 1U);
                    for (; line < aligned_lines; line += GOB_SIZE_Y) {
                        const uint32_t row = (origin_y + line) >> GOB_SIZE_Y_SHIFT;
                        const size_t offset_y = size_t{row >> block_height} * block_size +
                                                ((row & block_height_mask) << GOB_SIZE_SHIFT);
                        copy(output.data(), input.data(),
                             offset_z + offset_y + (size_t{gob_origin_x} << x_shift),
                             slice_linear + size_t{line} * pitch, pitch, gob_count_x, x_shift);
                    }
                }
#endif
                for (; line < lines_in_y;) {
                    const uint32_t y = line + origin_y;
                    const uint32_t block_y = y >> GOB_SIZE_Y_SHIFT;
                    const uint32_t offset_y = (block_y >> block_height) * block_size +
                                              ((block_y & block_height_mask) << GOB_SIZE_SHIFT) +
                                              pdep<SWIZZLE_Y_BITS>(y);
                    const uint32_t rows = ((y & 1U) == 0 && line + 1 < lines_in_y) ? 2U : 1U;
                    for (uint32_t gob_x = 0; gob_x < gob_count_x; ++gob_x) {
                        const size_t base =
                            offset_z + offset_y + (size_t{gob_origin_x + gob_x} << x_shift);
                        const size_t linear =
                            slice_linear + size_t{line} * pitch + size_t{gob_x} * GOB_SIZE_X;
                        for (uint32_t r = 0; r < rows; ++r) {
                            const size_t swizzled = base + r * 16;
                            const size_t unswizzled = linear + r * pitch;
                            const auto copy_sector = [&](size_t tiled_off, size_t linear_off) {
                                uint8_t* const dst =
                                    &output[TO_LINEAR ? swizzled + tiled_off
                                                      : unswizzled + linear_off];
                                const uint8_t* const src =
                                    &input[TO_LINEAR ? unswizzled + linear_off
                                                     : swizzled + tiled_off];
                                std::memcpy(dst, src, 16);
                            };
                            copy_sector(0, 0);
                            copy_sector(32, 16);
                            copy_sector(256, 32);
                            copy_sector(288, 48);
                        }
                    }
                    line += rows;
                }
                unprocessed_lines -= lines_in_y;
                slice_linear += size_t{lines_in_y} * pitch;
                if (unprocessed_lines == 0) {
                    return;
                }
            }
            return;
        }
    }

    for (uint32_t slice = 0; origin_z + slice < depth; ++slice) {
        const uint32_t z = slice + origin_z;
        const uint32_t offset_z = (z >> block_depth) * slice_size +
                             ((z & block_depth_mask) << (GOB_SIZE_SHIFT + block_height));
        const uint32_t lines_in_y = std::min(unprocessed_lines, extent_y);
        for (uint32_t line = 0; line < lines_in_y; ++line) {
            const uint32_t y = line + origin_y;
            const uint32_t swizzled_y = pdep<SWIZZLE_Y_BITS>(y);

            const uint32_t block_y = y >> GOB_SIZE_Y_SHIFT;
            const uint32_t offset_y = (block_y >> block_height) * block_size +
                                 ((block_y & block_height_mask) << GOB_SIZE_SHIFT);

            uint32_t swizzled_x = pdep<SWIZZLE_X_BITS>(origin_x * BYTES_PER_PIXEL);
            for (uint32_t column = 0; column < extent_x;
                 ++column, incrpdep<SWIZZLE_X_BITS, BYTES_PER_PIXEL>(swizzled_x)) {
                const uint32_t x = (column + origin_x) * BYTES_PER_PIXEL;
                const uint32_t offset_x = (x >> GOB_SIZE_X_SHIFT) << x_shift;

                const uint32_t base_swizzled_offset = offset_z + offset_y + offset_x;
                const uint32_t swizzled_offset = base_swizzled_offset + (swizzled_x | swizzled_y);

                const size_t unswizzled_offset =
                    slice_linear + size_t{line} * pitch + column * BYTES_PER_PIXEL;

                uint8_t* const dst = &output[TO_LINEAR ? swizzled_offset : unswizzled_offset];
                const uint8_t* const src = &input[TO_LINEAR ? unswizzled_offset : swizzled_offset];

                std::memcpy(dst, src, BYTES_PER_PIXEL);
            }
        }
        unprocessed_lines -= lines_in_y;
        slice_linear += size_t{lines_in_y} * pitch;
        if (unprocessed_lines == 0) {
            return;
        }
    }
}

template <bool TO_LINEAR>
void Swizzle(std::span<uint8_t> output, std::span<const uint8_t> input, uint32_t bytes_per_pixel, uint32_t width,
             uint32_t height, uint32_t depth, uint32_t block_height, uint32_t block_depth, uint32_t stride_alignment) {
    switch (bytes_per_pixel) {
#define BPP_CASE(x)                                                                                \
    case x:                                                                                        \
        return SwizzleImpl<TO_LINEAR, x>(output, input, width, height, depth, block_height,        \
                                         block_depth, stride_alignment);
        BPP_CASE(1)
        BPP_CASE(2)
        BPP_CASE(3)
        BPP_CASE(4)
        BPP_CASE(6)
        BPP_CASE(8)
        BPP_CASE(12)
        BPP_CASE(16)
#undef BPP_CASE
    default:
        ASSERT_MSG(false, "Invalid bytes_per_pixel={}", bytes_per_pixel);
        break;
    }
}

} // Anonymous namespace

void UnswizzleTexture(std::span<uint8_t> output, std::span<const uint8_t> input, uint32_t bytes_per_pixel,
                      uint32_t width, uint32_t height, uint32_t depth, uint32_t block_height, uint32_t block_depth,
                      uint32_t stride_alignment) {
    const uint32_t stride = Common::AlignUpLog2(width, stride_alignment) * bytes_per_pixel;
    const uint32_t new_bpp = std::min(4U, static_cast<uint32_t>(std::countr_zero(width * bytes_per_pixel)));
    width = (width * bytes_per_pixel) >> new_bpp;
    bytes_per_pixel = 1U << new_bpp;
    if (UnswizzleWorkers* const workers = UnswizzleWorkers::Current();
        workers != nullptr && depth == 1 &&
        uint64_t{width} * bytes_per_pixel * height >= MIN_PARALLEL_UNSWIZZLE_SIZE) {
        // Split between rows of blocks, which are contiguous in both layouts
        const uint32_t pitch = width * bytes_per_pixel;
        const uint32_t block_lines_log2 = GOB_SIZE_Y_SHIFT + block_height;
        const uint64_t block_row_size = uint64_t{Common::DivCeilLog2(stride, GOB_SIZE_X_SHIFT)}
                                   << (GOB_SIZE_SHIFT + block_height + block_depth);
        const uint32_t block_rows = Common::DivCeilLog2(height, block_lines_log2);
        const uint32_t rows_per_part = std::max(
            1U, UNSWIZZLE_PART_SIZE / std::max(1U, pitch << block_lines_log2));
        const auto unswizzle_part = [&](uint32_t part) {
            const uint32_t first_row = part * rows_per_part;
            const uint32_t first_line = first_row << block_lines_log2;
            const uint32_t num_lines = std::min(rows_per_part << block_lines_log2, height - first_line);
            Swizzle<false>(output.subspan(uint64_t{first_line} * pitch),
                           input.subspan(first_row * block_row_size), bytes_per_pixel, width,
                           num_lines, 1, block_height, block_depth, stride);
        };
        workers->Run(Common::DivCeil(block_rows, rows_per_part), unswizzle_part);
        return;
    }
    Swizzle<false>(output, input, bytes_per_pixel, width, height, depth, block_height, block_depth,
                   stride);
}

void SwizzleTexture(std::span<uint8_t> output, std::span<const uint8_t> input, uint32_t bytes_per_pixel, uint32_t width,
                    uint32_t height, uint32_t depth, uint32_t block_height, uint32_t block_depth,
                    uint32_t stride_alignment) {
    const uint32_t stride = Common::AlignUpLog2(width, stride_alignment) * bytes_per_pixel;
    const uint32_t new_bpp = std::min(4U, static_cast<uint32_t>(std::countr_zero(width * bytes_per_pixel)));
    width = (width * bytes_per_pixel) >> new_bpp;
    bytes_per_pixel = 1U << new_bpp;
    Swizzle<true>(output, input, bytes_per_pixel, width, height, depth, block_height, block_depth,
                  stride);
}

template <bool TO_LINEAR>
void DispatchSubrect(std::span<uint8_t> output, std::span<const uint8_t> input, uint32_t bytes_per_pixel,
                     uint32_t width, uint32_t height, uint32_t depth, uint32_t origin_x, uint32_t origin_y,
                     uint32_t extent_x, uint32_t extent_y, uint32_t block_height, uint32_t block_depth,
                     uint32_t pitch_linear, uint32_t origin_z) {
    if (origin_y >= height || origin_z >= depth || extent_x == 0 || extent_y == 0) {
        return;
    }
    const uint32_t stride = Common::AlignUpLog2(width * bytes_per_pixel, GOB_SIZE_X_SHIFT);
    const uint32_t row_pixels = stride / bytes_per_pixel;
    if (origin_x >= row_pixels) {
        return;
    }
    extent_x = std::min(extent_x, row_pixels - origin_x);
    const uint32_t origin_bytes = origin_x * bytes_per_pixel;
    const uint32_t extent_bytes = extent_x * bytes_per_pixel;
    const uint32_t new_bpp_shift =
        std::min(4U, static_cast<uint32_t>(std::countr_zero(origin_bytes | extent_bytes | stride)));
    const uint32_t promoted_bpp = 1U << new_bpp_shift;
    if (promoted_bpp > bytes_per_pixel) {
        width = stride >> new_bpp_shift;
        origin_x = origin_bytes >> new_bpp_shift;
        extent_x = extent_bytes >> new_bpp_shift;
        bytes_per_pixel = promoted_bpp;
    }
    switch (bytes_per_pixel) {
#define BPP_CASE(x)                                                                                \
    case x:                                                                                        \
        return SwizzleSubrectImpl<TO_LINEAR, x>(output, input, width, height, depth, origin_x,     \
                                                origin_y, extent_x, extent_y, block_height,        \
                                                block_depth, pitch_linear, origin_z);
        BPP_CASE(1)
        BPP_CASE(2)
        BPP_CASE(3)
        BPP_CASE(4)
        BPP_CASE(6)
        BPP_CASE(8)
        BPP_CASE(12)
        BPP_CASE(16)
#undef BPP_CASE
    default:
        ASSERT_MSG(false, "Invalid bytes_per_pixel={}", bytes_per_pixel);
        break;
    }
}

void SwizzleSubrect(std::span<uint8_t> output, std::span<const uint8_t> input, uint32_t bytes_per_pixel, uint32_t width,
                    uint32_t height, uint32_t depth, uint32_t origin_x, uint32_t origin_y, uint32_t extent_x, uint32_t extent_y,
                    uint32_t block_height, uint32_t block_depth, uint32_t pitch_linear, uint32_t origin_z) {
    DispatchSubrect<true>(output, input, bytes_per_pixel, width, height, depth, origin_x, origin_y,
                          extent_x, extent_y, block_height, block_depth, pitch_linear, origin_z);
}

void UnswizzleSubrect(std::span<uint8_t> output, std::span<const uint8_t> input, uint32_t bytes_per_pixel,
                      uint32_t width, uint32_t height, uint32_t depth, uint32_t origin_x, uint32_t origin_y, uint32_t extent_x,
                      uint32_t extent_y, uint32_t block_height, uint32_t block_depth, uint32_t pitch_linear,
                      uint32_t origin_z) {
    DispatchSubrect<false>(output, input, bytes_per_pixel, width, height, depth, origin_x, origin_y,
                           extent_x, extent_y, block_height, block_depth, pitch_linear, origin_z);
}

std::size_t CalculateSize(bool tiled, uint32_t bytes_per_pixel, uint32_t width, uint32_t height, uint32_t depth,
                          uint32_t block_height, uint32_t block_depth) {
    if (tiled) {
        const size_t aligned_width = Common::AlignUpLog2(width * bytes_per_pixel, GOB_SIZE_X_SHIFT);
        const size_t aligned_height = Common::AlignUpLog2(height, GOB_SIZE_Y_SHIFT + block_height);
        const size_t aligned_depth = Common::AlignUpLog2(depth, GOB_SIZE_Z_SHIFT + block_depth);
        return aligned_width * aligned_height * aligned_depth;
    } else {
        return size_t{width} * height * depth * bytes_per_pixel;
    }
}

uint64_t GetGOBOffset(uint32_t width, uint32_t height, uint32_t dst_x, uint32_t dst_y, uint32_t block_height,
                 uint32_t bytes_per_pixel) {
    const uint32_t gobs_in_block = 1 << block_height;
    const uint32_t y_blocks = GOB_SIZE_Y << block_height;
    const uint32_t x_per_gob = GOB_SIZE_X / bytes_per_pixel;
    const uint32_t x_blocks = Common::DivCeil(width, x_per_gob);
    const uint32_t block_size = GOB_SIZE * gobs_in_block;
    const uint32_t stride = block_size * x_blocks;
    const uint32_t base = (dst_y / y_blocks) * stride + (dst_x / x_per_gob) * block_size;
    const uint32_t relative_y = dst_y % y_blocks;
    return base + (relative_y / GOB_SIZE_Y) * GOB_SIZE;
}

} // namespace Tegra::Texture
