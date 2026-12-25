// Phase 5: Native x86-64 AVX2/SSE2 On2 VP6.1 Video Decoder Implementation

#include "native_vp6.h"
#include "vp6_tables.h"

#include <algorithm>
#include <cstring>
#include <immintrin.h>

namespace nascar09::video {
namespace {

// Exact static tables verified from NASCAR 09 default_base.exe .rdata
constexpr uint8_t kModeToRef[10] = {1, 0, 1, 1, 1, 2, 2, 1, 2, 2};
constexpr uint8_t kModeUsesMv[10] = {0, 0, 1, 1, 1, 0, 1, 1, 1, 1};

constexpr uint32_t kTokenBase[12] = {0, 1, 2, 3, 4, 5, 7, 11, 19, 35, 67, 0};

// Coeff scan index (1..63) -> AC band (0..5) for Boolean mode, from 0x8208C2E8
constexpr uint8_t kCoeffBand[64] = {
    0, 0, 1, 1, 1, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
    5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
};

// Coeff scan index (1..63) -> AC band (0..3) for Huffman mode, from 0x8208C438
constexpr uint8_t kHuffCoeffBand[64] = {
    0, 0, 1, 1, 1, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
};

// Standard On2 VP6 8x8 zigzag -> raster index map
constexpr uint8_t kZigZag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63,
};

struct ExtraBitSpec {
  uint16_t base;
  int16_t bits_m1;
  uint8_t probs[12];
};

// Exact CAT1..CAT6 boolean extra-bit specs from 0x8208C228
constexpr ExtraBitSpec kExtraBits[12] = {
    {0, -1, {}},
    {1, 0, {}},
    {2, 0, {}},
    {3, 0, {}},
    {4, 0, {}},
    {5, 0, {159}},
    {7, 1, {145, 165}},
    {11, 2, {140, 148, 173}},
    {19, 3, {135, 140, 155, 176}},
    {35, 4, {130, 134, 141, 157, 180}},
    {67, 10, {129, 130, 133, 140, 153, 177, 196, 230, 243, 254, 254}},
    {0, -1, {}},
};

// Exact 12 neighbor offsets for FindMvRefs (sub_826093D8)
constexpr int8_t kMvNeighborOffsets[12][2] = {
    {-1, 0},  {0, -1},  {-1, -1}, {-1, 1},
    {-2, 0},  {0, -2},  {-1, -2}, {-2, -1},
    {-2, 1},  {-1, 2},  {-2, -2}, {-2, 2},
};

// ---------------------------------------------------------------------------
// Exact On2 VP3/VP6 8x8 Integer IDCT (c1..c7, matching sub_82609E90)
// ---------------------------------------------------------------------------
constexpr int32_t kC1 = 64277;
constexpr int32_t kC2 = 60547;
constexpr int32_t kC3 = 54491;
constexpr int32_t kC4 = 46341;
constexpr int32_t kC5 = 36410;
constexpr int32_t kC6 = 25080;
constexpr int32_t kC7 = 12785;

inline int32_t Mul16(int32_t a, int32_t c) noexcept {
  return static_cast<int32_t>((static_cast<int64_t>(a) * c) >> 16);
}

// Vectorized 8-lane (a * c) >> 16 using AVX2 32x32->64 exact multiply.
// Processes all 8 rows or 8 columns simultaneously with zero int32 overflow.
inline __m256i Mul16Vec8(__m256i v, __m256i c) noexcept {
  // Even lanes (0,2,4,6) -> 64-bit products
  __m256i prod_even = _mm256_mul_epi32(v, c);
  // Arithmetic right shift by 16 on signed 64-bit lanes:
  // Since |v * c| < 2^46, shift right logical 16 then sign-bit doesn't touch bit 31
  // of the low 32-bit result — wait: for negative 64-bit products, bits 31..0 of
  // (prod >> 16) are identical for logical vs arithmetic shift because bits 47..16
  // already hold the exact two's complement sign!
  __m256i res_even = _mm256_srli_epi64(prod_even, 16);

  // Odd lanes (1,3,5,7): move into even positions, multiply, shift, place back in odd
  __m256i v_odd = _mm256_srli_epi64(v, 32);
  __m256i prod_odd = _mm256_mul_epi32(v_odd, c);
  __m256i res_odd = _mm256_slli_epi64(_mm256_srli_epi64(prod_odd, 16), 32);

  return _mm256_blend_epi32(res_even, res_odd, 0xAA);
}

// Transpose 8x8 matrix of int32_t in AVX2 registers
inline void Transpose8x8I32(__m256i& r0, __m256i& r1, __m256i& r2, __m256i& r3,
                            __m256i& r4, __m256i& r5, __m256i& r6, __m256i& r7) noexcept {
  __m256i t0 = _mm256_unpacklo_epi32(r0, r1);
  __m256i t1 = _mm256_unpackhi_epi32(r0, r1);
  __m256i t2 = _mm256_unpacklo_epi32(r2, r3);
  __m256i t3 = _mm256_unpackhi_epi32(r2, r3);
  __m256i t4 = _mm256_unpacklo_epi32(r4, r5);
  __m256i t5 = _mm256_unpackhi_epi32(r4, r5);
  __m256i t6 = _mm256_unpacklo_epi32(r6, r7);
  __m256i t7 = _mm256_unpackhi_epi32(r6, r7);

  __m256i s0 = _mm256_unpacklo_epi64(t0, t2);
  __m256i s1 = _mm256_unpackhi_epi64(t0, t2);
  __m256i s2 = _mm256_unpacklo_epi64(t1, t3);
  __m256i s3 = _mm256_unpackhi_epi64(t1, t3);
  __m256i s4 = _mm256_unpacklo_epi64(t4, t6);
  __m256i s5 = _mm256_unpackhi_epi64(t4, t6);
  __m256i s6 = _mm256_unpacklo_epi64(t5, t7);
  __m256i s7 = _mm256_unpackhi_epi64(t5, t7);

  r0 = _mm256_permute2x128_si256(s0, s4, 0x20);
  r1 = _mm256_permute2x128_si256(s1, s5, 0x20);
  r2 = _mm256_permute2x128_si256(s2, s6, 0x20);
  r3 = _mm256_permute2x128_si256(s3, s7, 0x20);
  r4 = _mm256_permute2x128_si256(s0, s4, 0x31);
  r5 = _mm256_permute2x128_si256(s1, s5, 0x31);
  r6 = _mm256_permute2x128_si256(s2, s6, 0x31);
  r7 = _mm256_permute2x128_si256(s3, s7, 0x31);
}

inline void Idct1DVec8(__m256i& x0, __m256i& x1, __m256i& x2, __m256i& x3,
                       __m256i& x4, __m256i& x5, __m256i& x6, __m256i& x7) noexcept {
  const __m256i vc1 = _mm256_set1_epi32(kC1);
  const __m256i vc2 = _mm256_set1_epi32(kC2);
  const __m256i vc3 = _mm256_set1_epi32(kC3);
  const __m256i vc4 = _mm256_set1_epi32(kC4);
  const __m256i vc5 = _mm256_set1_epi32(kC5);
  const __m256i vc6 = _mm256_set1_epi32(kC6);
  const __m256i vc7 = _mm256_set1_epi32(kC7);

  __m256i A = _mm256_add_epi32(Mul16Vec8(x1, vc1), Mul16Vec8(x7, vc7));
  __m256i B = _mm256_sub_epi32(Mul16Vec8(x1, vc7), Mul16Vec8(x7, vc1));
  __m256i C = _mm256_add_epi32(Mul16Vec8(x3, vc3), Mul16Vec8(x5, vc5));
  __m256i D = _mm256_sub_epi32(Mul16Vec8(x5, vc3), Mul16Vec8(x3, vc5));

  __m256i Ad = Mul16Vec8(_mm256_sub_epi32(A, C), vc4);
  __m256i Bd = Mul16Vec8(_mm256_sub_epi32(B, D), vc4);
  __m256i Cd = _mm256_add_epi32(A, C);
  __m256i Dd = _mm256_add_epi32(B, D);

  __m256i E = Mul16Vec8(_mm256_add_epi32(x0, x4), vc4);
  __m256i F = Mul16Vec8(_mm256_sub_epi32(x0, x4), vc4);
  __m256i G = _mm256_add_epi32(Mul16Vec8(x2, vc2), Mul16Vec8(x6, vc6));
  __m256i H = _mm256_sub_epi32(Mul16Vec8(x2, vc6), Mul16Vec8(x6, vc2));

  __m256i Ed = _mm256_sub_epi32(E, G);
  __m256i Gd = _mm256_add_epi32(E, G);
  __m256i Add = _mm256_add_epi32(F, Ad);
  __m256i Bdd = _mm256_sub_epi32(Bd, H);
  __m256i Fd = _mm256_sub_epi32(F, Ad);
  __m256i Hd = _mm256_add_epi32(Bd, H);

  x0 = _mm256_add_epi32(Gd, Cd);
  x7 = _mm256_sub_epi32(Gd, Cd);
  x1 = _mm256_add_epi32(Add, Hd);
  x2 = _mm256_sub_epi32(Add, Hd);
  x3 = _mm256_add_epi32(Ed, Dd);
  x4 = _mm256_sub_epi32(Ed, Dd);
  x5 = _mm256_add_epi32(Fd, Bdd);
  x6 = _mm256_sub_epi32(Fd, Bdd);
}

// Dequantizes `coeffs[64]` and computes 8x8 On2 VP6 IDCT into `out[64]`.
void Idct8x8Avx2(const int16_t* coeffs, int dc_q, int ac_q, int16_t* out) noexcept {
  const __m256i vac_q = _mm256_set1_epi32(ac_q);
  __m256i r0 = _mm256_mullo_epi32(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(coeffs + 0))), vac_q);
  __m256i r1 = _mm256_mullo_epi32(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(coeffs + 8))), vac_q);
  __m256i r2 = _mm256_mullo_epi32(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(coeffs + 16))), vac_q);
  __m256i r3 = _mm256_mullo_epi32(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(coeffs + 24))), vac_q);
  __m256i r4 = _mm256_mullo_epi32(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(coeffs + 32))), vac_q);
  __m256i r5 = _mm256_mullo_epi32(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(coeffs + 40))), vac_q);
  __m256i r6 = _mm256_mullo_epi32(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(coeffs + 48))), vac_q);
  __m256i r7 = _mm256_mullo_epi32(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(coeffs + 56))), vac_q);

  // Replace DC element [0] with coeff[0] * dc_q
  const int32_t dc_val = static_cast<int32_t>(coeffs[0]) * dc_q;
  r0 = _mm256_blend_epi32(r0, _mm256_set1_epi32(dc_val), 0x01);

  // Pass 1: transform rows (transpose -> 8 parallel 1D IDCTs -> transpose back)
  Transpose8x8I32(r0, r1, r2, r3, r4, r5, r6, r7);
  Idct1DVec8(r0, r1, r2, r3, r4, r5, r6, r7);

  // Pass 2: transform columns
  Transpose8x8I32(r0, r1, r2, r3, r4, r5, r6, r7);
  Idct1DVec8(r0, r1, r2, r3, r4, r5, r6, r7);

  // Final rounding shift: (x + 8) >> 4 and pack to int16_t
  const __m256i v8 = _mm256_set1_epi32(8);
  r0 = _mm256_srai_epi32(_mm256_add_epi32(r0, v8), 4);
  r1 = _mm256_srai_epi32(_mm256_add_epi32(r1, v8), 4);
  r2 = _mm256_srai_epi32(_mm256_add_epi32(r2, v8), 4);
  r3 = _mm256_srai_epi32(_mm256_add_epi32(r3, v8), 4);
  r4 = _mm256_srai_epi32(_mm256_add_epi32(r4, v8), 4);
  r5 = _mm256_srai_epi32(_mm256_add_epi32(r5, v8), 4);
  r6 = _mm256_srai_epi32(_mm256_add_epi32(r6, v8), 4);
  r7 = _mm256_srai_epi32(_mm256_add_epi32(r7, v8), 4);

  auto store_pair = [&](__m256i a, __m256i b, int row) {
    __m256i p = _mm256_packs_epi32(a, b);
    // packs_epi32 interleaves per 128-bit lane: [a0..3, b0..3 | a4..7, b4..7]
    // Permute 64-bit chunks (0, 2, 1, 3) = 0xD8 -> [a0..7 | b0..7]
    p = _mm256_permute4x64_epi64(p, 0xD8);
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + row * 8), p);
  };
  store_pair(r0, r1, 0);
  store_pair(r2, r3, 2);
  store_pair(r4, r5, 4);
  store_pair(r6, r7, 6);
}

// ---------------------------------------------------------------------------
// SSE2 Reconstruction & Bilinear Motion Compensation
// ---------------------------------------------------------------------------
inline void StoreIntra8x8(uint8_t* dst, int stride, const int16_t* diff) noexcept {
  const __m128i v128 = _mm_set1_epi16(128);
  for (int y = 0; y < 8; ++y) {
    __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(diff + y * 8));
    __m128i s = _mm_add_epi16(d, v128);
    __m128i p = _mm_packus_epi16(s, s);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(dst + y * stride), p);
  }
}

inline void StoreIntraDcOnly8x8(uint8_t* dst, int stride, int16_t dc_px) noexcept {
  const int val = std::clamp(static_cast<int>(dc_px) + 128, 0, 255);
  const uint64_t row = static_cast<uint64_t>(static_cast<uint8_t>(val)) * 0x0101010101010101ULL;
  for (int y = 0; y < 8; ++y) {
    std::memcpy(dst + y * stride, &row, 8);
  }
}

inline void ReconFullPel8x8(uint8_t* dst, const uint8_t* ref, int stride,
                            const int16_t* diff) noexcept {
  const __m128i zero = _mm_setzero_si128();
  for (int y = 0; y < 8; ++y) {
    __m128i r = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(ref + y * stride)), zero);
    __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(diff + y * 8));
    __m128i p = _mm_packus_epi16(_mm_add_epi16(r, d), zero);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(dst + y * stride), p);
  }
}

inline void ReconFullPelDcOnly8x8(uint8_t* dst, const uint8_t* ref, int stride,
                                  int16_t dc_px) noexcept {
  if (dc_px == 0) {
    for (int y = 0; y < 8; ++y) {
      std::memcpy(dst + y * stride, ref + y * stride, 8);
    }
    return;
  }
  const __m128i zero = _mm_setzero_si128();
  const __m128i d = _mm_set1_epi16(dc_px);
  for (int y = 0; y < 8; ++y) {
    __m128i r = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(ref + y * stride)), zero);
    __m128i p = _mm_packus_epi16(_mm_add_epi16(r, d), zero);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(dst + y * stride), p);
  }
}

inline void PredictBilinear8x8(const uint8_t* ref, int stride,
                               int fx, int fy, uint16_t* pred_out) noexcept {
  const __m128i zero = _mm_setzero_si128();
  const __m128i v4 = _mm_set1_epi16(4);

  if (fy == 0) {
    // Horizontal-only bilinear
    const __m128i w0 = _mm_set1_epi16(static_cast<int16_t>(8 - fx));
    const __m128i w1 = _mm_set1_epi16(static_cast<int16_t>(fx));
    for (int y = 0; y < 8; ++y) {
      const uint8_t* row = ref + y * stride;
      __m128i p0 = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(row)), zero);
      __m128i p1 = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(row + 1)), zero);
      __m128i sum = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(p0, w0), _mm_mullo_epi16(p1, w1)), v4);
      _mm_storeu_si128(reinterpret_cast<__m128i*>(pred_out + y * 8), _mm_srli_epi16(sum, 3));
    }
  } else if (fx == 0) {
    // Vertical-only bilinear
    const __m128i w0 = _mm_set1_epi16(static_cast<int16_t>(8 - fy));
    const __m128i w1 = _mm_set1_epi16(static_cast<int16_t>(fy));
    __m128i r_prev = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(ref)), zero);
    for (int y = 0; y < 8; ++y) {
      __m128i r_next = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(ref + (y + 1) * stride)), zero);
      __m128i sum = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(r_prev, w0), _mm_mullo_epi16(r_next, w1)), v4);
      _mm_storeu_si128(reinterpret_cast<__m128i*>(pred_out + y * 8), _mm_srli_epi16(sum, 3));
      r_prev = r_next;
    }
  } else {
    // 2D separable bilinear (horizontal 9 rows -> vertical 8 rows)
    const __m128i hx0 = _mm_set1_epi16(static_cast<int16_t>(8 - fx));
    const __m128i hx1 = _mm_set1_epi16(static_cast<int16_t>(fx));
    const __m128i vy0 = _mm_set1_epi16(static_cast<int16_t>(8 - fy));
    const __m128i vy1 = _mm_set1_epi16(static_cast<int16_t>(fy));

    auto hfilter = [&](const uint8_t* row) noexcept -> __m128i {
      __m128i p0 = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(row)), zero);
      __m128i p1 = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(row + 1)), zero);
      __m128i sum = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(p0, hx0), _mm_mullo_epi16(p1, hx1)), v4);
      return _mm_srli_epi16(sum, 3);
    };

    __m128i h_prev = hfilter(ref);
    for (int y = 0; y < 8; ++y) {
      __m128i h_next = hfilter(ref + (y + 1) * stride);
      __m128i sum = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(h_prev, vy0), _mm_mullo_epi16(h_next, vy1)), v4);
      _mm_storeu_si128(reinterpret_cast<__m128i*>(pred_out + y * 8), _mm_srli_epi16(sum, 3));
      h_prev = h_next;
    }
  }
}

inline void ReconFromPred8x8(uint8_t* dst, int stride, const uint16_t* pred,
                             const int16_t* diff) noexcept {
  const __m128i zero = _mm_setzero_si128();
  for (int y = 0; y < 8; ++y) {
    __m128i pr = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pred + y * 8));
    __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i*>(diff + y * 8));
    __m128i p = _mm_packus_epi16(_mm_add_epi16(pr, d), zero);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(dst + y * stride), p);
  }
}

inline void ReconFromPredDcOnly8x8(uint8_t* dst, int stride, const uint16_t* pred,
                                   int16_t dc_px) noexcept {
  const __m128i zero = _mm_setzero_si128();
  const __m128i d = _mm_set1_epi16(dc_px);
  for (int y = 0; y < 8; ++y) {
    __m128i pr = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pred + y * 8));
    __m128i p = _mm_packus_epi16(_mm_add_epi16(pr, d), zero);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(dst + y * stride), p);
  }
}

// Exact On2 VP6 6.1.0.5 probability -> symbol count conversions (sub_82606D28 & sub_82606E88)
void CoeffProbsToCounts(const uint8_t p[11], uint32_t c[12]) noexcept {
  c[11] = (static_cast<uint32_t>(p[0]) * p[1]) >> 8;
  c[0]  = (static_cast<uint32_t>(p[0]) * (255u - p[1])) >> 8;
  uint32_t w = 255u - p[0];
  c[1]  = (w * p[2]) >> 8;
  w     = (w * (255u - p[2])) >> 8;
  uint32_t w234 = (w * p[3]) >> 8;
  c[2]  = (w234 * p[4]) >> 8;
  uint32_t w34 = (w234 * (255u - p[4])) >> 8;
  c[3]  = (w34 * p[5]) >> 8;
  c[4]  = (w34 * (255u - p[5])) >> 8;
  w     = (w * (255u - p[3])) >> 8;
  uint32_t w56 = (w * p[6]) >> 8;
  c[5]  = (w56 * p[7]) >> 8;
  c[6]  = (w56 * (255u - p[7])) >> 8;
  w     = (w * (255u - p[6])) >> 8;
  uint32_t w78 = (w * p[8]) >> 8;
  c[7]  = (w78 * p[9]) >> 8;
  c[8]  = (w78 * (255u - p[9])) >> 8;
  w     = (w * (255u - p[8])) >> 8;
  c[9]  = (w * p[10]) >> 8;
  c[10] = (w * (255u - p[10])) >> 8;
}

void RunProbsToCounts(const uint8_t p[8], uint32_t c[9]) noexcept {
  uint32_t w01 = (static_cast<uint32_t>(p[0]) * p[1]) >> 8;
  c[0] = (w01 * p[2]) >> 8;
  c[1] = (w01 * (255u - p[2])) >> 8;
  uint32_t w0n1 = (static_cast<uint32_t>(p[0]) * (255u - p[1])) >> 8;
  c[2] = (w0n1 * p[3]) >> 8;
  c[3] = (w0n1 * (255u - p[3])) >> 8;
  uint32_t w4 = ((255u - p[0]) * p[4]) >> 8;
  uint32_t w45 = (w4 * p[5]) >> 8;
  c[4] = (w45 * p[6]) >> 8;
  c[5] = (w45 * (255u - p[6])) >> 8;
  uint32_t w4n5 = (w4 * (255u - p[5])) >> 8;
  c[6] = (w4n5 * p[7]) >> 8;
  c[7] = (w4n5 * (255u - p[7])) >> 8;
  c[8] = ((255u - p[0]) * (255u - p[4])) >> 8;
}

void ExtendPlaneBorder(uint8_t* plane_base, uint32_t w, uint32_t h,
                       uint32_t stride, uint32_t border) noexcept {
  uint8_t* active = plane_base + border * stride + border;
  // Extend left and right borders for each active scanline
  for (uint32_t y = 0; y < h; ++y) {
    uint8_t* row = active + y * stride;
    std::memset(row - border, row[0], border);
    std::memset(row + w, row[w - 1], border);
  }
  // Extend top border from first padded row
  const uint8_t* top_src = plane_base + border * stride;
  for (uint32_t y = 0; y < border; ++y) {
    std::memcpy(plane_base + y * stride, top_src, stride);
  }
  // Extend bottom border from last padded row
  const uint8_t* bot_src = plane_base + (border + h - 1) * stride;
  for (uint32_t y = 0; y < border; ++y) {
    std::memcpy(plane_base + (border + h + y) * stride, bot_src, stride);
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// Public Helpers
// ---------------------------------------------------------------------------

void ExtendVp6Borders(uint8_t* frame_buf, const Vp6YuvPlaneDesc& desc) noexcept {
  ExtendPlaneBorder(frame_buf, desc.width, desc.height, desc.y_stride, 48);
  ExtendPlaneBorder(frame_buf + desc.u_offset, desc.width / 2, desc.height / 2,
                    desc.uv_stride, 24);
  ExtendPlaneBorder(frame_buf + desc.v_offset, desc.width / 2, desc.height / 2,
                    desc.uv_stride, 24);
}

bool ProbeVp6Header(const uint8_t* data, size_t size, Vp6FrameHeader* out) noexcept {
  if (!data || size < 6 || !out) return false;
  Vp6FrameHeader hdr{};
  const uint8_t b0 = data[0];
  hdr.frame_type = (b0 >> 7) & 1u;
  hdr.quant = (b0 >> 1) & 0x3Fu;
  hdr.separated_coeff = b0 & 1u;

  if (hdr.frame_type == 0) {
    if (size < 10) return false;
    const uint8_t b1 = data[1];
    hdr.version = (b1 >> 3) & 0x1Fu;
    hdr.profile = (b1 >> 1) & 0x03u;
    hdr.interlaced = b1 & 1u;
    hdr.coeff_offset = static_cast<uint16_t>((data[2] << 8) | data[3]);
    // Decode mb_rows and mb_cols from BoolDec #1 starting at data + 4
    // (same exact layout as sub_82607EF0).
    const uint8_t* bd_ptr = data + 4;
    const uint8_t* bd_end = data + size;
    uint32_t range = 255;
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
      value = (value << 8) | (bd_ptr < bd_end ? *bd_ptr++ : 0u);
    }
    int count = 8;
    auto read_bits = [&](int n) -> uint32_t {
      uint32_t v = 0;
      for (int i = 0; i < n; ++i) {
        const uint32_t split = (range + 1u) >> 1;
        const uint32_t bigsplit = split << 24;
        uint32_t bit = 0;
        if (value >= bigsplit) {
          range -= split;
          value -= bigsplit;
          bit = 1;
        } else {
          range = split;
        }
        while (range < 128u) {
          range <<= 1;
          value <<= 1;
          if (--count == 0) {
            count = 8;
            value |= (bd_ptr < bd_end ? *bd_ptr++ : 0u);
          }
        }
        v = (v << 1) | bit;
      }
      return v;
    };
    const uint32_t mb_rows = read_bits(8);
    const uint32_t mb_cols = read_bits(8);
    (void)read_bits(8);  // disp_rows
    (void)read_bits(8);  // disp_cols
    (void)read_bits(2);  // scaling_mode
    hdr.use_huffman = static_cast<uint8_t>(read_bits(1));
    hdr.width = mb_cols * 16u;
    hdr.height = mb_rows * 16u;
    hdr.refresh_golden = 1;
  } else {
    hdr.coeff_offset = static_cast<uint16_t>((data[1] << 8) | data[2]);
  }
  *out = hdr;
  return true;
}

// ---------------------------------------------------------------------------
// BoolDecoder (Exact match to sub_82607DC0 / sub_82608268 / sub_82606C30)
// ---------------------------------------------------------------------------

void Vp6Decoder::BoolDecoder::Init(const uint8_t* data, size_t size) noexcept {
  buf = data;
  end = data + size;
  range = 255u;
  count = 8;
  value = 0;
  for (int i = 0; i < 4; ++i) {
    value = (value << 8) | (buf < end ? *buf++ : 0u);
  }
}

inline uint32_t Vp6Decoder::BoolDecoder::GetBit(uint32_t prob) noexcept {
  const uint32_t split = 1u + (((range - 1u) * prob) >> 8);
  const uint32_t bigsplit = split << 24;
  uint32_t bit = 0;
  if (value >= bigsplit) {
    range -= split;
    value -= bigsplit;
    bit = 1u;
  } else {
    range = split;
  }
  while (range < 128u) {
    range <<= 1;
    value <<= 1;
    if (--count == 0) {
      count = 8;
      value |= (buf < end ? *buf++ : 0u);
    }
  }
  return bit;
}

inline uint32_t Vp6Decoder::BoolDecoder::GetBitEq() noexcept {
  const uint32_t split = (range + 1u) >> 1;
  const uint32_t bigsplit = split << 24;
  uint32_t bit = 0;
  if (value >= bigsplit) {
    range -= split;
    value -= bigsplit;
    bit = 1u;
  } else {
    range = split;
  }
  // When prob = 128 and range >= 128, new range is always >= 64 -> at most 1 shift
  if (range < 128u) {
    range <<= 1;
    value <<= 1;
    if (--count == 0) {
      count = 8;
      value |= (buf < end ? *buf++ : 0u);
    }
  }
  return bit;
}

inline uint32_t Vp6Decoder::BoolDecoder::GetBits(int n) noexcept {
  uint32_t v = 0;
  for (int i = 0; i < n; ++i) {
    v = (v << 1) | GetBitEq();
  }
  return v;
}

// ---------------------------------------------------------------------------
// Huffman BitReader & Table Builder (Exact tie-breaking of sub_8260CC48)
// ---------------------------------------------------------------------------

void Vp6Decoder::BitReader::Init(const uint8_t* data, size_t size) noexcept {
  ptr = data;
  end = data + size;
  cache = 0;
  bits_left = 0;
  Refill();
}

inline void Vp6Decoder::BitReader::Refill() noexcept {
  if (bits_left <= 32) {
    if (ptr + 4 <= end) {
      uint32_t word;
      std::memcpy(&word, ptr, 4);
      word = __builtin_bswap32(word);
      ptr += 4;
      cache = (cache << 32) | word;
      bits_left += 32;
    } else {
      while (bits_left <= 56) {
        uint8_t b = (ptr < end) ? *ptr++ : 0u;
        cache = (cache << 8) | b;
        bits_left += 8;
      }
    }
  }
}

inline uint32_t Vp6Decoder::BitReader::Peek8() noexcept {
  if (bits_left < 8) Refill();
  return static_cast<uint32_t>((cache >> (bits_left - 8)) & 0xFFu);
}

inline void Vp6Decoder::BitReader::Skip(int n) noexcept {
  bits_left -= n;
}

inline uint32_t Vp6Decoder::BitReader::GetBit() noexcept {
  if (bits_left < 1) Refill();
  bits_left -= 1;
  return static_cast<uint32_t>((cache >> bits_left) & 1u);
}

inline uint32_t Vp6Decoder::BitReader::GetBits(int n) noexcept {
  if (bits_left < n) Refill();
  bits_left -= n;
  return static_cast<uint32_t>((cache >> bits_left) & ((1ULL << n) - 1ULL));
}

inline uint32_t Vp6Decoder::BitReader::DecodeHuff(const HuffTable& tbl) noexcept {
  const uint32_t p8 = Peek8();
  const HuffLutEntry e = tbl.lut[p8];
  if (e.len != 0) {
    Skip(e.len);
    return e.sym;
  }
  int16_t node = tbl.root;
  while (!tbl.nodes[node].is_leaf) {
    node = GetBit() ? tbl.nodes[node].right : tbl.nodes[node].left;
  }
  return tbl.nodes[node].sym;
}

void Vp6Decoder::HuffTable::Build(const uint32_t* counts, int num_syms) noexcept {
  // Exact singly-linked-list Huffman builder matching sub_8260CC48:
  // Equal-frequency nodes insert BEFORE existing equal nodes (strict `>`).
  int next[24];
  uint32_t freq[24];

  for (int i = 0; i < num_syms; ++i) {
    nodes[i].left = -1;
    nodes[i].right = -1;
    nodes[i].is_leaf = 1;
    nodes[i].sym = static_cast<uint8_t>(i);
    freq[i] = (counts[i] == 0u) ? 1u : counts[i];
    next[i] = -1;
  }

  int head = 0;
  for (int i = 1; i < num_syms; ++i) {
    int prev = -1;
    int cur = head;
    while (cur != -1 && freq[i] > freq[cur]) {
      prev = cur;
      cur = next[cur];
    }
    next[i] = cur;
    if (prev == -1) {
      head = i;
    } else {
      next[prev] = i;
    }
  }

  int next_node = num_syms;
  while (head != -1 && next[head] != -1) {
    const int a = head;
    const int b = next[a];
    head = next[b];

    const int k = next_node++;
    nodes[k].left = static_cast<int16_t>(a);
    nodes[k].right = static_cast<int16_t>(b);
    nodes[k].is_leaf = 0;
    nodes[k].sym = 0;
    freq[k] = freq[a] + freq[b];

    int prev = -1;
    int cur = head;
    while (cur != -1 && freq[k] > freq[cur]) {
      prev = cur;
      cur = next[cur];
    }
    next[k] = cur;
    if (prev == -1) {
      head = k;
    } else {
      next[prev] = k;
    }
  }

  root = static_cast<int16_t>(head);
  lut.fill(HuffLutEntry{0, 0});

  // Populate 8-bit primary lookup table via iterative stack DFS
  struct StackItem {
    int16_t node;
    uint16_t code;
    uint8_t len;
  };
  StackItem stk[24];
  int sp = 0;
  stk[sp++] = {root, 0, 0};
  while (sp > 0) {
    const StackItem it = stk[--sp];
    const HuffNode& n = nodes[it.node];
    if (n.is_leaf) {
      if (it.len <= 8) {
        const int shift = 8 - it.len;
        const int base = static_cast<int>(it.code) << shift;
        const int fill = 1 << shift;
        const HuffLutEntry e{n.sym, it.len};
        for (int j = 0; j < fill; ++j) {
          lut[base + j] = e;
        }
      }
    } else if (it.len < 8) {
      stk[sp++] = {n.right, static_cast<uint16_t>((it.code << 1) | 1u), static_cast<uint8_t>(it.len + 1)};
      stk[sp++] = {n.left, static_cast<uint16_t>(it.code << 1), static_cast<uint8_t>(it.len + 1)};
    }
  }
}

// ---------------------------------------------------------------------------
// Decoder Model & Context Management
// ---------------------------------------------------------------------------

void Vp6Decoder::EnsureDimensions(uint32_t w, uint32_t h) noexcept {
  if (width_ == w && height_ == h) return;
  width_ = w;
  height_ = h;
  mb_cols_ = static_cast<int>(w / 16u);
  mb_rows_ = static_cast<int>(h / 16u);
  mb_stride_ = mb_cols_ + 6;
  mb_total_rows_ = mb_rows_ + 6;

  const size_t total_mbs = static_cast<size_t>(mb_stride_) * static_cast<size_t>(mb_total_rows_);
  mb_modes_.assign(total_mbs, 1u);  // CODE_INTRA = 1 on borders
  mb_mvs_.assign(total_mbs, Vp6Mv{0, 0});

  above_y_.resize(static_cast<size_t>(mb_stride_ * 2 + 8));
  above_u_.resize(static_cast<size_t>(mb_stride_ + 8));
  above_v_.resize(static_cast<size_t>(mb_stride_ + 8));
}

void Vp6Decoder::ResetKeyframeModels(bool interlaced) noexcept {
  // Default mode probs (kModeDefProbs[80]: 3 types * 20 bytes = [diff[10], same[10]])
  for (int t = 0; t < 3; ++t) {
    std::memcpy(mode_diff_probs_[t], &tables::kModeDefProbs[t * 20], 10);
    std::memcpy(mode_same_probs_[t], &tables::kModeDefProbs[t * 20 + 10], 10);
  }
  BuildModeTrees();

  // Default MV probs (verified in sub_82607BE0 lines 18297-18320)
  mv_is_short_[0] = tables::kMvDefSig[0];      // 162
  mv_is_short_[1] = tables::kMvDefSig[1];      // 164
  mv_sign_[0]     = tables::kMvDefIsShort[0];  // 128
  mv_sign_[1]     = tables::kMvDefIsShort[1];  // 128
  std::memcpy(mv_short_, tables::kMvDefShort, sizeof(mv_short_));
  std::memcpy(mv_long_, tables::kMvDefLong, sizeof(mv_long_));

  // Clear all MB modes to CODE_INTRA (1) and zero MVs
  std::fill(mb_modes_.begin(), mb_modes_.end(), uint8_t{1});
  std::fill(mb_mvs_.begin(), mb_mvs_.end(), Vp6Mv{0, 0});

  // Default scan bands & order
  std::memcpy(scan_bands_,
              interlaced ? tables::kDefCoeffReorderIntl : tables::kDefCoeffReorderProg,
              64);
  BuildScanOrder();
}

int Vp6Decoder::DecodeModeDiff() noexcept {
  // Exact match to sub_8260D6D0
  if (!bool_hdr_.GetBit(205)) return 0;
  const int sign = bool_hdr_.GetBitEq() ? -1 : 1;
  if (!bool_hdr_.GetBit(171)) {
    const int mag = bool_hdr_.GetBit(83) ? 4 : 8;  // 1 << (3 - bit) -> 8 or 4
    return sign * mag;
  }
  if (!bool_hdr_.GetBit(199)) {
    if (bool_hdr_.GetBit(140)) return sign * 12;
    if (bool_hdr_.GetBit(125)) return sign * 16;
    if (bool_hdr_.GetBit(104)) return sign * 20;
    return sign * 24;
  }
  return sign * static_cast<int>(bool_hdr_.GetBits(7) << 2);
}

void Vp6Decoder::UpdateModeProbs() noexcept {
  // Exact match to sub_8260D7D0
  for (int t = 0; t < 3; ++t) {
    if (bool_hdr_.GetBit(174)) {
      const uint32_t idx = bool_hdr_.GetBits(4);
      const uint8_t* vq = tables::kModeVq[t][idx];
      for (int m = 0; m < 10; ++m) {
        mode_same_probs_[t][m] = vq[m * 2];
        mode_diff_probs_[t][m] = vq[m * 2 + 1];
      }
    }
    if (bool_hdr_.GetBit(254)) {
      for (int m = 0; m < 10; ++m) {
        const int ds = DecodeModeDiff();
        mode_same_probs_[t][m] = static_cast<uint8_t>(std::clamp(static_cast<int>(mode_same_probs_[t][m]) + ds, 0, 255));
        const int dd = DecodeModeDiff();
        mode_diff_probs_[t][m] = static_cast<uint8_t>(std::clamp(static_cast<int>(mode_diff_probs_[t][m]) + dd, 0, 255));
      }
    }
  }
  BuildModeTrees();
}

void Vp6Decoder::BuildModeTrees() noexcept {
  // Exact match to sub_8260D4A8
  for (int prev = 0; prev < 10; ++prev) {
    for (int t = 0; t < 3; ++t) {
      uint32_t w[10];
      uint32_t total = 0;
      for (int m = 0; m < 10; ++m) {
        w[m] = (m == prev) ? 0u : static_cast<uint32_t>(mode_diff_probs_[t][m]) * 100u;
        total += w[m];
      }

      const uint32_t same_p = mode_same_probs_[t][prev];
      const uint32_t diff_p = mode_diff_probs_[t][prev];
      mode_same_tree_prob_[t][prev] =
          static_cast<uint8_t>(255u - (same_p * 255u) / (diff_p + same_p + 1u));

      const uint32_t s_02 = w[0] + w[2];
      const uint32_t s_34 = w[3] + w[4];
      const uint32_t s_left = s_02 + s_34;
      const uint32_t s_17 = w[1] + w[7];
      const uint32_t s_56 = w[5] + w[6];
      const uint32_t s_89 = w[8] + w[9];
      const uint32_t s_5689 = s_56 + s_89;
      const uint32_t s_right = s_17 + s_5689;

      uint8_t* tr = mode_tree_[t][prev];
      tr[0] = static_cast<uint8_t>(1u + (s_left * 255u) / (total + 1u));
      tr[1] = static_cast<uint8_t>(1u + (s_02 * 255u) / (s_left + 1u));
      tr[2] = static_cast<uint8_t>(1u + (s_17 * 255u) / (s_right + 1u));
      tr[3] = static_cast<uint8_t>(1u + (w[0] * 255u) / (s_02 + 1u));
      tr[4] = static_cast<uint8_t>(1u + (w[3] * 255u) / (s_34 + 1u));
      tr[5] = static_cast<uint8_t>(1u + (w[1] * 255u) / (s_17 + 1u));
      tr[6] = static_cast<uint8_t>(1u + (s_56 * 255u) / (s_5689 + 1u));
      tr[7] = static_cast<uint8_t>(1u + (w[5] * 255u) / (s_56 + 1u));
      tr[8] = static_cast<uint8_t>(1u + (w[8] * 255u) / (s_89 + 1u));
    }
  }
}

void Vp6Decoder::UpdateMvProbs() noexcept {
  // Exact match to sub_8260D2D0
  auto read_prob = [&]() -> uint8_t {
    uint32_t p = bool_hdr_.GetBits(7) << 1;
    return static_cast<uint8_t>(p == 0 ? 1u : p);
  };
  for (int comp = 0; comp < 2; ++comp) {
    if (bool_hdr_.GetBit(tables::kMvUpdatePct[comp][0])) {
      mv_is_short_[comp] = read_prob();
    }
    if (bool_hdr_.GetBit(tables::kMvUpdatePct[comp][1])) {
      mv_sign_[comp] = read_prob();
    }
  }
  for (int comp = 0; comp < 2; ++comp) {
    for (int i = 0; i < 7; ++i) {
      if (bool_hdr_.GetBit(tables::kMvUpdatePct[comp][2 + i])) {
        mv_short_[comp][i] = read_prob();
      }
    }
  }
  for (int comp = 0; comp < 2; ++comp) {
    for (int i = 0; i < 8; ++i) {
      if (bool_hdr_.GetBit(tables::kMvUpdatePct[comp][9 + i])) {
        mv_long_[comp][i] = read_prob();
      }
    }
  }
}

void Vp6Decoder::BuildScanOrder() noexcept {
  // Exact match to sub_82606CB0
  scan_order_[0] = 0;
  int pos = 1;
  for (uint8_t band = 0; band < 16; ++band) {
    for (int i = 1; i < 64; ++i) {
      if (scan_bands_[i] == band) {
        scan_order_[pos++] = static_cast<uint8_t>(i);
      }
    }
  }
  uint8_t max_pos = 0;
  for (int i = 0; i < 64; ++i) {
    if (scan_order_[i] > max_pos) max_pos = scan_order_[i];
    eob_max_pos_[i] = static_cast<uint8_t>(max_pos + 1);
  }
}

void Vp6Decoder::UpdateCoeffProbs(uint8_t frame_type) noexcept {
  // Exact match to sub_82607270 (including shared last_prob[11] across DC & AC!)
  uint8_t last_prob[11];
  std::memset(last_prob, 128, sizeof(last_prob));

  auto read_prob = [&]() -> uint8_t {
    uint32_t p = bool_hdr_.GetBits(7) << 1;
    return static_cast<uint8_t>(p == 0 ? 1u : p);
  };

  // 1. DC probabilities: [2 planes][11 nodes]
  for (int plane = 0; plane < 2; ++plane) {
    for (int node = 0; node < 11; ++node) {
      if (bool_hdr_.GetBit(tables::kDccvPct[plane][node])) {
        const uint8_t p = read_prob();
        last_prob[node] = p;
        dc_probs_[plane][node] = p;
      } else if (frame_type == 0) {
        dc_probs_[plane][node] = last_prob[node];
      }
    }
  }

  // 2. Default zero-run probs on keyframe
  if (frame_type == 0) {
    std::memcpy(runv_probs_, tables::kDefRunv, sizeof(runv_probs_));
  }

  // 3. Scan order update
  if (bool_hdr_.GetBit(128)) {
    for (int i = 1; i < 64; ++i) {
      if (bool_hdr_.GetBit(tables::kPcrPct[i])) {
        scan_bands_[i] = static_cast<uint8_t>(bool_hdr_.GetBits(4));
      }
    }
    BuildScanOrder();
  }

  // 4. Zero-run prob updates: [2 ctx][14 nodes]
  for (int ctx = 0; ctx < 2; ++ctx) {
    for (int node = 0; node < 14; ++node) {
      if (bool_hdr_.GetBit(tables::kRunvPct[ctx][node])) {
        runv_probs_[ctx][node] = read_prob();
      }
    }
  }

  // 5. AC prob updates: bitstream order is [ctx=0..2][plane=0..1][band=0..5][node=0..10]
  int pct_idx = 0;
  for (int ctx = 0; ctx < 3; ++ctx) {
    for (int plane = 0; plane < 2; ++plane) {
      for (int band = 0; band < 6; ++band) {
        for (int node = 0; node < 11; ++node) {
          if (bool_hdr_.GetBit(tables::kRactPct[pct_idx++])) {
            const uint8_t p = read_prob();
            last_prob[node] = p;
            ac_probs_[plane][ctx][band][node] = p;
          } else if (frame_type == 0) {
            ac_probs_[plane][ctx][band][node] = last_prob[node];
          }
        }
      }
    }
  }

  ExpandDcModels();
}

void Vp6Decoder::ExpandDcModels() noexcept {
  // Exact match to sub_8260D200
  for (int plane = 0; plane < 2; ++plane) {
    for (int ctx = 0; ctx < 3; ++ctx) {
      for (int node = 0; node < 5; ++node) {
        const int32_t mul = tables::kExpandModels[node][ctx][0];
        const int32_t add = tables::kExpandModels[node][ctx][1];
        int32_t v = ((static_cast<int32_t>(dc_probs_[plane][node]) * mul + 128) >> 8) + add;
        dc_node_ctx_[plane][ctx][node] = static_cast<uint8_t>(std::clamp(v, 1, 255));
      }
    }
  }
}

void Vp6Decoder::BuildAllHuffTables() noexcept {
  uint32_t counts[12];
  for (int plane = 0; plane < 2; ++plane) {
    CoeffProbsToCounts(dc_probs_[plane], counts);
    dc_huff_[plane].Build(counts, 12);
  }
  for (int ctx = 0; ctx < 2; ++ctx) {
    RunProbsToCounts(runv_probs_[ctx], counts);
    run_huff_[ctx].Build(counts, 9);
  }
  for (int ctx = 0; ctx < 3; ++ctx) {
    for (int plane = 0; plane < 2; ++plane) {
      for (int band = 0; band < 6; ++band) {
        CoeffProbsToCounts(ac_probs_[plane][ctx][band], counts);
        ac_huff_[ctx][plane][band].Build(counts, 12);
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Mode & Motion Vector Decoding
// ---------------------------------------------------------------------------

void Vp6Decoder::FindMvRefs(int mb_row, int mb_col, uint8_t target_ref,
                            Vp6Mv& nearest, Vp6Mv& near_mv,
                            int& mv_type, int& nearest_pos) const noexcept {
  // Exact match to sub_826093D8
  nearest = {0, 0};
  near_mv = {0, 0};
  nearest_pos = 12;
  int found = 0;

  for (int i = 0; i < 12; ++i) {
    const int nr = mb_row + kMvNeighborOffsets[i][0];
    const int nc = mb_col + kMvNeighborOffsets[i][1];
    const int idx = nr * mb_stride_ + nc;
    const uint8_t mode = mb_modes_[idx];
    if (kModeToRef[mode] != target_ref) continue;
    const Vp6Mv mv = mb_mvs_[idx];
    if (mv.x == 0 && mv.y == 0) continue;

    if (found == 0) {
      nearest = mv;
      nearest_pos = i;
      found = 1;
    } else if (mv.x != nearest.x || mv.y != nearest.y) {
      near_mv = mv;
      found = 2;
      break;
    }
  }

  // Return code mapping: 0 MVs -> type 1, 1 MV -> type 2, 2+ MVs -> type 0
  if (found == 0) {
    mv_type = 1;
  } else if (found == 1) {
    mv_type = 2;
  } else {
    mv_type = 0;
  }
}

uint8_t Vp6Decoder::DecodeMbMode(uint8_t prev_mode, int mv_type) noexcept {
  // Exact match to sub_826084B8
  if (bool_hdr_.GetBit(mode_same_tree_prob_[mv_type][prev_mode])) {
    return prev_mode;
  }
  const uint8_t* tr = mode_tree_[mv_type][prev_mode];
  if (!bool_hdr_.GetBit(tr[0])) {
    if (!bool_hdr_.GetBit(tr[1])) {
      return bool_hdr_.GetBit(tr[3]) ? 2u : 0u;
    }
    return bool_hdr_.GetBit(tr[4]) ? 4u : 3u;
  }
  if (!bool_hdr_.GetBit(tr[2])) {
    return bool_hdr_.GetBit(tr[5]) ? 7u : 1u;
  }
  if (!bool_hdr_.GetBit(tr[6])) {
    return bool_hdr_.GetBit(tr[7]) ? 6u : 5u;
  }
  return bool_hdr_.GetBit(tr[8]) ? 9u : 8u;
}

uint8_t Vp6Decoder::DecodeSubMode() noexcept {
  // Exact match to sub_82608398: 2 equiprobable bits -> {0, 2, 3, 4}
  static constexpr uint8_t kSubModeMap[4] = {0, 2, 3, 4};
  const uint32_t b0 = bool_hdr_.GetBit(128);
  const uint32_t b1 = bool_hdr_.GetBit(128);
  return kSubModeMap[(b0 << 1) | b1];
}

Vp6Mv Vp6Decoder::DecodeMv(bool /*is_golden*/, const Vp6Mv& nearest,
                           int nearest_pos) noexcept {
  // Exact match to sub_82608A18
  int16_t pred[2] = {0, 0};
  if (nearest_pos < 2) {
    pred[0] = nearest.x;
    pred[1] = nearest.y;
  }
  int16_t out[2] = {0, 0};

  for (int comp = 0; comp < 2; ++comp) {
    int32_t val = 0;
    if (!bool_hdr_.GetBit(mv_is_short_[comp])) {
      // Short MV (0..7)
      const uint8_t* s = mv_short_[comp];
      if (!bool_hdr_.GetBit(s[0])) {
        if (!bool_hdr_.GetBit(s[1])) {
          val = static_cast<int32_t>(bool_hdr_.GetBit(s[2]));
        } else {
          val = 2 + static_cast<int32_t>(bool_hdr_.GetBit(s[3]));
        }
      } else {
        if (!bool_hdr_.GetBit(s[4])) {
          val = 4 + static_cast<int32_t>(bool_hdr_.GetBit(s[5]));
        } else {
          val = 6 + static_cast<int32_t>(bool_hdr_.GetBit(s[6]));
        }
      }
    } else {
      // Long MV (8..255)
      const uint8_t* l = mv_long_[comp];
      val  = static_cast<int32_t>(bool_hdr_.GetBit(l[0]));
      val |= static_cast<int32_t>(bool_hdr_.GetBit(l[1])) << 1;
      val |= static_cast<int32_t>(bool_hdr_.GetBit(l[2])) << 2;
      val |= static_cast<int32_t>(bool_hdr_.GetBit(l[7])) << 7;
      val |= static_cast<int32_t>(bool_hdr_.GetBit(l[6])) << 6;
      val |= static_cast<int32_t>(bool_hdr_.GetBit(l[5])) << 5;
      val |= static_cast<int32_t>(bool_hdr_.GetBit(l[4])) << 4;
      if (val & 0xF0) {
        val |= static_cast<int32_t>(bool_hdr_.GetBit(l[3])) << 3;
      } else {
        val += 8;
      }
    }

    if (val != 0 && bool_hdr_.GetBit(mv_sign_[comp])) {
      val = -val;
    }
    out[comp] = static_cast<int16_t>(pred[comp] + val);
  }
  return Vp6Mv{out[0], out[1]};
}

// ---------------------------------------------------------------------------
// Coefficient Decoding (Huffman & Boolean)
// ---------------------------------------------------------------------------

uint32_t Vp6Decoder::ReadEobRun() noexcept {
  uint32_t v = huff_reader_.GetBits(2) + 1u;
  if (v == 3u) {
    v = huff_reader_.GetBits(2) + 3u;
  } else if (v == 4u) {
    if (huff_reader_.GetBit() == 0u) {
      v = huff_reader_.GetBits(2) + 7u;
    } else {
      v = huff_reader_.GetBits(6) + 11u;
    }
  }
  return v;
}

int Vp6Decoder::DecodeBlockHuffman(int plane, int16_t* coeffs) noexcept {
  // Exact match to sub_82609E90 Huffman path
  std::memset(coeffs, 0, 64 * sizeof(int16_t));
  int prev_ctx = 0;

  // 1. DC coefficient (index 0)
  if (dc_zero_run_[plane] > 0) {
    dc_zero_run_[plane]--;
    prev_ctx = 0;
  } else {
    const uint32_t tok = huff_reader_.DecodeHuff(dc_huff_[plane]);
    if (tok == 11u) {
      return eob_max_pos_[0];  // EOB at DC -> 1 (DC only)
    }
    if (tok == 0u) {
      const uint32_t er = ReadEobRun();
      dc_zero_run_[plane] = static_cast<int>(er) - 1;
      prev_ctx = 0;
    } else {
      uint32_t val = kTokenBase[tok];
      if (tok > 4u) {
        val += huff_reader_.GetBits(tok <= 9u ? static_cast<int>(tok - 4u) : 11);
      }
      const uint32_t sign = huff_reader_.GetBit();
      coeffs[0] = static_cast<int16_t>(sign ? -static_cast<int32_t>(val) : static_cast<int32_t>(val));
      prev_ctx = (val == 1u) ? 1 : 2;
    }
  }

  // 2. AC coefficients (indices 1..63)
  if (ac_eob_run_[plane] > 0) {
    ac_eob_run_[plane]--;
    return eob_max_pos_[0];
  }

  int idx = 1;
  while (idx < 64) {
    const uint32_t band = kHuffCoeffBand[idx];
    const uint32_t tok = huff_reader_.DecodeHuff(ac_huff_[prev_ctx][plane][band]);
    if (tok == 11u) {
      if (idx == 1) {
        ac_eob_run_[plane] = static_cast<int>(ReadEobRun()) - 1;
      }
      break;
    }
    if (tok == 0u) {
      const int rctx = (idx < 6) ? 0 : 1;
      const uint32_t run = huff_reader_.DecodeHuff(run_huff_[rctx]);
      if (run < 8u) {
        idx += static_cast<int>(run + 1u);
      } else {
        idx += static_cast<int>(huff_reader_.GetBits(6) + 9u);
      }
      prev_ctx = 0;
    } else {
      uint32_t val = kTokenBase[tok];
      if (tok > 4u) {
        val += huff_reader_.GetBits(tok <= 9u ? static_cast<int>(tok - 4u) : 11);
      }
      const uint32_t sign = huff_reader_.GetBit();
      coeffs[kZigZag[scan_order_[idx]]] =
          static_cast<int16_t>(sign ? -static_cast<int32_t>(val) : static_cast<int32_t>(val));
      prev_ctx = (val == 1u) ? 1 : 2;
      idx++;
    }
  }

  const int last = std::clamp(idx - 1, 0, 63);
  return eob_max_pos_[last];
}

int Vp6Decoder::DecodeBlockBool(int plane, BlockContext& above,
                                BlockContext& left, int16_t* coeffs) noexcept {
  // Exact match to sub_82607720
  std::memset(coeffs, 0, 64 * sizeof(int16_t));

  auto decode_cat_val = [&](uint32_t cat) -> int32_t {
    const ExtraBitSpec& eb = kExtraBits[cat];
    int32_t val = eb.base;
    for (int b = eb.bits_m1; b >= 0; --b) {
      val += static_cast<int32_t>(bool_coeff_.GetBit(eb.probs[b])) << b;
    }
    return val;
  };

  int prev_ctx = 0;
  const int dc_ctx = static_cast<int>(above.not_zero_dc) + static_cast<int>(left.not_zero_dc);
  const uint8_t* dp = dc_node_ctx_[plane][dc_ctx];
  const uint8_t* dp_full = dc_probs_[plane];

  if (!bool_coeff_.GetBit(dp[0])) {
    above.not_zero_dc = 0;
    left.not_zero_dc = 0;
    prev_ctx = 0;
  } else {
    above.not_zero_dc = 1;
    left.not_zero_dc = 1;
    int32_t val = 1;
    if (!bool_coeff_.GetBit(dp[2])) {
      val = 1;
      prev_ctx = 1;
    } else {
      prev_ctx = 2;
      if (!bool_coeff_.GetBit(dp[3])) {
        if (!bool_coeff_.GetBit(dp[4])) {
          val = 2;
        } else {
          val = 3 + static_cast<int32_t>(bool_coeff_.GetBit(dp_full[5]));
        }
      } else {
        uint32_t cat;
        if (!bool_coeff_.GetBit(dp_full[6])) {
          cat = 5u + bool_coeff_.GetBit(dp_full[7]);
        } else if (!bool_coeff_.GetBit(dp_full[8])) {
          cat = 7u + bool_coeff_.GetBit(dp_full[9]);
        } else {
          cat = 9u + bool_coeff_.GetBit(dp_full[10]);
        }
        val = decode_cat_val(cat);
      }
    }
    const uint32_t sign = bool_coeff_.GetBitEq();
    coeffs[0] = static_cast<int16_t>(sign ? -val : val);
  }

  int idx = 1;
  while (idx < 64) {
    const uint32_t band = kCoeffBand[idx];
    const uint8_t* ap = ac_probs_[plane][prev_ctx][band];

    if (idx == 1 || prev_ctx != 0) {
      if (!bool_coeff_.GetBit(ap[0])) {
        if (!bool_coeff_.GetBit(ap[1])) {
          break;  // EOB
        }
        // Zero run
        prev_ctx = 0;
        const uint8_t* rp = runv_probs_[idx >= 6 ? 1 : 0];
        int run;
        if (!bool_coeff_.GetBit(rp[0])) {
          if (!bool_coeff_.GetBit(rp[1])) {
            run = 1 + static_cast<int>(bool_coeff_.GetBit(rp[2]));
          } else {
            run = 3 + static_cast<int>(bool_coeff_.GetBit(rp[3]));
          }
        } else if (!bool_coeff_.GetBit(rp[4])) {
          if (!bool_coeff_.GetBit(rp[5])) {
            run = 5 + static_cast<int>(bool_coeff_.GetBit(rp[6]));
          } else {
            run = 7 + static_cast<int>(bool_coeff_.GetBit(rp[7]));
          }
        } else {
          run = 9;
          for (int k = 0; k < 6; ++k) {
            run += static_cast<int>(bool_coeff_.GetBit(rp[8 + k])) << k;
          }
        }
        idx += run;
        continue;
      }
    }

    // Non-zero AC coefficient
    int32_t val = 1;
    if (!bool_coeff_.GetBit(ap[2])) {
      val = 1;
      prev_ctx = 1;
    } else {
      prev_ctx = 2;
      if (!bool_coeff_.GetBit(ap[3])) {
        if (!bool_coeff_.GetBit(ap[4])) {
          val = 2;
        } else {
          val = 3 + static_cast<int32_t>(bool_coeff_.GetBit(ap[5]));
        }
      } else {
        uint32_t cat;
        if (!bool_coeff_.GetBit(ap[6])) {
          cat = 5u + bool_coeff_.GetBit(ap[7]);
        } else if (!bool_coeff_.GetBit(ap[8])) {
          cat = 7u + bool_coeff_.GetBit(ap[9]);
        } else {
          cat = 9u + bool_coeff_.GetBit(ap[10]);
        }
        val = decode_cat_val(cat);
      }
    }
    const uint32_t sign = bool_coeff_.GetBitEq();
    coeffs[kZigZag[scan_order_[idx]]] = static_cast<int16_t>(sign ? -val : val);
    idx++;
  }

  const int last = std::clamp(idx - 1, 0, 63);
  return eob_max_pos_[last];
}

// ---------------------------------------------------------------------------
// Block Reconstruction (IDCT + MC + Clamping)
// ---------------------------------------------------------------------------

void Vp6Decoder::ReconstructBlock(int blk_idx, int /*plane012*/, uint8_t mb_mode,
                                  const Vp6Mv& mv, int eob, int16_t* coeffs,
                                  uint8_t* dst, const uint8_t* ref_last,
                                  const uint8_t* ref_golden,
                                  int stride, int pixel_offset,
                                  int dc_q, int ac_q) noexcept {
  uint8_t* dst_blk = dst + pixel_offset;

  const bool dc_only = (eob <= 1);
  int16_t dc_px = 0;
  alignas(32) int16_t diff[64];
  if (dc_only) {
    dc_px = static_cast<int16_t>((static_cast<int32_t>(coeffs[0]) * dc_q + 15) >> 5);
  } else {
    Idct8x8Avx2(coeffs, dc_q, ac_q, diff);
  }

  // Mode 1: INTRA
  if (mb_mode == 1u) {
    if (dc_only) {
      StoreIntraDcOnly8x8(dst_blk, stride, dc_px);
    } else {
      StoreIntra8x8(dst_blk, stride, diff);
    }
    return;
  }

  // Mode 0 (INTER_NO_MV -> Last) or Mode 5 (GOLDEN_NO_MV -> Golden)
  if (!kModeUsesMv[mb_mode]) {
    const uint8_t* ref_blk = ((mb_mode == 5u) ? ref_golden : ref_last) + pixel_offset;
    if (dc_only) {
      ReconFullPelDcOnly8x8(dst_blk, ref_blk, stride, dc_px);
    } else {
      ReconFullPel8x8(dst_blk, ref_blk, stride, diff);
    }
    return;
  }

  // Motion-compensated Inter block (modes 2,3,4,6,7,8,9)
  const uint8_t* ref_base = (kModeToRef[mb_mode] == 2u) ? ref_golden : ref_last;
  int ix, iy, fx, fy;
  if (blk_idx < 4) {
    // Luma: quarter-pel MV -> arithmetic right shift by 2, frac in eighth-pels = (mv & 3) * 2
    ix = mv.x >> 2;
    iy = mv.y >> 2;
    fx = (mv.x & 3) << 1;
    fy = (mv.y & 3) << 1;
  } else {
    // Chroma: eighth-pel MV -> arithmetic right shift by 3, frac in eighth-pels = (mv & 7)
    ix = mv.x >> 3;
    iy = mv.y >> 3;
    fx = mv.x & 7;
    fy = mv.y & 7;
  }

  const uint8_t* ref_blk = ref_base + pixel_offset + iy * stride + ix;

  if (fx == 0 && fy == 0) {
    if (dc_only) {
      ReconFullPelDcOnly8x8(dst_blk, ref_blk, stride, dc_px);
    } else {
      ReconFullPel8x8(dst_blk, ref_blk, stride, diff);
    }
  } else {
    alignas(16) uint16_t pred[64];
    PredictBilinear8x8(ref_blk, stride, fx, fy, pred);
    if (dc_only) {
      ReconFromPredDcOnly8x8(dst_blk, stride, pred, dc_px);
    } else {
      ReconFromPred8x8(dst_blk, stride, pred, diff);
    }
  }
}

// ---------------------------------------------------------------------------
// Top-Level Frame Decode
// ---------------------------------------------------------------------------

bool Vp6Decoder::DecodeFrame(const uint8_t* src, size_t src_size,
                             uint8_t* dst_frame,
                             const uint8_t* last_frame,
                             const uint8_t* golden_frame,
                             const Vp6YuvPlaneDesc& desc,
                             Vp6FrameHeader* out_header) noexcept {
  if (!src || src_size < 6 || !dst_frame) return false;

  Vp6FrameHeader hdr{};
  const uint8_t b0 = src[0];
  hdr.frame_type = (b0 >> 7) & 1u;
  hdr.quant = (b0 >> 1) & 0x3Fu;
  hdr.separated_coeff = b0 & 1u;

  if (hdr.frame_type == 0) {
    if (src_size < 10) return false;
    const uint8_t b1 = src[1];
    hdr.version = (b1 >> 3) & 0x1Fu;
    hdr.profile = (b1 >> 1) & 0x03u;
    hdr.interlaced = b1 & 1u;
    hdr.coeff_offset = static_cast<uint16_t>((src[2] << 8) | src[3]);
    bool_hdr_.Init(src + 4, src_size - 4);

    const uint32_t mb_rows = bool_hdr_.GetBits(8);
    const uint32_t mb_cols = bool_hdr_.GetBits(8);
    (void)bool_hdr_.GetBits(8);  // disp_rows
    (void)bool_hdr_.GetBits(8);  // disp_cols
    (void)bool_hdr_.GetBits(2);  // scaling_mode
    hdr.use_huffman = static_cast<uint8_t>(bool_hdr_.GetBit(128));
    hdr.refresh_golden = 1;
    hdr.width = mb_cols * 16u;
    hdr.height = mb_rows * 16u;
  } else {
    hdr.coeff_offset = static_cast<uint16_t>((src[1] << 8) | src[2]);
    bool_hdr_.Init(src + 3, src_size - 3);
    hdr.refresh_golden = static_cast<uint8_t>(bool_hdr_.GetBit(128));
    hdr.use_huffman = static_cast<uint8_t>(bool_hdr_.GetBit(128));
    hdr.width = desc.width;
    hdr.height = desc.height;
  }

  if (hdr.coeff_offset >= src_size) return false;
  if (hdr.width != desc.width || hdr.height != desc.height) return false;

  EnsureDimensions(desc.width, desc.height);

  // Initialize partition 2 reader (Huffman or Boolean)
  if (hdr.use_huffman) {
    huff_reader_.Init(src + hdr.coeff_offset, src_size - hdr.coeff_offset);
  } else {
    bool_coeff_.Init(src + hdr.coeff_offset, src_size - hdr.coeff_offset);
  }

  // Update frame-level models
  uint8_t prev_mb_mode = 0;
  if (hdr.frame_type == 0) {
    ResetKeyframeModels(hdr.interlaced != 0);
  } else {
    UpdateModeProbs();
    UpdateMvProbs();
    prev_mb_mode = 0;  // sub_82607BE0 line 18272: pbi+516 = 0
  }

  UpdateCoeffProbs(hdr.frame_type);

  if (hdr.use_huffman) {
    BuildAllHuffTables();
  }

  // Interlaced MB probability (only present when interlaced == 1)
  uint8_t il_prob = 0;
  if (hdr.interlaced) {
    il_prob = static_cast<uint8_t>(bool_hdr_.GetBits(8));
  }
  (void)il_prob;

  // Reset per-frame above DC contexts & last_dc (exact match to sub_826075F8!)
  for (auto& c : above_y_) c = BlockContext{0, 4, 0};
  for (auto& c : above_u_) c = BlockContext{0, 4, 0};
  for (auto& c : above_v_) c = BlockContext{0, 4, 0};

  // Exact VP6.1 quirk verified in sub_826075F8 lines 18189-18210:
  // Y Intra = 0, U Intra = 128, V Intra = 128; all Inter/Golden = 0.
  last_dc_[0][0] = 0;   last_dc_[0][1] = 0; last_dc_[0][2] = 0;
  last_dc_[1][0] = 128; last_dc_[1][1] = 0; last_dc_[1][2] = 0;
  last_dc_[2][0] = 128; last_dc_[2][1] = 0; last_dc_[2][2] = 0;

  dc_zero_run_[0] = 0;
  dc_zero_run_[1] = 0;
  ac_eob_run_[0] = 0;
  ac_eob_run_[1] = 0;

  const int dc_q = static_cast<int>(tables::kDcQuant[hdr.quant]) * 4;
  const int ac_q = static_cast<int>(tables::kAcQuant[hdr.quant]) * 4;

  const int y_stride = static_cast<int>(desc.y_stride);
  const int uv_stride = static_cast<int>(desc.uv_stride);
  const int u_off = static_cast<int>(desc.u_offset);
  const int v_off = static_cast<int>(desc.v_offset);

  alignas(32) int16_t coeffs[64];

  // Active macroblock loop: rows 3 .. mb_rows_+2, cols 3 .. mb_cols_+2
  // (3 border MBs on each side correspond to 48px Y / 24px UV padding).
  for (int mb_row = 3; mb_row < mb_rows_ + 3; ++mb_row) {
    // Reset left DC contexts at start of each MB row (sub_82607568)
    BlockContext left_y0{0, 4, 0};
    BlockContext left_y1{0, 4, 0};
    BlockContext left_u{0, 4, 0};
    BlockContext left_v{0, 4, 0};

    for (int mb_col = 3; mb_col < mb_cols_ + 3; ++mb_col) {
      uint8_t mb_mode = 1u;  // CODE_INTRA
      Vp6Mv blk_mv[6]{};

      if (hdr.frame_type != 0) {
        Vp6Mv nearest_last{}, near_last{};
        int mv_type = 1;
        int nearest_pos_last = 12;
        FindMvRefs(mb_row, mb_col, 1u, nearest_last, near_last, mv_type, nearest_pos_last);

        mb_mode = DecodeMbMode(prev_mb_mode, mv_type);
        prev_mb_mode = mb_mode;

        const int mb_idx = mb_row * mb_stride_ + mb_col;
        mb_modes_[mb_idx] = mb_mode;

        if (mb_mode == 7u) {
          // INTER_FOURMV: 4 independent luma block sub-modes & MVs
          uint8_t sub_modes[4];
          for (int b = 0; b < 4; ++b) {
            sub_modes[b] = DecodeSubMode();
          }
          int32_t sum_x = 0;
          int32_t sum_y = 0;
          for (int b = 0; b < 4; ++b) {
            if (sub_modes[b] == 0u) {
              blk_mv[b] = {0, 0};
            } else if (sub_modes[b] == 3u) {
              blk_mv[b] = nearest_last;
            } else if (sub_modes[b] == 4u) {
              blk_mv[b] = near_last;
            } else {
              blk_mv[b] = DecodeMv(false, nearest_last, nearest_pos_last);
            }
            sum_x += blk_mv[b].x;
            sum_y += blk_mv[b].y;
          }
          // Stored MB MV is block 3's MV; chroma MV = rounded average of 4 blocks
          // (exact match to sub_8260C670 lines 19206-19277)
          mb_mvs_[mb_idx] = blk_mv[3];
          const int16_t cx = static_cast<int16_t>((sum_x + 1 + (sum_x >= 0 ? 1 : 0)) >> 2);
          const int16_t cy = static_cast<int16_t>((sum_y + 1 + (sum_y >= 0 ? 1 : 0)) >> 2);
          blk_mv[4] = {cx, cy};
          blk_mv[5] = {cx, cy};
        } else {
          Vp6Mv mv{0, 0};
          if (mb_mode == 2u) {
            mv = DecodeMv(false, nearest_last, nearest_pos_last);
          } else if (mb_mode == 3u) {
            mv = nearest_last;
          } else if (mb_mode == 4u) {
            mv = near_last;
          } else if (mb_mode == 6u || mb_mode == 8u || mb_mode == 9u) {
            Vp6Mv nearest_gold{}, near_gold{};
            int mv_type_g = 1;
            int nearest_pos_gold = 12;
            FindMvRefs(mb_row, mb_col, 2u, nearest_gold, near_gold, mv_type_g, nearest_pos_gold);
            if (mb_mode == 6u) {
              mv = DecodeMv(true, nearest_gold, nearest_pos_gold);
            } else if (mb_mode == 8u) {
              mv = nearest_gold;
            } else {
              mv = near_gold;
            }
          }
          mb_mvs_[mb_idx] = mv;
          for (int b = 0; b < 6; ++b) blk_mv[b] = mv;
        }
      }

      const uint8_t ref = kModeToRef[mb_mode];

      auto decode_and_recon = [&](int blk, int plane012, int huff_plane,
                                  BlockContext& above_ctx, BlockContext& left_ctx,
                                  int stride, int pix_off) {
        const int eob = hdr.use_huffman
                            ? DecodeBlockHuffman(huff_plane, coeffs)
                            : DecodeBlockBool(huff_plane, above_ctx, left_ctx, coeffs);

        // Exact VP6 DC Prediction (sub_826082F0)
        int32_t dc_pred = 0;
        int cnt = 0;
        if (left_ctx.ref_frame == ref) {
          dc_pred += left_ctx.dc;
          cnt++;
        }
        if (above_ctx.ref_frame == ref) {
          dc_pred += above_ctx.dc;
          cnt++;
        }
        if (cnt == 0) {
          dc_pred = last_dc_[plane012][ref];
        } else if (cnt == 2) {
          // Signed truncating divide by 2 (matches sub_826082F0 lines 17822-17828)
          dc_pred = static_cast<int16_t>(dc_pred) / 2;
        }
        const int16_t final_dc = static_cast<int16_t>(coeffs[0] + dc_pred);
        coeffs[0] = final_dc;
        last_dc_[plane012][ref] = final_dc;
        left_ctx.dc = final_dc;
        above_ctx.dc = final_dc;
        left_ctx.ref_frame = ref;
        above_ctx.ref_frame = ref;

        ReconstructBlock(blk, plane012, mb_mode, blk_mv[blk], eob, coeffs,
                         dst_frame, last_frame, golden_frame,
                         stride, pix_off, dc_q, ac_q);
      };

      const int y_base_off = (mb_row * 16) * y_stride + (mb_col * 16);
      BlockContext& ay0 = above_y_[mb_col * 2];
      BlockContext& ay1 = above_y_[mb_col * 2 + 1];

      // 4 Luma blocks (Y0, Y1, Y2, Y3)
      decode_and_recon(0, 0, 0, ay0, left_y0, y_stride, y_base_off);
      decode_and_recon(1, 0, 0, ay1, left_y0, y_stride, y_base_off + 8);
      decode_and_recon(2, 0, 0, ay0, left_y1, y_stride, y_base_off + 8 * y_stride);
      decode_and_recon(3, 0, 0, ay1, left_y1, y_stride, y_base_off + 8 * y_stride + 8);

      // U (Cb) and V (Cr) chroma blocks
      const int uv_rel = (mb_row * 8) * uv_stride + (mb_col * 8);
      decode_and_recon(4, 1, 1, above_u_[mb_col], left_u, uv_stride, u_off + uv_rel);
      decode_and_recon(5, 2, 1, above_v_[mb_col], left_v, uv_stride, v_off + uv_rel);
    }
  }

  frames_decoded_++;
  if (out_header) *out_header = hdr;
  return true;
}

}  // namespace nascar09::video
