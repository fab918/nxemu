// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <stb_dxt.h>
#include <string.h>
#include "common/alignment.h"
#include "yuzu_video_core/textures/bcn.h"
#include "yuzu_video_core/textures/workers.h"

#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
#include <arm_neon.h>
#elif (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
#include <emmintrin.h>
#endif

namespace Tegra::Texture::BCN {

namespace {
inline bool GatherInteriorBlockThresholdAlpha(const uint8_t* src, size_t row_stride,
                                              uint8_t* dst) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
    const uint32x4_t alpha255 = vdupq_n_u32(0xFF000000U);
    uint32x4_t all_opaque = vdupq_n_u32(0xFFFFFFFFU);
    for (uint32_t j = 0; j < 4; ++j) {
        const uint32x4_t px = vld1q_u32(reinterpret_cast<const uint32_t*>(src + j * row_stride));
        const uint32x4_t mask = vreinterpretq_u32_s32(vshrq_n_s32(vreinterpretq_s32_u32(px), 31));
        all_opaque = vandq_u32(all_opaque, mask);
        vst1q_u32(reinterpret_cast<uint32_t*>(dst + j * 16),
                  vandq_u32(vorrq_u32(px, alpha255), mask));
    }
    return vminvq_u32(all_opaque) == 0;
#elif (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
    const __m128i alpha255 = _mm_set1_epi32(static_cast<int>(0xFF000000U));
    __m128i all_opaque = _mm_set1_epi32(-1);
    for (uint32_t j = 0; j < 4; ++j) {
        const __m128i px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + j * row_stride));
        const __m128i mask = _mm_srai_epi32(px, 31);
        all_opaque = _mm_and_si128(all_opaque, mask);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + j * 16),
                         _mm_and_si128(_mm_or_si128(px, alpha255), mask));
    }
    return _mm_movemask_ps(_mm_castsi128_ps(all_opaque)) != 0xF;
#else
    bool any_alpha = false;
    for (uint32_t j = 0; j < 4; ++j) {
        const uint8_t* row_src = src + j * row_stride;
        uint8_t* row_dst = dst + j * 16;
        for (uint32_t i = 0; i < 4; ++i) {
            if (row_src[i * 4 + 3] >= 128) {
                row_dst[i * 4 + 0] = row_src[i * 4 + 0];
                row_dst[i * 4 + 1] = row_src[i * 4 + 1];
                row_dst[i * 4 + 2] = row_src[i * 4 + 2];
                row_dst[i * 4 + 3] = 255;
            } else {
                any_alpha = true;
                memset(row_dst + i * 4, 0, 4);
            }
        }
    }
    return any_alpha;
#endif
}
} // namespace

using BCNCompressor = void(uint8_t* block_output, const uint8_t* block_input, bool any_alpha);

template <uint32_t BytesPerBlock, bool ThresholdAlpha = false>
void CompressBCN(std::span<const uint8_t> data, uint32_t width, uint32_t height, uint32_t depth,
                 std::span<uint8_t> output, BCNCompressor f) {
    constexpr uint8_t alpha_threshold = 128;
    constexpr uint32_t bytes_per_px = 4;
    const uint32_t plane_dim = width * height;
    const size_t row_stride = static_cast<size_t>(width) * bytes_per_px;
    const uint32_t bytes_per_row = BytesPerBlock * Common::DivideUp(width, 4U);
    const uint32_t bytes_per_plane = bytes_per_row * Common::DivideUp(height, 4U);

    Common::ThreadWorker& workers{GetThreadWorkers()};

    for (uint32_t z = 0; z < depth; z++) {
        for (uint32_t y = 0; y < height; y += 4) {
            auto compress_row = [z, y, width, height, plane_dim, row_stride, bytes_per_row,
                                 bytes_per_plane, f, data, output]() {
                const bool full_y = (y + 4 <= height);
                uint8_t* const out_row =
                    output.data() + size_t{z} * bytes_per_plane + size_t{y / 4} * bytes_per_row;
                for (uint32_t x = 0; x < width; x += 4) {
                    // Gather 4x4 block of RGBA texels
                    alignas(16) uint8_t input_colors[4][4][4];
                    bool any_alpha = false;

                    if (full_y && x + 4 <= width) {
                        const uint8_t* const block_src =
                            data.data() +
                            (static_cast<size_t>(z) * plane_dim + static_cast<size_t>(y) * width + x) *
                                bytes_per_px;
                        if constexpr (ThresholdAlpha) {
                            any_alpha = GatherInteriorBlockThresholdAlpha(
                                block_src, row_stride, reinterpret_cast<uint8_t*>(input_colors));
                        } else {
                            for (uint32_t j = 0; j < 4; ++j) {
                                memcpy(input_colors[j], block_src + j * row_stride, 16);
                            }
                        }
                    } else {
                        for (uint32_t j = 0; j < 4; j++) {
                            for (uint32_t i = 0; i < 4; i++) {
                                const size_t coord =
                                    (static_cast<size_t>(z) * plane_dim +
                                     static_cast<size_t>(y + j) * width + (x + i)) *
                                    bytes_per_px;

                                if ((x + i < width) && (y + j < height)) {
                                    if constexpr (ThresholdAlpha) {
                                        if (data[coord + 3] >= alpha_threshold) {
                                            input_colors[j][i][0] = data[coord + 0];
                                            input_colors[j][i][1] = data[coord + 1];
                                            input_colors[j][i][2] = data[coord + 2];
                                            input_colors[j][i][3] = 255;
                                        } else {
                                            any_alpha = true;
                                            memset(input_colors[j][i], 0, bytes_per_px);
                                        }
                                    } else {
                                        memcpy(input_colors[j][i], &data[coord], bytes_per_px);
                                    }
                                } else {
                                    memset(input_colors[j][i], 0, bytes_per_px);
                                }
                            }
                        }
                    }

                    f(out_row + size_t{x / 4} * BytesPerBlock,
                      reinterpret_cast<uint8_t*>(input_colors), any_alpha);
                }
            };
            workers.QueueWork(std::move(compress_row));
        }
        workers.WaitForRequests();
    }
}

void CompressBC1(std::span<const uint8_t> data, uint32_t width, uint32_t height, uint32_t depth,
                 std::span<uint8_t> output) {
    CompressBCN<8, true>(data, width, height, depth, output,
                         [](uint8_t* block_output, const uint8_t* block_input, bool any_alpha) {
                             stb_compress_bc1_block(block_output, block_input, any_alpha,
                                                    STB_DXT_NORMAL);
                         });
}

void CompressBC3(std::span<const uint8_t> data, uint32_t width, uint32_t height, uint32_t depth,
                 std::span<uint8_t> output) {
    CompressBCN<16, false>(data, width, height, depth, output,
                           [](uint8_t* block_output, const uint8_t* block_input, bool any_alpha) {
                               stb_compress_bc3_block(block_output, block_input, STB_DXT_NORMAL);
                           });
}

} // namespace Tegra::Texture::BCN
