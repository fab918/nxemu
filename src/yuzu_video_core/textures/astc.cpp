// SPDX-FileCopyrightText: 2016 The University of North Carolina at Chapel Hill
// SPDX-License-Identifier: Apache-2.0

// Please send all BUG REPORTS to <pavel@cs.unc.edu>.
// <http://gamma.cs.unc.edu/FasTC/>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstring>
#include <span>
#include <vector>

#include <boost/container/static_vector.hpp>

#include "common/alignment.h"
#include <array>
#include <cstdint>
#include "common/polyfill_ranges.h"
#include "yuzu_video_core/textures/astc.h"
#include "yuzu_video_core/textures/workers.h"

#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
#include <arm_neon.h>
#elif (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
#include "yuzu_common/simd_x64.h"
#endif

namespace {
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
#if defined(_MSC_VER) && !defined(__clang__)
#define NXEMU_ASTC_TARGET(isa) __declspec(noinline)
#else
#define NXEMU_ASTC_TARGET(isa) __attribute__((target(isa), noinline))
#endif

NXEMU_ASTC_TARGET("ssse3")
void Reverse128BitsSsse3(const uint8_t* src, uint8_t* dst) noexcept {
    const __m128i lut = _mm_setr_epi8(0x0, 0x8, 0x4, 0xC, 0x2, 0xA, 0x6, 0xE, 0x1, 0x9, 0x5, 0xD,
                                      0x3, 0xB, 0x7, 0xF);
    const __m128i rev = _mm_setr_epi8(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    const __m128i mask0f = _mm_set1_epi8(0x0F);
    const __m128i v = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src)), rev);
    const __m128i lo = _mm_shuffle_epi8(lut, _mm_and_si128(v, mask0f));
    const __m128i hi = _mm_shuffle_epi8(lut, _mm_and_si128(_mm_srli_epi16(v, 4), mask0f));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst), _mm_or_si128(_mm_slli_epi16(lo, 4), hi));
}

NXEMU_ASTC_TARGET("sse4.1")
uint32_t InterpolateSinglePartSse41(const int32_t base[4], const int32_t diff[4],
                                    const uint32_t* w0, const uint32_t* w1,
                                    uint32_t second_plane_channel, uint32_t count,
                                    uint32_t* out) noexcept {
    const __m128i ba = _mm_set1_epi32(base[0]);
    const __m128i br = _mm_set1_epi32(base[1]);
    const __m128i bg = _mm_set1_epi32(base[2]);
    const __m128i bb = _mm_set1_epi32(base[3]);
    const __m128i da = _mm_set1_epi32(diff[0]);
    const __m128i dr = _mm_set1_epi32(diff[1]);
    const __m128i dg = _mm_set1_epi32(diff[2]);
    const __m128i db = _mm_set1_epi32(diff[3]);
    uint32_t t = 0;
    if (second_plane_channel >= 4) {
        for (; t + 4 <= count; t += 4) {
            const __m128i w = _mm_loadu_si128(reinterpret_cast<const __m128i*>(w0 + t));
            const __m128i a = _mm_srli_epi32(_mm_add_epi32(ba, _mm_mullo_epi32(da, w)), 14);
            const __m128i r = _mm_srli_epi32(_mm_add_epi32(br, _mm_mullo_epi32(dr, w)), 14);
            const __m128i g = _mm_srli_epi32(_mm_add_epi32(bg, _mm_mullo_epi32(dg, w)), 14);
            const __m128i b = _mm_srli_epi32(_mm_add_epi32(bb, _mm_mullo_epi32(db, w)), 14);
            const __m128i packed = _mm_or_si128(
                _mm_or_si128(r, _mm_slli_epi32(g, 8)),
                _mm_or_si128(_mm_slli_epi32(b, 16), _mm_slli_epi32(a, 24)));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + t), packed);
        }
    } else {
        for (; t + 4 <= count; t += 4) {
            const __m128i vw0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(w0 + t));
            const __m128i vw1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(w1 + t));
            const __m128i wa = second_plane_channel == 0 ? vw1 : vw0;
            const __m128i wr = second_plane_channel == 1 ? vw1 : vw0;
            const __m128i wg = second_plane_channel == 2 ? vw1 : vw0;
            const __m128i wb = second_plane_channel == 3 ? vw1 : vw0;
            const __m128i a = _mm_srli_epi32(_mm_add_epi32(ba, _mm_mullo_epi32(da, wa)), 14);
            const __m128i r = _mm_srli_epi32(_mm_add_epi32(br, _mm_mullo_epi32(dr, wr)), 14);
            const __m128i g = _mm_srli_epi32(_mm_add_epi32(bg, _mm_mullo_epi32(dg, wg)), 14);
            const __m128i b = _mm_srli_epi32(_mm_add_epi32(bb, _mm_mullo_epi32(db, wb)), 14);
            const __m128i packed = _mm_or_si128(
                _mm_or_si128(r, _mm_slli_epi32(g, 8)),
                _mm_or_si128(_mm_slli_epi32(b, 16), _mm_slli_epi32(a, 24)));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + t), packed);
        }
    }
    return t;
}

NXEMU_ASTC_TARGET("avx2")
uint32_t InterpolateSinglePartAvx2(const int32_t base[4], const int32_t diff[4],
                                   const uint32_t* w0, const uint32_t* w1,
                                   uint32_t second_plane_channel, uint32_t count,
                                   uint32_t* out) noexcept {
    const __m256i ba = _mm256_set1_epi32(base[0]);
    const __m256i br = _mm256_set1_epi32(base[1]);
    const __m256i bg = _mm256_set1_epi32(base[2]);
    const __m256i bb = _mm256_set1_epi32(base[3]);
    const __m256i da = _mm256_set1_epi32(diff[0]);
    const __m256i dr = _mm256_set1_epi32(diff[1]);
    const __m256i dg = _mm256_set1_epi32(diff[2]);
    const __m256i db = _mm256_set1_epi32(diff[3]);
    uint32_t t = 0;
    if (second_plane_channel >= 4) {
        for (; t + 8 <= count; t += 8) {
            const __m256i w = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w0 + t));
            const __m256i a = _mm256_srli_epi32(_mm256_add_epi32(ba, _mm256_mullo_epi32(da, w)), 14);
            const __m256i r = _mm256_srli_epi32(_mm256_add_epi32(br, _mm256_mullo_epi32(dr, w)), 14);
            const __m256i g = _mm256_srli_epi32(_mm256_add_epi32(bg, _mm256_mullo_epi32(dg, w)), 14);
            const __m256i b = _mm256_srli_epi32(_mm256_add_epi32(bb, _mm256_mullo_epi32(db, w)), 14);
            const __m256i packed = _mm256_or_si256(
                _mm256_or_si256(r, _mm256_slli_epi32(g, 8)),
                _mm256_or_si256(_mm256_slli_epi32(b, 16), _mm256_slli_epi32(a, 24)));
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + t), packed);
        }
    } else {
        for (; t + 8 <= count; t += 8) {
            const __m256i vw0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w0 + t));
            const __m256i vw1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w1 + t));
            const __m256i wa = second_plane_channel == 0 ? vw1 : vw0;
            const __m256i wr = second_plane_channel == 1 ? vw1 : vw0;
            const __m256i wg = second_plane_channel == 2 ? vw1 : vw0;
            const __m256i wb = second_plane_channel == 3 ? vw1 : vw0;
            const __m256i a = _mm256_srli_epi32(_mm256_add_epi32(ba, _mm256_mullo_epi32(da, wa)), 14);
            const __m256i r = _mm256_srli_epi32(_mm256_add_epi32(br, _mm256_mullo_epi32(dr, wr)), 14);
            const __m256i g = _mm256_srli_epi32(_mm256_add_epi32(bg, _mm256_mullo_epi32(dg, wg)), 14);
            const __m256i b = _mm256_srli_epi32(_mm256_add_epi32(bb, _mm256_mullo_epi32(db, wb)), 14);
            const __m256i packed = _mm256_or_si256(
                _mm256_or_si256(r, _mm256_slli_epi32(g, 8)),
                _mm256_or_si256(_mm256_slli_epi32(b, 16), _mm256_slli_epi32(a, 24)));
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + t), packed);
        }
    }
    _mm256_zeroupper();
    return t;
}
#undef NXEMU_ASTC_TARGET
#endif
} // namespace

class InputBitStream {
public:
    explicit InputBitStream(std::span<const uint8_t> data, size_t start_offset = 0)
        : total_bits{data.size() * 8}, bit_pos{start_offset % 8} {
        if (data.size() <= 16) {
            uint8_t buf[16]{};
            std::memcpy(buf, data.data(), data.size());
            std::memcpy(&lo, buf, 8);
            std::memcpy(&hi, buf + 8, 8);
        } else {
            overflow_data = data;
        }
    }

    size_t GetBitsRead() const noexcept {
        return bits_read;
    }

    bool ReadBit() noexcept {
        return ReadBits<1>() != 0;
    }

    uint32_t ReadBits(std::size_t nBits) noexcept {
        if (nBits == 0 || bits_read >= total_bits) {
            return 0;
        }
        const size_t avail = total_bits - bits_read;
        const size_t take = nBits < avail ? nBits : avail;
        uint32_t ret = 0;
        if (overflow_data.empty()) {
            const size_t p = bit_pos;
            uint64_t word;
            if (p < 64) {
                word = (lo >> p) | (p ? (hi << (64 - p)) : 0ULL);
            } else {
                word = hi >> (p - 64);
            }
            const uint64_t mask = take >= 64 ? ~0ULL : ((uint64_t{1} << take) - 1);
            ret = static_cast<uint32_t>(word & mask);
        } else {
            for (std::size_t i = 0; i < take; ++i) {
                const size_t p = bit_pos + i;
                ret |= static_cast<uint32_t>((overflow_data[p >> 3] >> (p & 7)) & 1u) << i;
            }
        }
        bit_pos += take;
        bits_read += take;
        return ret;
    }

    template <std::size_t nBits>
    uint32_t ReadBits() noexcept {
        return ReadBits(nBits);
    }

private:
    uint64_t lo = 0;
    uint64_t hi = 0;
    std::span<const uint8_t> overflow_data{};
    size_t total_bits = 0;
    size_t bit_pos = 0;
    size_t bits_read = 0;
};

class OutputBitStream {
public:
    constexpr explicit OutputBitStream(uint8_t* ptr, std::size_t bits = 0, std::size_t start_offset = 0)
        : cur_byte{ptr}, num_bits{bits}, next_bit{start_offset % 8} {}

    constexpr std::size_t GetBitsWritten() const {
        return bits_written;
    }

    constexpr void WriteBitsR(uint32_t val, uint32_t nBits) {
        for (uint32_t i = 0; i < nBits; i++) {
            WriteBit((val >> (nBits - i - 1)) & 1);
        }
    }

    constexpr void WriteBits(uint32_t val, uint32_t nBits) {
        for (uint32_t i = 0; i < nBits; i++) {
            WriteBit((val >> i) & 1);
        }
    }

private:
    constexpr void WriteBit(bool b) {
        if (bits_written >= num_bits) {
            return;
        }

        const uint32_t mask = 1 << next_bit++;

        // clear the bit
        *cur_byte &= static_cast<uint8_t>(~mask);

        // Write the bit, if necessary
        if (b)
            *cur_byte |= static_cast<uint8_t>(mask);

        // Next byte?
        if (next_bit >= 8) {
            cur_byte += 1;
            next_bit = 0;
        }
    }

    uint8_t* cur_byte;
    std::size_t num_bits;
    std::size_t bits_written = 0;
    std::size_t next_bit = 0;
};

template <typename IntType>
class Bits {
public:
    explicit Bits(const IntType& v) : m_Bits(v) {}

    Bits(const Bits&) = delete;
    Bits& operator=(const Bits&) = delete;

    uint8_t operator[](uint32_t bitPos) const {
        return static_cast<uint8_t>((m_Bits >> bitPos) & 1);
    }

    IntType operator()(uint32_t start, uint32_t end) const {
        if (start == end) {
            return (*this)[start];
        } else if (start > end) {
            uint32_t t = start;
            start = end;
            end = t;
        }

        uint64_t mask = (1 << (end - start + 1)) - 1;
        return (m_Bits >> start) & static_cast<IntType>(mask);
    }

private:
    const IntType& m_Bits;
};

enum class IntegerEncoding { JustBits, Quint, Trit };

struct IntegerEncodedValue {
    constexpr IntegerEncodedValue() = default;

    constexpr IntegerEncodedValue(IntegerEncoding encoding_, uint32_t num_bits_)
        : encoding{encoding_}, num_bits{num_bits_} {}

    constexpr bool MatchesEncoding(const IntegerEncodedValue& other) const {
        return encoding == other.encoding && num_bits == other.num_bits;
    }

    // Returns the number of bits required to encode num_vals values.
    uint32_t GetBitLength(uint32_t num_vals) const {
        uint32_t total_bits = num_bits * num_vals;
        if (encoding == IntegerEncoding::Trit) {
            total_bits += (num_vals * 8 + 4) / 5;
        } else if (encoding == IntegerEncoding::Quint) {
            total_bits += (num_vals * 7 + 2) / 3;
        }
        return total_bits;
    }

    IntegerEncoding encoding{};
    uint32_t num_bits = 0;
    uint32_t bit_value = 0;
    union {
        uint32_t quint_value = 0;
        uint32_t trit_value;
    };
};

// Returns a new instance of this struct that corresponds to the
// can take no more than mav_value values
static constexpr IntegerEncodedValue CreateEncoding(uint32_t mav_value) {
    while (mav_value > 0) {
        uint32_t check = mav_value + 1;

        // Is mav_value a power of two?
        if (!(check & (check - 1))) {
            return IntegerEncodedValue(IntegerEncoding::JustBits, std::popcount(mav_value));
        }

        // Is mav_value of the type 3*2^n - 1?
        if ((check % 3 == 0) && !((check / 3) & ((check / 3) - 1))) {
            return IntegerEncodedValue(IntegerEncoding::Trit, std::popcount(check / 3 - 1));
        }

        // Is mav_value of the type 5*2^n - 1?
        if ((check % 5 == 0) && !((check / 5) & ((check / 5) - 1))) {
            return IntegerEncodedValue(IntegerEncoding::Quint, std::popcount(check / 5 - 1));
        }

        // Apparently it can't be represented with a bounded integer sequence...
        // just iterate.
        mav_value--;
    }
    return IntegerEncodedValue(IntegerEncoding::JustBits, 0);
}

static constexpr std::array<IntegerEncodedValue, 256> MakeEncodedValues() {
    std::array<IntegerEncodedValue, 256> encodings{};
    for (std::size_t i = 0; i < encodings.size(); ++i) {
        encodings[i] = CreateEncoding(static_cast<uint32_t>(i));
    }
    return encodings;
}

static constexpr std::array<IntegerEncodedValue, 256> ASTC_ENCODINGS_VALUES = MakeEncodedValues();

namespace Tegra::Texture::ASTC {
using IntegerEncodedVector = boost::container::static_vector<
    IntegerEncodedValue, 256,
    boost::container::static_vector_options<
        boost::container::inplace_alignment<alignof(IntegerEncodedValue)>,
        boost::container::throw_on_overflow<false>>::type>;

static void DecodeTritBlock(InputBitStream& bits, IntegerEncodedVector& result, uint32_t nBitsPerValue) {
    // Implement the algorithm in section C.2.12
    std::array<uint32_t, 5> m;
    std::array<uint32_t, 5> t;
    uint32_t T;

    // Read the trit encoded block according to
    // table C.2.14
    m[0] = bits.ReadBits(nBitsPerValue);
    T = bits.ReadBits<2>();
    m[1] = bits.ReadBits(nBitsPerValue);
    T |= bits.ReadBits<2>() << 2;
    m[2] = bits.ReadBits(nBitsPerValue);
    T |= bits.ReadBit() << 4;
    m[3] = bits.ReadBits(nBitsPerValue);
    T |= bits.ReadBits<2>() << 5;
    m[4] = bits.ReadBits(nBitsPerValue);
    T |= bits.ReadBit() << 7;

    uint32_t C = 0;

    Bits<uint32_t> Tb(T);
    if (Tb(2, 4) == 7) {
        C = (Tb(5, 7) << 2) | Tb(0, 1);
        t[4] = t[3] = 2;
    } else {
        C = Tb(0, 4);
        if (Tb(5, 6) == 3) {
            t[4] = 2;
            t[3] = Tb[7];
        } else {
            t[4] = Tb[7];
            t[3] = Tb(5, 6);
        }
    }

    Bits<uint32_t> Cb(C);
    if (Cb(0, 1) == 3) {
        t[2] = 2;
        t[1] = Cb[4];
        t[0] = (Cb[3] << 1) | (Cb[2] & ~Cb[3]);
    } else if (Cb(2, 3) == 3) {
        t[2] = 2;
        t[1] = 2;
        t[0] = Cb(0, 1);
    } else {
        t[2] = Cb[4];
        t[1] = Cb(2, 3);
        t[0] = (Cb[1] << 1) | (Cb[0] & ~Cb[1]);
    }

    for (std::size_t i = 0; i < 5; ++i) {
        IntegerEncodedValue& val = result.emplace_back(IntegerEncoding::Trit, nBitsPerValue);
        val.bit_value = m[i];
        val.trit_value = t[i];
    }
}

static void DecodeQuintBlock(InputBitStream& bits, IntegerEncodedVector& result,
                             uint32_t nBitsPerValue) {
    // Implement the algorithm in section C.2.12
    uint32_t m[3];
    uint32_t q[3];
    uint32_t Q;

    // Read the trit encoded block according to
    // table C.2.15
    m[0] = bits.ReadBits(nBitsPerValue);
    Q = bits.ReadBits<3>();
    m[1] = bits.ReadBits(nBitsPerValue);
    Q |= bits.ReadBits<2>() << 3;
    m[2] = bits.ReadBits(nBitsPerValue);
    Q |= bits.ReadBits<2>() << 5;

    Bits<uint32_t> Qb(Q);
    if (Qb(1, 2) == 3 && Qb(5, 6) == 0) {
        q[0] = q[1] = 4;
        q[2] = (Qb[0] << 2) | ((Qb[4] & ~Qb[0]) << 1) | (Qb[3] & ~Qb[0]);
    } else {
        uint32_t C = 0;
        if (Qb(1, 2) == 3) {
            q[2] = 4;
            C = (Qb(3, 4) << 3) | ((~Qb(5, 6) & 3) << 1) | Qb[0];
        } else {
            q[2] = Qb(5, 6);
            C = Qb(0, 4);
        }

        Bits<uint32_t> Cb(C);
        if (Cb(0, 2) == 5) {
            q[1] = 4;
            q[0] = Cb(3, 4);
        } else {
            q[1] = Cb(3, 4);
            q[0] = Cb(0, 2);
        }
    }

    for (std::size_t i = 0; i < 3; ++i) {
        IntegerEncodedValue& val = result.emplace_back(IntegerEncoding::Quint, nBitsPerValue);
        val.bit_value = m[i];
        val.quint_value = q[i];
    }
}

// Fills result with the values that are encoded in the given
// bitstream. We must know beforehand what the maximum possible
// value is, and how many values we're decoding.
static void DecodeIntegerSequence(IntegerEncodedVector& result, InputBitStream& bits, uint32_t maxRange,
                                  uint32_t nValues) {
    // Determine encoding parameters
    IntegerEncodedValue val = ASTC_ENCODINGS_VALUES[maxRange];

    // Start decoding
    uint32_t nValsDecoded = 0;
    while (nValsDecoded < nValues) {
        switch (val.encoding) {
        case IntegerEncoding::Quint:
            DecodeQuintBlock(bits, result, val.num_bits);
            nValsDecoded += 3;
            break;

        case IntegerEncoding::Trit:
            DecodeTritBlock(bits, result, val.num_bits);
            nValsDecoded += 5;
            break;

        case IntegerEncoding::JustBits:
            val.bit_value = bits.ReadBits(val.num_bits);
            result.push_back(val);
            nValsDecoded++;
            break;
        }
    }
}

struct TexelWeightParams {
    uint32_t m_Width = 0;
    uint32_t m_Height = 0;
    bool m_bDualPlane = false;
    uint32_t m_MaxWeight = 0;
    bool m_bError = false;
    bool m_bVoidExtentLDR = false;
    bool m_bVoidExtentHDR = false;

    uint32_t GetPackedBitSize() const {
        // How many indices do we have?
        uint32_t nIdxs = m_Height * m_Width;
        if (m_bDualPlane) {
            nIdxs *= 2;
        }

        return ASTC_ENCODINGS_VALUES[m_MaxWeight].GetBitLength(nIdxs);
    }

    uint32_t GetNumWeightValues() const {
        uint32_t ret = m_Width * m_Height;
        if (m_bDualPlane) {
            ret *= 2;
        }
        return ret;
    }
};

static TexelWeightParams DecodeBlockInfo(InputBitStream& strm) {
    TexelWeightParams params;

    // Read the entire block mode all at once
    uint16_t modeBits = static_cast<uint16_t>(strm.ReadBits<11>());

    // Does this match the void extent block mode?
    if ((modeBits & 0x01FF) == 0x1FC) {
        if (modeBits & 0x200) {
            params.m_bVoidExtentHDR = true;
        } else {
            params.m_bVoidExtentLDR = true;
        }

        // Next two bits must be one.
        if (!(modeBits & 0x400) || !strm.ReadBit()) {
            params.m_bError = true;
        }

        return params;
    }

    // First check if the last four bits are zero
    if ((modeBits & 0xF) == 0) {
        params.m_bError = true;
        return params;
    }

    // If the last two bits are zero, then if bits
    // [6-8] are all ones, this is also reserved.
    if ((modeBits & 0x3) == 0 && (modeBits & 0x1C0) == 0x1C0) {
        params.m_bError = true;
        return params;
    }

    // Otherwise, there is no error... Figure out the layout
    // of the block mode. Layout is determined by a number
    // between 0 and 9 corresponding to table C.2.8 of the
    // ASTC spec.
    uint32_t layout = 0;

    if ((modeBits & 0x1) || (modeBits & 0x2)) {
        // layout is in [0-4]
        if (modeBits & 0x8) {
            // layout is in [2-4]
            if (modeBits & 0x4) {
                // layout is in [3-4]
                if (modeBits & 0x100) {
                    layout = 4;
                } else {
                    layout = 3;
                }
            } else {
                layout = 2;
            }
        } else {
            // layout is in [0-1]
            if (modeBits & 0x4) {
                layout = 1;
            } else {
                layout = 0;
            }
        }
    } else {
        // layout is in [5-9]
        if (modeBits & 0x100) {
            // layout is in [7-9]
            if (modeBits & 0x80) {
                // layout is in [7-8]
                assert((modeBits & 0x40) == 0U);
                if (modeBits & 0x20) {
                    layout = 8;
                } else {
                    layout = 7;
                }
            } else {
                layout = 9;
            }
        } else {
            // layout is in [5-6]
            if (modeBits & 0x80) {
                layout = 6;
            } else {
                layout = 5;
            }
        }
    }

    assert(layout < 10);

    // Determine R
    uint32_t R = !!(modeBits & 0x10);
    if (layout < 5) {
        R |= (modeBits & 0x3) << 1;
    } else {
        R |= (modeBits & 0xC) >> 1;
    }
    assert(2 <= R && R <= 7);

    // Determine width & height
    switch (layout) {
    case 0: {
        uint32_t A = (modeBits >> 5) & 0x3;
        uint32_t B = (modeBits >> 7) & 0x3;
        params.m_Width = B + 4;
        params.m_Height = A + 2;
        break;
    }

    case 1: {
        uint32_t A = (modeBits >> 5) & 0x3;
        uint32_t B = (modeBits >> 7) & 0x3;
        params.m_Width = B + 8;
        params.m_Height = A + 2;
        break;
    }

    case 2: {
        uint32_t A = (modeBits >> 5) & 0x3;
        uint32_t B = (modeBits >> 7) & 0x3;
        params.m_Width = A + 2;
        params.m_Height = B + 8;
        break;
    }

    case 3: {
        uint32_t A = (modeBits >> 5) & 0x3;
        uint32_t B = (modeBits >> 7) & 0x1;
        params.m_Width = A + 2;
        params.m_Height = B + 6;
        break;
    }

    case 4: {
        uint32_t A = (modeBits >> 5) & 0x3;
        uint32_t B = (modeBits >> 7) & 0x1;
        params.m_Width = B + 2;
        params.m_Height = A + 2;
        break;
    }

    case 5: {
        uint32_t A = (modeBits >> 5) & 0x3;
        params.m_Width = 12;
        params.m_Height = A + 2;
        break;
    }

    case 6: {
        uint32_t A = (modeBits >> 5) & 0x3;
        params.m_Width = A + 2;
        params.m_Height = 12;
        break;
    }

    case 7: {
        params.m_Width = 6;
        params.m_Height = 10;
        break;
    }

    case 8: {
        params.m_Width = 10;
        params.m_Height = 6;
        break;
    }

    case 9: {
        uint32_t A = (modeBits >> 5) & 0x3;
        uint32_t B = (modeBits >> 9) & 0x3;
        params.m_Width = A + 6;
        params.m_Height = B + 6;
        break;
    }

    default:
        assert(false && "Don't know this layout...");
        params.m_bError = true;
        break;
    }

    // Determine whether or not we're using dual planes
    // and/or high precision layouts.
    bool D = (layout != 9) && (modeBits & 0x400);
    bool H = (layout != 9) && (modeBits & 0x200);

    if (H) {
        const uint32_t maxWeights[6] = {9, 11, 15, 19, 23, 31};
        params.m_MaxWeight = maxWeights[R - 2];
    } else {
        const uint32_t maxWeights[6] = {1, 2, 3, 4, 5, 7};
        params.m_MaxWeight = maxWeights[R - 2];
    }

    params.m_bDualPlane = D;

    return params;
}

// Replicates low num_bits such that [(to_bit - 1):(to_bit - 1 - from_bit)]
// is the same as [(num_bits - 1):0] and repeats all the way down.
template <typename IntType>
static constexpr IntType Replicate(IntType val, uint32_t num_bits, uint32_t to_bit) {
    if (num_bits == 0 || to_bit == 0) {
        return 0;
    }
    const IntType v = val & static_cast<IntType>((1 << num_bits) - 1);
    IntType res = v;
    uint32_t reslen = num_bits;
    while (reslen < to_bit) {
        uint32_t comp = 0;
        if (num_bits > to_bit - reslen) {
            uint32_t newshift = to_bit - reslen;
            comp = num_bits - newshift;
            num_bits = newshift;
        }
        res = static_cast<IntType>(res << num_bits);
        res = static_cast<IntType>(res | (v >> comp));
        reslen += num_bits;
    }
    return res;
}

static constexpr std::size_t NumReplicateEntries(uint32_t num_bits) {
    return std::size_t(1) << num_bits;
}

template <typename IntType, uint32_t num_bits, uint32_t to_bit>
static constexpr std::array<IntType, NumReplicateEntries(num_bits)> MakeReplicateTable() {
    std::array<IntType, NumReplicateEntries(num_bits)> table{};
    for (IntType value = 0; value < static_cast<IntType>(std::size(table)); ++value) {
        table[value] = Replicate(value, num_bits, to_bit);
    }
    return table;
}

static constexpr std::array<uint32_t, 256> REPLICATE_BYTE_TO_16_TABLE = MakeReplicateTable<uint32_t, 8, 16>();
static constexpr uint32_t ReplicateByteTo16(std::size_t value) {
    return REPLICATE_BYTE_TO_16_TABLE[value];
}

static constexpr std::array<uint32_t, 2> REPLICATE_BIT_TO_7_TABLE = MakeReplicateTable<uint32_t, 1, 7>();
static constexpr uint32_t ReplicateBitTo7(std::size_t value) {
    return REPLICATE_BIT_TO_7_TABLE[value];
}

static constexpr std::array<uint32_t, 2> REPLICATE_BIT_TO_9_TABLE = MakeReplicateTable<uint32_t, 1, 9>();
static constexpr uint32_t ReplicateBitTo9(std::size_t value) {
    return REPLICATE_BIT_TO_9_TABLE[value];
}

static constexpr std::array<uint32_t, 2> REPLICATE_1_BIT_TO_8_TABLE = MakeReplicateTable<uint32_t, 1, 8>();
static constexpr std::array<uint32_t, 4> REPLICATE_2_BIT_TO_8_TABLE = MakeReplicateTable<uint32_t, 2, 8>();
static constexpr std::array<uint32_t, 8> REPLICATE_3_BIT_TO_8_TABLE = MakeReplicateTable<uint32_t, 3, 8>();
static constexpr std::array<uint32_t, 16> REPLICATE_4_BIT_TO_8_TABLE = MakeReplicateTable<uint32_t, 4, 8>();
static constexpr std::array<uint32_t, 32> REPLICATE_5_BIT_TO_8_TABLE = MakeReplicateTable<uint32_t, 5, 8>();
static constexpr std::array<uint32_t, 64> REPLICATE_6_BIT_TO_8_TABLE = MakeReplicateTable<uint32_t, 6, 8>();
static constexpr std::array<uint32_t, 128> REPLICATE_7_BIT_TO_8_TABLE = MakeReplicateTable<uint32_t, 7, 8>();
static constexpr std::array<uint32_t, 256> REPLICATE_8_BIT_TO_8_TABLE = MakeReplicateTable<uint32_t, 8, 8>();
/// Use a precompiled table with the most common usages, if it's not in the expected range, fallback
/// to the runtime implementation
static constexpr uint32_t FastReplicateTo8(uint32_t value, uint32_t num_bits) {
    switch (num_bits) {
    case 1:
        return REPLICATE_1_BIT_TO_8_TABLE[value];
    case 2:
        return REPLICATE_2_BIT_TO_8_TABLE[value];
    case 3:
        return REPLICATE_3_BIT_TO_8_TABLE[value];
    case 4:
        return REPLICATE_4_BIT_TO_8_TABLE[value];
    case 5:
        return REPLICATE_5_BIT_TO_8_TABLE[value];
    case 6:
        return REPLICATE_6_BIT_TO_8_TABLE[value];
    case 7:
        return REPLICATE_7_BIT_TO_8_TABLE[value];
    case 8:
        return REPLICATE_8_BIT_TO_8_TABLE[value];
    default:
        return Replicate(value, num_bits, 8);
    }
}

static constexpr std::array<uint32_t, 2> REPLICATE_1_BIT_TO_6_TABLE = MakeReplicateTable<uint32_t, 1, 6>();
static constexpr std::array<uint32_t, 4> REPLICATE_2_BIT_TO_6_TABLE = MakeReplicateTable<uint32_t, 2, 6>();
static constexpr std::array<uint32_t, 8> REPLICATE_3_BIT_TO_6_TABLE = MakeReplicateTable<uint32_t, 3, 6>();
static constexpr std::array<uint32_t, 16> REPLICATE_4_BIT_TO_6_TABLE = MakeReplicateTable<uint32_t, 4, 6>();
static constexpr std::array<uint32_t, 32> REPLICATE_5_BIT_TO_6_TABLE = MakeReplicateTable<uint32_t, 5, 6>();
static constexpr uint32_t FastReplicateTo6(uint32_t value, uint32_t num_bits) {
    switch (num_bits) {
    case 1:
        return REPLICATE_1_BIT_TO_6_TABLE[value];
    case 2:
        return REPLICATE_2_BIT_TO_6_TABLE[value];
    case 3:
        return REPLICATE_3_BIT_TO_6_TABLE[value];
    case 4:
        return REPLICATE_4_BIT_TO_6_TABLE[value];
    case 5:
        return REPLICATE_5_BIT_TO_6_TABLE[value];
    default:
        return Replicate(value, num_bits, 6);
    }
}

class Pixel {
protected:
    using ChannelType = int16_t;
    uint8_t m_BitDepth[4] = {8, 8, 8, 8};
    int16_t color[4] = {};

public:
    Pixel() = default;
    Pixel(uint32_t a, uint32_t r, uint32_t g, uint32_t b, uint32_t bitDepth = 8)
        : m_BitDepth{uint8_t(bitDepth), uint8_t(bitDepth), uint8_t(bitDepth), uint8_t(bitDepth)},
          color{static_cast<ChannelType>(a), static_cast<ChannelType>(r),
                static_cast<ChannelType>(g), static_cast<ChannelType>(b)} {}

    // Changes the depth of each pixel. This scales the values to
    // the appropriate bit depth by either truncating the least
    // significant bits when going from larger to smaller bit depth
    // or by repeating the most significant bits when going from
    // smaller to larger bit depths.
    void ChangeBitDepth() {
        for (uint32_t i = 0; i < 4; i++) {
            Component(i) = ChangeBitDepth(Component(i), m_BitDepth[i]);
            m_BitDepth[i] = 8;
        }
    }

    template <typename IntType>
    static float ConvertChannelToFloat(IntType channel, uint8_t bitDepth) {
        float denominator = static_cast<float>((1 << bitDepth) - 1);
        return static_cast<float>(channel) / denominator;
    }

    // Changes the bit depth of a single component. See the comment
    // above for how we do this.
    static ChannelType ChangeBitDepth(Pixel::ChannelType val, uint8_t oldDepth) {
        assert(oldDepth <= 8);

        if (oldDepth == 8) {
            // Do nothing
            return val;
        } else if (oldDepth == 0) {
            return static_cast<ChannelType>((1 << 8) - 1);
        } else if (8 > oldDepth) {
            return static_cast<ChannelType>(FastReplicateTo8(static_cast<uint32_t>(val), oldDepth));
        } else {
            // oldDepth > newDepth
            const uint8_t bitsWasted = static_cast<uint8_t>(oldDepth - 8);
            uint16_t v = static_cast<uint16_t>(val);
            v = static_cast<uint16_t>((v + (1 << (bitsWasted - 1))) >> bitsWasted);
            v = ::std::min<uint16_t>(::std::max<uint16_t>(0, v), static_cast<uint16_t>((1 << 8) - 1));
            return static_cast<uint8_t>(v);
        }

        assert(false && "We shouldn't get here.");
        return 0;
    }

    const ChannelType& A() const {
        return color[0];
    }
    ChannelType& A() {
        return color[0];
    }
    const ChannelType& R() const {
        return color[1];
    }
    ChannelType& R() {
        return color[1];
    }
    const ChannelType& G() const {
        return color[2];
    }
    ChannelType& G() {
        return color[2];
    }
    const ChannelType& B() const {
        return color[3];
    }
    ChannelType& B() {
        return color[3];
    }
    const ChannelType& Component(uint32_t idx) const {
        return color[idx];
    }
    ChannelType& Component(uint32_t idx) {
        return color[idx];
    }

    void GetBitDepth(uint8_t (&outDepth)[4]) const {
        for (int32_t i = 0; i < 4; i++) {
            outDepth[i] = m_BitDepth[i];
        }
    }

    // Take all of the components, transform them to their 8-bit variants,
    // and then pack each channel into an R8G8B8A8 32-bit integer. We assume
    // that the architecture is little-endian, so the alpha channel will end
    // up in the most-significant byte.
    uint32_t Pack() const {
        Pixel eightBit(*this);
        eightBit.ChangeBitDepth();

        uint32_t r = 0;
        r |= eightBit.A();
        r <<= 8;
        r |= eightBit.B();
        r <<= 8;
        r |= eightBit.G();
        r <<= 8;
        r |= eightBit.R();
        return r;
    }

    // Clamps the pixel to the range [0,255]
    void ClampByte() {
        for (uint32_t i = 0; i < 4; i++) {
            color[i] = (color[i] < 0) ? 0 : ((color[i] > 255) ? 255 : color[i]);
        }
    }

    void MakeOpaque() {
        A() = 255;
    }
};

static void DecodeColorValues(uint32_t* out, std::span<uint8_t> data, const uint32_t* modes, const uint32_t nPartitions,
                              const uint32_t nBitsForColorData) {
    // First figure out how many color values we have
    uint32_t nValues = 0;
    for (uint32_t i = 0; i < nPartitions; i++) {
        nValues += ((modes[i] >> 2) + 1) << 1;
    }

    // Then based on the number of values and the remaining number of bits,
    // figure out the max value for each of them...
    uint32_t range = 256;
    while (--range > 0) {
        IntegerEncodedValue val = ASTC_ENCODINGS_VALUES[range];
        uint32_t bitLength = val.GetBitLength(nValues);
        if (bitLength <= nBitsForColorData) {
            // Find the smallest possible range that matches the given encoding
            while (--range > 0) {
                IntegerEncodedValue newval = ASTC_ENCODINGS_VALUES[range];
                if (!newval.MatchesEncoding(val)) {
                    break;
                }
            }

            // Return to last matching range.
            range++;
            break;
        }
    }

    // We now have enough to decode our integer sequence.
    IntegerEncodedVector decodedColorValues;

    InputBitStream colorStream(data, 0);
    DecodeIntegerSequence(decodedColorValues, colorStream, range, nValues);

    // Once we have the decoded values, we need to dequantize them to the 0-255 range
    // This procedure is outlined in ASTC spec C.2.13
    uint32_t outIdx = 0;
    for (IntegerEncodedVector::iterator itr = decodedColorValues.begin(); itr != decodedColorValues.end(); ++itr) {
        // Have we already decoded all that we need?
        if (outIdx >= nValues) {
            break;
        }

        const IntegerEncodedValue& val = *itr;
        uint32_t bitlen = val.num_bits;
        uint32_t bitval = val.bit_value;

        assert(bitlen >= 1);

        uint32_t A = 0, B = 0, C = 0, D = 0;
        // A is just the lsb replicated 9 times.
        A = ReplicateBitTo9(bitval & 1);

        switch (val.encoding) {
        // Replicate bits
        case IntegerEncoding::JustBits:
            out[outIdx++] = FastReplicateTo8(bitval, bitlen);
            break;

        // Use algorithm in C.2.13
        case IntegerEncoding::Trit: {

            D = val.trit_value;

            switch (bitlen) {
            case 1: {
                C = 204;
            } break;

            case 2: {
                C = 93;
                // B = b000b0bb0
                uint32_t b = (bitval >> 1) & 1;
                B = (b << 8) | (b << 4) | (b << 2) | (b << 1);
            } break;

            case 3: {
                C = 44;
                // B = cb000cbcb
                uint32_t cb = (bitval >> 1) & 3;
                B = (cb << 7) | (cb << 2) | cb;
            } break;

            case 4: {
                C = 22;
                // B = dcb000dcb
                uint32_t dcb = (bitval >> 1) & 7;
                B = (dcb << 6) | dcb;
            } break;

            case 5: {
                C = 11;
                // B = edcb000ed
                uint32_t edcb = (bitval >> 1) & 0xF;
                B = (edcb << 5) | (edcb >> 2);
            } break;

            case 6: {
                C = 5;
                // B = fedcb000f
                uint32_t fedcb = (bitval >> 1) & 0x1F;
                B = (fedcb << 4) | (fedcb >> 4);
            } break;

            default:
                assert(false && "Unsupported trit encoding for color values!");
                break;
            } // switch(bitlen)
        }     // case IntegerEncoding::Trit
        break;

        case IntegerEncoding::Quint: {

            D = val.quint_value;

            switch (bitlen) {
            case 1: {
                C = 113;
            } break;

            case 2: {
                C = 54;
                // B = b0000bb00
                uint32_t b = (bitval >> 1) & 1;
                B = (b << 8) | (b << 3) | (b << 2);
            } break;

            case 3: {
                C = 26;
                // B = cb0000cbc
                uint32_t cb = (bitval >> 1) & 3;
                B = (cb << 7) | (cb << 1) | (cb >> 1);
            } break;

            case 4: {
                C = 13;
                // B = dcb0000dc
                uint32_t dcb = (bitval >> 1) & 7;
                B = (dcb << 6) | (dcb >> 1);
            } break;

            case 5: {
                C = 6;
                // B = edcb0000e
                uint32_t edcb = (bitval >> 1) & 0xF;
                B = (edcb << 5) | (edcb >> 3);
            } break;

            default:
                assert(false && "Unsupported quint encoding for color values!");
                break;
            } // switch(bitlen)
        }     // case IntegerEncoding::Quint
        break;
        } // switch(val.encoding)

        if (val.encoding != IntegerEncoding::JustBits) {
            uint32_t T = D * C + B;
            T ^= A;
            T = (A & 0x80) | (T >> 2);
            out[outIdx++] = T;
        }
    }

    // Make sure that each of our values is in the proper range...
    for (uint32_t i = 0; i < nValues; i++) {
        assert(out[i] <= 255);
    }
}

static uint32_t UnquantizeTexelWeight(const IntegerEncodedValue& val) {
    uint32_t bitval = val.bit_value;
    uint32_t bitlen = val.num_bits;

    uint32_t A = ReplicateBitTo7(bitval & 1);
    uint32_t B = 0, C = 0, D = 0;

    uint32_t result = 0;
    switch (val.encoding) {
    case IntegerEncoding::JustBits:
        result = FastReplicateTo6(bitval, bitlen);
        break;

    case IntegerEncoding::Trit: {
        D = val.trit_value;
        assert(D < 3);

        switch (bitlen) {
        case 0: {
            uint32_t results[3] = {0, 32, 63};
            result = results[D];
        } break;

        case 1: {
            C = 50;
        } break;

        case 2: {
            C = 23;
            uint32_t b = (bitval >> 1) & 1;
            B = (b << 6) | (b << 2) | b;
        } break;

        case 3: {
            C = 11;
            uint32_t cb = (bitval >> 1) & 3;
            B = (cb << 5) | cb;
        } break;

        default:
            assert(false && "Invalid trit encoding for texel weight");
            break;
        }
    } break;

    case IntegerEncoding::Quint: {
        D = val.quint_value;
        assert(D < 5);

        switch (bitlen) {
        case 0: {
            uint32_t results[5] = {0, 16, 32, 47, 63};
            result = results[D];
        } break;

        case 1: {
            C = 28;
        } break;

        case 2: {
            C = 13;
            uint32_t b = (bitval >> 1) & 1;
            B = (b << 6) | (b << 1);
        } break;

        default:
            assert(false && "Invalid quint encoding for texel weight");
            break;
        }
    } break;
    }

    if (val.encoding != IntegerEncoding::JustBits && bitlen > 0) {
        // Decode the value...
        result = D * C + B;
        result ^= A;
        result = (A & 0x20) | (result >> 2);
    }

    assert(result < 64);

    // Change from [0,63] to [0,64]
    if (result > 32) {
        result += 1;
    }

    return result;
}

static void UnquantizeTexelWeights(uint32_t out[2][144], const IntegerEncodedVector& weights,
                                   const TexelWeightParams& params, const uint32_t blockWidth,
                                   const uint32_t blockHeight) {
    uint32_t weightIdx = 0;
    uint32_t unquantized[2][144];

    for (IntegerEncodedVector::const_iterator itr = weights.begin(); itr != weights.end(); ++itr) {
        unquantized[0][weightIdx] = UnquantizeTexelWeight(*itr);

        if (params.m_bDualPlane) {
            ++itr;
            unquantized[1][weightIdx] = UnquantizeTexelWeight(*itr);
            if (itr == weights.end()) {
                break;
            }
        }

        if (++weightIdx >= (params.m_Width * params.m_Height))
            break;
    }

    // Do infill if necessary (Section C.2.18) ...
    uint32_t Ds = (1024 + (blockWidth / 2)) / (blockWidth - 1);
    uint32_t Dt = (1024 + (blockHeight / 2)) / (blockHeight - 1);

    const uint32_t kPlaneScale = params.m_bDualPlane ? 2U : 1U;
    for (uint32_t plane = 0; plane < kPlaneScale; plane++)
        for (uint32_t t = 0; t < blockHeight; t++)
            for (uint32_t s = 0; s < blockWidth; s++) {
                uint32_t cs = Ds * s;
                uint32_t ct = Dt * t;

                uint32_t gs = (cs * (params.m_Width - 1) + 32) >> 6;
                uint32_t gt = (ct * (params.m_Height - 1) + 32) >> 6;

                uint32_t js = gs >> 4;
                uint32_t fs = gs & 0xF;

                uint32_t jt = gt >> 4;
                uint32_t ft = gt & 0x0F;

                uint32_t w11 = (fs * ft + 8) >> 4;
                uint32_t w10 = ft - w11;
                uint32_t w01 = fs - w11;
                uint32_t w00 = 16 - fs - ft + w11;

                uint32_t v0 = js + jt * params.m_Width;

#define FIND_TEXEL(tidx, bidx)                                                                     \
    uint32_t p##bidx = 0;                                                                               \
    do {                                                                                           \
        if ((tidx) < (params.m_Width * params.m_Height)) {                                         \
            p##bidx = unquantized[plane][(tidx)];                                                  \
        }                                                                                          \
    } while (0)

                FIND_TEXEL(v0, 00);
                FIND_TEXEL(v0 + 1, 01);
                FIND_TEXEL(v0 + params.m_Width, 10);
                FIND_TEXEL(v0 + params.m_Width + 1, 11);

#undef FIND_TEXEL

                out[plane][t * blockWidth + s] =
                    (p00 * w00 + p01 * w01 + p10 * w10 + p11 * w11 + 8) >> 4;
            }
}

// Transfers a bit as described in C.2.14
static inline void BitTransferSigned(int& a, int& b) {
    b >>= 1;
    b |= a & 0x80;
    a >>= 1;
    a &= 0x3F;
    if (a & 0x20)
        a -= 0x40;
}

// Adds more precision to the blue channel as described
// in C.2.14
static inline Pixel BlueContract(int32_t a, int32_t r, int32_t g, int32_t b) {
    return Pixel(static_cast<int16_t>(a), static_cast<int16_t>((r + b) >> 1),
                 static_cast<int16_t>((g + b) >> 1), static_cast<int16_t>(b));
}

// Partition selection functions as specified in
// C.2.21
static inline uint32_t hash52(uint32_t p) {
    p ^= p >> 15;
    p -= p << 17;
    p += p << 7;
    p += p << 4;
    p ^= p >> 5;
    p += p << 16;
    p ^= p >> 7;
    p ^= p >> 3;
    p ^= p << 6;
    p ^= p >> 17;
    return p;
}

static uint32_t SelectPartition(int32_t seed, int32_t x, int32_t y, int32_t z, int32_t partitionCount, int32_t smallBlock) {
    if (1 == partitionCount)
        return 0;

    if (smallBlock) {
        x <<= 1;
        y <<= 1;
        z <<= 1;
    }

    seed += (partitionCount - 1) * 1024;

    uint32_t rnum = hash52(static_cast<uint32_t>(seed));
    uint8_t seed1 = static_cast<uint8_t>(rnum & 0xF);
    uint8_t seed2 = static_cast<uint8_t>((rnum >> 4) & 0xF);
    uint8_t seed3 = static_cast<uint8_t>((rnum >> 8) & 0xF);
    uint8_t seed4 = static_cast<uint8_t>((rnum >> 12) & 0xF);
    uint8_t seed5 = static_cast<uint8_t>((rnum >> 16) & 0xF);
    uint8_t seed6 = static_cast<uint8_t>((rnum >> 20) & 0xF);
    uint8_t seed7 = static_cast<uint8_t>((rnum >> 24) & 0xF);
    uint8_t seed8 = static_cast<uint8_t>((rnum >> 28) & 0xF);
    uint8_t seed9 = static_cast<uint8_t>((rnum >> 18) & 0xF);
    uint8_t seed10 = static_cast<uint8_t>((rnum >> 22) & 0xF);
    uint8_t seed11 = static_cast<uint8_t>((rnum >> 26) & 0xF);
    uint8_t seed12 = static_cast<uint8_t>(((rnum >> 30) | (rnum << 2)) & 0xF);

    seed1 = static_cast<uint8_t>(seed1 * seed1);
    seed2 = static_cast<uint8_t>(seed2 * seed2);
    seed3 = static_cast<uint8_t>(seed3 * seed3);
    seed4 = static_cast<uint8_t>(seed4 * seed4);
    seed5 = static_cast<uint8_t>(seed5 * seed5);
    seed6 = static_cast<uint8_t>(seed6 * seed6);
    seed7 = static_cast<uint8_t>(seed7 * seed7);
    seed8 = static_cast<uint8_t>(seed8 * seed8);
    seed9 = static_cast<uint8_t>(seed9 * seed9);
    seed10 = static_cast<uint8_t>(seed10 * seed10);
    seed11 = static_cast<uint8_t>(seed11 * seed11);
    seed12 = static_cast<uint8_t>(seed12 * seed12);

    int32_t sh1, sh2, sh3;
    if (seed & 1) {
        sh1 = (seed & 2) ? 4 : 5;
        sh2 = (partitionCount == 3) ? 6 : 5;
    } else {
        sh1 = (partitionCount == 3) ? 6 : 5;
        sh2 = (seed & 2) ? 4 : 5;
    }
    sh3 = (seed & 0x10) ? sh1 : sh2;

    seed1 = static_cast<uint8_t>(seed1 >> sh1);
    seed2 = static_cast<uint8_t>(seed2 >> sh2);
    seed3 = static_cast<uint8_t>(seed3 >> sh1);
    seed4 = static_cast<uint8_t>(seed4 >> sh2);
    seed5 = static_cast<uint8_t>(seed5 >> sh1);
    seed6 = static_cast<uint8_t>(seed6 >> sh2);
    seed7 = static_cast<uint8_t>(seed7 >> sh1);
    seed8 = static_cast<uint8_t>(seed8 >> sh2);
    seed9 = static_cast<uint8_t>(seed9 >> sh3);
    seed10 = static_cast<uint8_t>(seed10 >> sh3);
    seed11 = static_cast<uint8_t>(seed11 >> sh3);
    seed12 = static_cast<uint8_t>(seed12 >> sh3);

    int32_t a = seed1 * x + seed2 * y + seed11 * z + (rnum >> 14);
    int32_t b = seed3 * x + seed4 * y + seed12 * z + (rnum >> 10);
    int32_t c = seed5 * x + seed6 * y + seed9 * z + (rnum >> 6);
    int32_t d = seed7 * x + seed8 * y + seed10 * z + (rnum >> 2);

    a &= 0x3F;
    b &= 0x3F;
    c &= 0x3F;
    d &= 0x3F;

    if (partitionCount < 4)
        d = 0;
    if (partitionCount < 3)
        c = 0;

    if (a >= b && a >= c && a >= d)
        return 0;
    else if (b >= c && b >= d)
        return 1;
    else if (c >= d)
        return 2;
    return 3;
}

static inline uint32_t Select2DPartition(int32_t seed, int32_t x, int32_t y, int32_t partitionCount, int32_t smallBlock) {
    return SelectPartition(seed, x, y, 0, partitionCount, smallBlock);
}

// Section C.2.14
static void ComputeEndpoints(Pixel& ep1, Pixel& ep2, const uint32_t*& colorValues,
                             uint32_t colorEndpointMode) {
#define READ_UINT_VALUES(N)                                                                        \
    uint32_t v[N];                                                                                      \
    for (uint32_t i = 0; i < N; i++) {                                                                  \
        v[i] = *(colorValues++);                                                                   \
    }

#define READ_INT_VALUES(N)                                                                         \
    int32_t v[N];                                                                                      \
    for (uint32_t i = 0; i < N; i++) {                                                                  \
        v[i] = static_cast<int>(*(colorValues++));                                                 \
    }

    switch (colorEndpointMode) {
    case 0: {
        READ_UINT_VALUES(2)
        ep1 = Pixel(0xFF, v[0], v[0], v[0]);
        ep2 = Pixel(0xFF, v[1], v[1], v[1]);
    } break;

    case 1: {
        READ_UINT_VALUES(2)
        uint32_t L0 = (v[0] >> 2) | (v[1] & 0xC0);
        uint32_t L1 = std::min(L0 + (v[1] & 0x3F), 0xFFU);
        ep1 = Pixel(0xFF, L0, L0, L0);
        ep2 = Pixel(0xFF, L1, L1, L1);
    } break;

    case 4: {
        READ_UINT_VALUES(4)
        ep1 = Pixel(v[2], v[0], v[0], v[0]);
        ep2 = Pixel(v[3], v[1], v[1], v[1]);
    } break;

    case 5: {
        READ_INT_VALUES(4)
        BitTransferSigned(v[1], v[0]);
        BitTransferSigned(v[3], v[2]);
        ep1 = Pixel(v[2], v[0], v[0], v[0]);
        ep2 = Pixel(v[2] + v[3], v[0] + v[1], v[0] + v[1], v[0] + v[1]);
        ep1.ClampByte();
        ep2.ClampByte();
    } break;

    case 6: {
        READ_UINT_VALUES(4)
        ep1 = Pixel(0xFF, v[0] * v[3] >> 8, v[1] * v[3] >> 8, v[2] * v[3] >> 8);
        ep2 = Pixel(0xFF, v[0], v[1], v[2]);
    } break;

    case 8: {
        READ_UINT_VALUES(6)
        if (v[1] + v[3] + v[5] >= v[0] + v[2] + v[4]) {
            ep1 = Pixel(0xFF, v[0], v[2], v[4]);
            ep2 = Pixel(0xFF, v[1], v[3], v[5]);
        } else {
            ep1 = BlueContract(0xFF, v[1], v[3], v[5]);
            ep2 = BlueContract(0xFF, v[0], v[2], v[4]);
        }
    } break;

    case 9: {
        READ_INT_VALUES(6)
        BitTransferSigned(v[1], v[0]);
        BitTransferSigned(v[3], v[2]);
        BitTransferSigned(v[5], v[4]);
        if (v[1] + v[3] + v[5] >= 0) {
            ep1 = Pixel(0xFF, v[0], v[2], v[4]);
            ep2 = Pixel(0xFF, v[0] + v[1], v[2] + v[3], v[4] + v[5]);
        } else {
            ep1 = BlueContract(0xFF, v[0] + v[1], v[2] + v[3], v[4] + v[5]);
            ep2 = BlueContract(0xFF, v[0], v[2], v[4]);
        }
        ep1.ClampByte();
        ep2.ClampByte();
    } break;

    case 10: {
        READ_UINT_VALUES(6)
        ep1 = Pixel(v[4], v[0] * v[3] >> 8, v[1] * v[3] >> 8, v[2] * v[3] >> 8);
        ep2 = Pixel(v[5], v[0], v[1], v[2]);
    } break;

    case 12: {
        READ_UINT_VALUES(8)
        if (v[1] + v[3] + v[5] >= v[0] + v[2] + v[4]) {
            ep1 = Pixel(v[6], v[0], v[2], v[4]);
            ep2 = Pixel(v[7], v[1], v[3], v[5]);
        } else {
            ep1 = BlueContract(v[7], v[1], v[3], v[5]);
            ep2 = BlueContract(v[6], v[0], v[2], v[4]);
        }
    } break;

    case 13: {
        READ_INT_VALUES(8)
        BitTransferSigned(v[1], v[0]);
        BitTransferSigned(v[3], v[2]);
        BitTransferSigned(v[5], v[4]);
        BitTransferSigned(v[7], v[6]);
        if (v[1] + v[3] + v[5] >= 0) {
            ep1 = Pixel(v[6], v[0], v[2], v[4]);
            ep2 = Pixel(v[7] + v[6], v[0] + v[1], v[2] + v[3], v[4] + v[5]);
        } else {
            ep1 = BlueContract(v[6] + v[7], v[0] + v[1], v[2] + v[3], v[4] + v[5]);
            ep2 = BlueContract(v[6], v[0], v[2], v[4]);
        }
        ep1.ClampByte();
        ep2.ClampByte();
    } break;

    default:
        assert(false && "Unsupported color endpoint mode (is it HDR?)");
        break;
    }

#undef READ_UINT_VALUES
#undef READ_INT_VALUES
}

static void FillVoidExtentLDR(InputBitStream& strm, std::span<uint32_t> outBuf, uint32_t blockWidth,
                              uint32_t blockHeight) {
    // Don't actually care about the void extent, just read the bits...
    for (int32_t i = 0; i < 4; ++i) {
        strm.ReadBits<13>();
    }

    // Decode the RGBA components and renormalize them to the range [0, 255]
    uint16_t r = static_cast<uint16_t>(strm.ReadBits<16>());
    uint16_t g = static_cast<uint16_t>(strm.ReadBits<16>());
    uint16_t b = static_cast<uint16_t>(strm.ReadBits<16>());
    uint16_t a = static_cast<uint16_t>(strm.ReadBits<16>());

    uint32_t rgba = (r >> 8) | (g & 0xFF00) | (static_cast<uint32_t>(b) & 0xFF00) << 8 |
               (static_cast<uint32_t>(a) & 0xFF00) << 16;

    for (uint32_t j = 0; j < blockHeight; j++) {
        for (uint32_t i = 0; i < blockWidth; i++) {
            outBuf[j * blockWidth + i] = rgba;
        }
    }
}

static void FillError(std::span<uint32_t> outBuf, uint32_t blockWidth, uint32_t blockHeight) {
    for (uint32_t j = 0; j < blockHeight; j++) {
        for (uint32_t i = 0; i < blockWidth; i++) {
            // Opaque magenta, the LDR profile's error color (ASTC spec C.2.24)
            outBuf[j * blockWidth + i] = 0xFFFF00FF;
        }
    }
}

static void DecompressBlock(std::span<const uint8_t, 16> inBuf, const uint32_t blockWidth,
                            const uint32_t blockHeight, std::span<uint32_t, 12 * 12> outBuf,
                            const bool is_srgb) {
    InputBitStream strm(inBuf);
    TexelWeightParams weightParams = DecodeBlockInfo(strm);

    // Was there an error?
    if (weightParams.m_bError) {
        assert(false && "Invalid block mode");
        FillError(outBuf, blockWidth, blockHeight);
        return;
    }

    if (weightParams.m_bVoidExtentLDR) {
        FillVoidExtentLDR(strm, outBuf, blockWidth, blockHeight);
        return;
    }

    if (weightParams.m_bVoidExtentHDR) {
        assert(false && "HDR void extent blocks are unsupported!");
        FillError(outBuf, blockWidth, blockHeight);
        return;
    }

    if (weightParams.m_Width > blockWidth) {
        assert(false && "Texel weight grid width should be smaller than block width");
        FillError(outBuf, blockWidth, blockHeight);
        return;
    }

    if (weightParams.m_Height > blockHeight) {
        assert(false && "Texel weight grid height should be smaller than block height");
        FillError(outBuf, blockWidth, blockHeight);
        return;
    }

    // More than 64 weights, or fewer than 24 or more than 96 weight bits, is an illegal block
    if (weightParams.GetNumWeightValues() > 64 || weightParams.GetPackedBitSize() < 24 ||
        weightParams.GetPackedBitSize() > 96) {
        FillError(outBuf, blockWidth, blockHeight);
        return;
    }

    // Read num partitions
    uint32_t nPartitions = strm.ReadBits<2>() + 1;
    assert(nPartitions <= 4);

    if (nPartitions == 4 && weightParams.m_bDualPlane) {
        assert(false && "Dual plane mode is incompatible with four partition blocks");
        FillError(outBuf, blockWidth, blockHeight);
        return;
    }

    // Based on the number of partitions, read the color endpoint mode for
    // each partition.

    // Determine partitions, partition index, and color endpoint modes
    uint32_t planeIdx{UINT32_MAX};
    uint32_t partitionIndex{};
    uint32_t colorEndpointMode[4] = {0, 0, 0, 0};

    // Define color data.
    uint8_t colorEndpointData[16];
    memset(colorEndpointData, 0, sizeof(colorEndpointData));
    OutputBitStream colorEndpointStream(colorEndpointData, 16 * 8, 0);

    // Read extra config data...
    uint32_t baseCEM = 0;
    if (nPartitions == 1) {
        colorEndpointMode[0] = strm.ReadBits<4>();
        partitionIndex = 0;
    } else {
        partitionIndex = strm.ReadBits<10>();
        baseCEM = strm.ReadBits<6>();
    }
    uint32_t baseMode = (baseCEM & 3);

    // Remaining bits are color endpoint data...
    uint32_t nWeightBits = weightParams.GetPackedBitSize();
    int32_t remainingBits = 128 - nWeightBits - static_cast<int>(strm.GetBitsRead());

    // Consider extra bits prior to texel data...
    uint32_t extraCEMbits = 0;
    if (baseMode) {
        switch (nPartitions) {
        case 2:
            extraCEMbits += 2;
            break;
        case 3:
            extraCEMbits += 5;
            break;
        case 4:
            extraCEMbits += 8;
            break;
        default:
            assert(false);
            break;
        }
    }
    remainingBits -= extraCEMbits;

    // Do we have a dual plane situation?
    uint32_t planeSelectorBits = 0;
    if (weightParams.m_bDualPlane) {
        planeSelectorBits = 2;
    }
    remainingBits -= planeSelectorBits;

    // Read color data...
    uint32_t colorDataBits = remainingBits;
    while (remainingBits > 0) {
        uint32_t nb = std::min(remainingBits, 8);
        uint32_t b = strm.ReadBits(nb);
        colorEndpointStream.WriteBits(b, nb);
        remainingBits -= 8;
    }

    // Read the plane selection bits
    planeIdx = strm.ReadBits(planeSelectorBits);

    // Read the rest of the CEM
    if (baseMode) {
        uint32_t extraCEM = strm.ReadBits(extraCEMbits);
        uint32_t CEM = (extraCEM << 6) | baseCEM;
        CEM >>= 2;

        bool C[4] = {0};
        for (uint32_t i = 0; i < nPartitions; i++) {
            C[i] = CEM & 1;
            CEM >>= 1;
        }

        uint8_t M[4] = {0};
        for (uint32_t i = 0; i < nPartitions; i++) {
            M[i] = CEM & 3;
            CEM >>= 2;
            assert(M[i] <= 3);
        }

        for (uint32_t i = 0; i < nPartitions; i++) {
            colorEndpointMode[i] = baseMode;
            if (!(C[i]))
                colorEndpointMode[i] -= 1;
            colorEndpointMode[i] <<= 2;
            colorEndpointMode[i] |= M[i];
        }
    } else if (nPartitions > 1) {
        uint32_t CEM = baseCEM >> 2;
        for (uint32_t i = 0; i < nPartitions; i++) {
            colorEndpointMode[i] = CEM;
        }
    }

    // Make sure everything up till here is sane.
    for (uint32_t i = 0; i < nPartitions; i++) {
        assert(colorEndpointMode[i] < 16);
    }
    assert(strm.GetBitsRead() + weightParams.GetPackedBitSize() == 128);

    // More than 18 color values, or fewer color bits than the smallest range needs, is an
    // illegal block (ASTC spec C.2.22). HDR endpoint modes decode to the error color in the
    // LDR profile; they are not decoded here.
    uint32_t num_color_values = 0;
    bool hdr_endpoints = false;
    for (uint32_t i = 0; i < nPartitions; i++) {
        const uint32_t mode = colorEndpointMode[i];
        num_color_values += ((mode >> 2) + 1) << 1;
        hdr_endpoints |= mode == 2 || mode == 3 || mode == 7 || mode == 11 || mode >= 14;
    }
    if (hdr_endpoints || num_color_values > 18 ||
        static_cast<int32_t>(colorDataBits) < static_cast<int32_t>((13 * num_color_values + 4) / 5)) {
        FillError(outBuf, blockWidth, blockHeight);
        return;
    }

    // Decode both color data and texel weight data
    uint32_t colorValues[32]; // Four values, two endpoints, four maximum partitions
    DecodeColorValues(colorValues, colorEndpointData, colorEndpointMode, nPartitions,
                      colorDataBits);

    Pixel endpoints[4][2];
    const uint32_t* colorValuesPtr = colorValues;
    for (uint32_t i = 0; i < nPartitions; i++) {
        ComputeEndpoints(endpoints[i][0], endpoints[i][1], colorValuesPtr, colorEndpointMode[i]);
    }

    // Read and bit-reverse the 128-bit texel weight data
    std::array<uint8_t, 16> texelWeightData;
#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
    {
        uint8x16_t v = vld1q_u8(inBuf.data());
        v = vrbitq_u8(v);
        v = vrev64q_u8(v);
        v = vextq_u8(v, v, 8);
        vst1q_u8(texelWeightData.data(), v);
    }
#elif (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
    static const bool has_ssse3 = Common::X64Simd::DetectFeatures().ssse3;
    if (has_ssse3) {
        Reverse128BitsSsse3(inBuf.data(), texelWeightData.data());
    } else {
        std::ranges::copy(inBuf, texelWeightData.begin());
        for (uint32_t i = 0; i < 8; i++) {
#define REVERSE_BYTE(b) (((b)*0x80200802ULL) & 0x0884422110ULL) * 0x0101010101ULL >> 32
            uint8_t a = static_cast<uint8_t>(REVERSE_BYTE(texelWeightData[i]));
            uint8_t b = static_cast<uint8_t>(REVERSE_BYTE(texelWeightData[15 - i]));
#undef REVERSE_BYTE
            texelWeightData[i] = b;
            texelWeightData[15 - i] = a;
        }
    }
#else
    std::ranges::copy(inBuf, texelWeightData.begin());
    for (uint32_t i = 0; i < 8; i++) {
// Taken from http://graphics.stanford.edu/~seander/bithacks.html#ReverseByteWith64Bits
#define REVERSE_BYTE(b) (((b)*0x80200802ULL) & 0x0884422110ULL) * 0x0101010101ULL >> 32
        uint8_t a = static_cast<uint8_t>(REVERSE_BYTE(texelWeightData[i]));
        uint8_t b = static_cast<uint8_t>(REVERSE_BYTE(texelWeightData[15 - i]));
#undef REVERSE_BYTE

        texelWeightData[i] = b;
        texelWeightData[15 - i] = a;
    }
#endif

    // Make sure that higher non-texel bits are set to zero
    const uint32_t clearByteStart = (weightParams.GetPackedBitSize() >> 3) + 1;
    if (clearByteStart > 0 && clearByteStart <= texelWeightData.size()) {
        texelWeightData[clearByteStart - 1] &=
            static_cast<uint8_t>((1 << (weightParams.GetPackedBitSize() % 8)) - 1);
        std::memset(texelWeightData.data() + clearByteStart, 0,
                    std::min(16U - clearByteStart, 16U));
    }

    IntegerEncodedVector texelWeightValues;

    InputBitStream weightStream(texelWeightData);

    DecodeIntegerSequence(texelWeightValues, weightStream, weightParams.m_MaxWeight,
                          weightParams.GetNumWeightValues());

    // Blocks can be at most 12x12, so we can have as many as 144 weights
    uint32_t weights[2][144];
    UnquantizeTexelWeights(weights, texelWeightValues, weightParams, blockWidth, blockHeight);

    // Now that we have endpoints and weights, we can interpolate and generate
    // the proper decoding. Endpoints widen to 16 bits (sRGB: the low byte is 0x80) once per
    // partition, and each texel is the top 8 bits of the interpolation (ASTC spec C.2.19):
    //   ((wide0 * (64 - w) + wide1 * w + 32) / 64) >> 8 == ((wide0 * 64 + 32) + (wide1 - wide0) * w) >> 14
    int32_t base[4][4];
    int32_t diff[4][4];
    for (uint32_t part = 0; part < nPartitions; part++) {
        for (uint32_t c = 0; c < 4; c++) {
            const uint32_t v0 = static_cast<uint32_t>(endpoints[part][0].Component(c));
            const uint32_t v1 = static_cast<uint32_t>(endpoints[part][1].Component(c));
            const uint32_t w0 = is_srgb ? ((v0 << 8) | 0x80) : ReplicateByteTo16(v0);
            const uint32_t w1 = is_srgb ? ((v1 << 8) | 0x80) : ReplicateByteTo16(v1);
            base[part][c] = static_cast<int32_t>(w0 * 64U + 32U);
            diff[part][c] = static_cast<int32_t>(w1) - static_cast<int32_t>(w0);
        }
    }
    // Pixel::Pack puts the components A, R, G, B at these bits
    static constexpr uint32_t component_shift[4] = {24, 0, 8, 16};
    // The channel that takes the second plane's weight, none (4) for a single plane
    const uint32_t second_plane_channel = weightParams.m_bDualPlane ? ((planeIdx + 1) & 3) : 4;
    const uint32_t total_texels = blockHeight * blockWidth;

    if (nPartitions == 1) {
        uint32_t t = 0;
#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)
        const int32x4_t ba = vdupq_n_s32(base[0][0]);
        const int32x4_t br = vdupq_n_s32(base[0][1]);
        const int32x4_t bg = vdupq_n_s32(base[0][2]);
        const int32x4_t bb = vdupq_n_s32(base[0][3]);
        const int32x4_t da = vdupq_n_s32(diff[0][0]);
        const int32x4_t dr = vdupq_n_s32(diff[0][1]);
        const int32x4_t dg = vdupq_n_s32(diff[0][2]);
        const int32x4_t db = vdupq_n_s32(diff[0][3]);
        if (second_plane_channel >= 4) {
            for (; t + 4 <= total_texels; t += 4) {
                const int32x4_t w = vreinterpretq_s32_u32(vld1q_u32(weights[0] + t));
                const uint32x4_t a = vshrq_n_u32(vreinterpretq_u32_s32(vmlaq_s32(ba, da, w)), 14);
                const uint32x4_t r = vshrq_n_u32(vreinterpretq_u32_s32(vmlaq_s32(br, dr, w)), 14);
                const uint32x4_t g = vshrq_n_u32(vreinterpretq_u32_s32(vmlaq_s32(bg, dg, w)), 14);
                const uint32x4_t b = vshrq_n_u32(vreinterpretq_u32_s32(vmlaq_s32(bb, db, w)), 14);
                const uint32x4_t packed = vorrq_u32(
                    vorrq_u32(r, vshlq_n_u32(g, 8)),
                    vorrq_u32(vshlq_n_u32(b, 16), vshlq_n_u32(a, 24)));
                vst1q_u32(outBuf.data() + t, packed);
            }
        } else {
            for (; t + 4 <= total_texels; t += 4) {
                const int32x4_t vw0 = vreinterpretq_s32_u32(vld1q_u32(weights[0] + t));
                const int32x4_t vw1 = vreinterpretq_s32_u32(vld1q_u32(weights[1] + t));
                const int32x4_t wa = second_plane_channel == 0 ? vw1 : vw0;
                const int32x4_t wr = second_plane_channel == 1 ? vw1 : vw0;
                const int32x4_t wg = second_plane_channel == 2 ? vw1 : vw0;
                const int32x4_t wb = second_plane_channel == 3 ? vw1 : vw0;
                const uint32x4_t a = vshrq_n_u32(vreinterpretq_u32_s32(vmlaq_s32(ba, da, wa)), 14);
                const uint32x4_t r = vshrq_n_u32(vreinterpretq_u32_s32(vmlaq_s32(br, dr, wr)), 14);
                const uint32x4_t g = vshrq_n_u32(vreinterpretq_u32_s32(vmlaq_s32(bg, dg, wg)), 14);
                const uint32x4_t b = vshrq_n_u32(vreinterpretq_u32_s32(vmlaq_s32(bb, db, wb)), 14);
                const uint32x4_t packed = vorrq_u32(
                    vorrq_u32(r, vshlq_n_u32(g, 8)),
                    vorrq_u32(vshlq_n_u32(b, 16), vshlq_n_u32(a, 24)));
                vst1q_u32(outBuf.data() + t, packed);
            }
        }
#elif (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC)
        static const auto features = Common::X64Simd::DetectFeatures();
        if (features.avx2 && total_texels >= 8) {
            t = InterpolateSinglePartAvx2(base[0], diff[0], weights[0], weights[1],
                                          second_plane_channel, total_texels, outBuf.data());
        }
        if (features.sse41 && t + 4 <= total_texels) {
            t += InterpolateSinglePartSse41(base[0], diff[0], weights[0] + t, weights[1] + t,
                                            second_plane_channel, total_texels - t,
                                            outBuf.data() + t);
        }
#endif
        for (; t < total_texels; ++t) {
            const int32_t w0 = static_cast<int32_t>(weights[0][t]);
            const int32_t w1 =
                second_plane_channel < 4 ? static_cast<int32_t>(weights[1][t]) : w0;
            const uint32_t a =
                static_cast<uint32_t>(base[0][0] + diff[0][0] * (second_plane_channel == 0 ? w1 : w0)) >> 14;
            const uint32_t r =
                static_cast<uint32_t>(base[0][1] + diff[0][1] * (second_plane_channel == 1 ? w1 : w0)) >> 14;
            const uint32_t g =
                static_cast<uint32_t>(base[0][2] + diff[0][2] * (second_plane_channel == 2 ? w1 : w0)) >> 14;
            const uint32_t b =
                static_cast<uint32_t>(base[0][3] + diff[0][3] * (second_plane_channel == 3 ? w1 : w0)) >> 14;
            outBuf[t] = r | (g << 8) | (b << 16) | (a << 24);
        }
        return;
    }

    const bool small_block = total_texels < 32;
    for (uint32_t j = 0; j < blockHeight; j++) {
        for (uint32_t i = 0; i < blockWidth; i++) {
            const uint32_t partition =
                Select2DPartition(partitionIndex, i, j, nPartitions, small_block);
            assert(partition < nPartitions);

            const uint32_t texel = j * blockWidth + i;
            uint32_t packed = 0;
            for (uint32_t c = 0; c < 4; c++) {
                const int32_t weight =
                    static_cast<int32_t>(weights[c == second_plane_channel ? 1 : 0][texel]);
                const uint32_t C = static_cast<uint32_t>(base[partition][c] + diff[partition][c] * weight);
                packed |= (C >> 14) << component_shift[c];
            }
            outBuf[texel] = packed;
        }
    }
}

void Decompress(std::span<const uint8_t> data, uint32_t width, uint32_t height, uint32_t depth,
                uint32_t block_width, uint32_t block_height, std::span<uint8_t> output,
                bool is_srgb) {
    const uint32_t rows = Common::DivideUp(height, block_height);
    const uint32_t cols = Common::DivideUp(width, block_width);

    Common::ThreadWorker& workers{GetThreadWorkers()};

    for (uint32_t z = 0; z < depth; ++z) {
        const uint32_t depth_offset = z * height * width * 4;
        for (uint32_t y_index = 0; y_index < rows; ++y_index) {
            auto decompress_stride = [data, width, height, block_width, block_height, output,
                                      rows, cols, z, depth_offset, y_index, is_srgb] {
                const uint32_t y = y_index * block_height;
                for (uint32_t x_index = 0; x_index < cols; ++x_index) {
                    const uint32_t block_index = (z * rows * cols) + (y_index * cols) + x_index;
                    const uint32_t x = x_index * block_width;

                    const std::span<const uint8_t, 16> blockPtr{data.subspan(block_index * 16, 16)};

                    // Blocks can be at most 12x12
                    std::array<uint32_t, 12 * 12> uncompData;
                    DecompressBlock(blockPtr, block_width, block_height, uncompData, is_srgb);

                    uint32_t decompWidth = std::min(block_width, width - x);
                    uint32_t decompHeight = std::min(block_height, height - y);

                    const std::span<uint8_t> outRow = output.subspan(depth_offset + (y * width + x) * 4);
                    for (uint32_t h = 0; h < decompHeight; ++h) {
                        std::memcpy(outRow.data() + h * width * 4,
                                    uncompData.data() + h * block_width, decompWidth * 4);
                    }
                }
            };
            workers.QueueWork(std::move(decompress_stride));
        }
        workers.WaitForRequests();
    }
}

} // namespace Tegra::Texture::ASTC
