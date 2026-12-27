// nascar09 - Phase 1B: Native x86-64 AVX2/FMA RWAudioCore DSP & Codec Kernels
//
// Replaces the hottest emulated PPC / VMX128 / scalar-double kernels inside
// EA's RWAudioCore audio graph (which previously consumed ~41.9% of 1 CPU core
// on 43-car races) with zero-TLS-overhead leaf x86-64 AVX2/FMA routines:
//
//   Mixer / Gain / Panning / SubMix:
//     - sub_82610570 (20 callers): ScaleBuf       (dst[i] = src[i] * gain; eliminates dcbzl memset)
//     - sub_82610770 (16 callers): RampScaleBuf   (64-sample linear ramp + const tail; eliminates dcbzl)
//     - sub_826138F0 ( 5 callers): MacBuf         (dst[i] += src[i] * gain)
//     - sub_82613A60 ( 5 callers): RampMacBuf     (64-sample linear ramp MAC + const tail)
//     - sub_82614648 (11 callers): ScaleInplace   (buf[i] *= gain; all codec outputs)
//
//   Pitch Resampling & Filters (43 Car Engines):
//     - sub_82620588 (Resample):   Q16.16 linear interpolation resampler (eliminates fcfid stack spills)
//     - sub_82613298 ( 7 callers): Direct-Form-I 256-sample Biquad IIR filter (Pan3D LPF / EQ)
//     - sub_826225B0 ( 6 callers): Float32 dot product (Fir64 filters; eliminates lvlx/lvrx)
//
//   Master DAC Output:
//     - sub_8260DEE0 (Dac clamp):  In-place [min, max] float32 clamp
//     - sub_826144D0 (Dac pack):   6-ch / 4-ch / 2-ch / 1-ch planar-to-interleaved raw u32 pack
//
//   Native Codecs & Convolution Reverb:
//     - sub_8264F098 (EXm0 XMA2):  Mono & Stereo s16be ring-buffer -> planar f32be (1/32768)
//     - sub_8264E308 / sub_82646528 / sub_82633ED8 (3x EALayer3/MP3 32-band Polyphase Synthesis)
//     - sub_8264D710 / sub_82645930 / sub_826332E0 (3x EALayer3/MP3 Lee DCT32)
//     - sub_82611838 (ReverbIR1):  Partitioned convolution s16be IR x complex f32be FFT MAC
//
// Live toggle: `nascar09.native_rwac_dsp` (synchronized into `g_native_rwac_dsp`
// once per 5.33 ms DAC frame so every hot hook uses a single relaxed atomic load
// with ZERO TLS static guard overhead).

#include "generated/default/nascar09_funcs.h"
#include "n09_settings.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <rex/logging/log_category.h>

#if defined(__AVX2__) || defined(__SSE4_1__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace n09 {
namespace {
std::atomic<u64> g_rwac_dac_frames{0};
}  // namespace

void LogAudioDspStats() {
  REXLOG_INFO("[RWAC] Stats: native_rwac_dsp={} dac_frames={}",
              g_native_rwac_dsp.load(std::memory_order_relaxed) ? 1 : 0,
              g_rwac_dac_frames.load(std::memory_order_relaxed));
}
}  // namespace n09

namespace nascar09::audio {

namespace {

inline bool UseNativeDsp() noexcept {
  return n09::g_native_rwac_dsp.load(std::memory_order_relaxed);
}

inline float LoadBeF32(const u8* p) noexcept {
  u32 raw;
  std::memcpy(&raw, p, sizeof(raw));
  return std::bit_cast<float>(__builtin_bswap32(raw));
}

inline void StoreBeF32(u8* p, float v) noexcept {
  const u32 raw = __builtin_bswap32(std::bit_cast<u32>(v));
  std::memcpy(p, &raw, sizeof(raw));
}

inline i16 LoadBeI16(const u8* p) noexcept {
  u16 raw;
  std::memcpy(&raw, p, sizeof(raw));
  return static_cast<i16>(__builtin_bswap16(raw));
}

#if defined(__AVX2__) && defined(__FMA__)

inline __m256i Bswap32Mask256() noexcept {
  return _mm256_setr_epi8(
      3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12,
      3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}

inline __m128i Bswap32Mask128() noexcept {
  return _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}

inline __m128i Bswap16Mask128() noexcept {
  return _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
}

inline __m256 LoadBeF32x8(const u8* p, __m256i bswap) noexcept {
  const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
  return _mm256_castsi256_ps(_mm256_shuffle_epi8(v, bswap));
}

inline void StoreBeF32x8(u8* p, __m256 v, __m256i bswap) noexcept {
  const __m256i swapped = _mm256_shuffle_epi8(_mm256_castps_si256(v), bswap);
  _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), swapped);
}

inline float HorizontalSum256(__m256 v) noexcept {
  const __m128 lo = _mm256_castps256_ps128(v);
  const __m128 hi = _mm256_extractf128_ps(v, 1);
  __m128 sum = _mm_add_ps(lo, hi);
  sum = _mm_add_ps(sum, _mm_movehl_ps(sum, sum));
  sum = _mm_add_ss(sum, _mm_shuffle_ps(sum, sum, 0x55));
  return _mm_cvtss_f32(sum);
}

#endif  // __AVX2__ && __FMA__

// ============================================================================
// EXm0 XMA2 Ring-Buffer s16be -> f32be Helpers
// ============================================================================
constexpr float kInv32768 = 1.0f / 32768.0f;

inline void ConvertMonoS16BeToF32Be(u8* dst, const u8* src, i32 count) noexcept {
  i32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
  const __m128i bswap16 = Bswap16Mask128();
  const __m256i bswap32 = Bswap32Mask256();
  const __m256 vscale = _mm256_set1_ps(kInv32768);
  for (; i + 8 <= count; i += 8) {
    const __m128i raw16 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i * 2));
    const __m128i le16 = _mm_shuffle_epi8(raw16, bswap16);
    const __m256i i32v = _mm256_cvtepi16_epi32(le16);
    const __m256 fv = _mm256_mul_ps(_mm256_cvtepi32_ps(i32v), vscale);
    StoreBeF32x8(dst + i * 4, fv, bswap32);
  }
#endif
  for (; i < count; ++i) {
    StoreBeF32(dst + i * 4, static_cast<float>(LoadBeI16(src + i * 2)) * kInv32768);
  }
}

inline void ConvertStereoS16BeToF32Be(u8* dst0, u8* dst1, const u8* src, i32 count) noexcept {
  i32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
  // Extract & byte-swap 4 L samples into low 64 bits, and 4 R samples into low 64 bits.
  const __m128i deint_l = _mm_setr_epi8(1, 0, 5, 4, 9, 8, 13, 12, -1, -1, -1, -1, -1, -1, -1, -1);
  const __m128i deint_r = _mm_setr_epi8(3, 2, 7, 6, 11, 10, 15, 14, -1, -1, -1, -1, -1, -1, -1, -1);
  const __m256i bswap32 = Bswap32Mask256();
  const __m256 vscale = _mm256_set1_ps(kInv32768);
  for (; i + 8 <= count; i += 8) {
    const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i * 4));
    const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i * 4 + 16));
    const __m128i l8 = _mm_unpacklo_epi64(_mm_shuffle_epi8(a, deint_l), _mm_shuffle_epi8(b, deint_l));
    const __m128i r8 = _mm_unpacklo_epi64(_mm_shuffle_epi8(a, deint_r), _mm_shuffle_epi8(b, deint_r));
    const __m256 fl = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(l8)), vscale);
    const __m256 fr = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(r8)), vscale);
    StoreBeF32x8(dst0 + i * 4, fl, bswap32);
    StoreBeF32x8(dst1 + i * 4, fr, bswap32);
  }
#endif
  for (; i < count; ++i) {
    StoreBeF32(dst0 + i * 4, static_cast<float>(LoadBeI16(src + i * 4 + 0)) * kInv32768);
    StoreBeF32(dst1 + i * 4, static_cast<float>(LoadBeI16(src + i * 4 + 2)) * kInv32768);
  }
}

// ============================================================================
// EALayer3 / MP3 32-Band Polyphase Synthesis + Lee DCT32 (3 Identical Copies)
// ============================================================================
// Guest .rdata tables verified byte-identical across all 3 copies:
//   cos32[31]   at 0x820C0D40 (and 0x820B5C98)
//   decwin[544] at 0x820C3AF0 (and 0x820C04C0, 0x820B5418)
constexpr u32 kGuestMp3Cos32Addr = 0x820C0D40u;
constexpr u32 kGuestMp3DecwinAddr = 0x820C3AF0u;

alignas(32) float g_mp3_cos32[32] = {};
alignas(32) float g_mp3_decwin[544] = {};
std::atomic<u32> g_mp3_tables_state{0};  // 0=uninit, 1=initing, 2=ready

[[gnu::noinline]] void InitMp3TablesOnce(u8* base) noexcept {
  u32 expected = 0;
  if (g_mp3_tables_state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
    const u8* cos_src = static_cast<const u8*>(REX_RAW_ADDR(kGuestMp3Cos32Addr));
    for (u32 i = 0; i < 31; ++i) {
      g_mp3_cos32[i] = LoadBeF32(cos_src + i * 4u);
    }
    const u8* win_src = static_cast<const u8*>(REX_RAW_ADDR(kGuestMp3DecwinAddr));
    for (u32 i = 0; i < 544; ++i) {
      g_mp3_decwin[i] = LoadBeF32(win_src + i * 4u);
    }
    g_mp3_tables_state.store(2, std::memory_order_release);
  } else {
    while (g_mp3_tables_state.load(std::memory_order_acquire) != 2) {
      _mm_pause();
    }
  }
}

inline void EnsureMp3Tables(u8* base) noexcept {
  if (g_mp3_tables_state.load(std::memory_order_acquire) != 2) [[unlikely]] {
    InitMp3TablesOnce(base);
  }
}

// Verified Lee 32-point DCT-II (max error <= 1.04e-6 vs exact DCT-II & guest sub_8264D710).
// Writes out1[0..16] (stride 16 floats = 64B) = Y[16..0]
// and    out2[0..15] (stride 16 floats = 64B) = Y[16..31].
inline void Dct32Native(u8* base, u32 out1_va, u32 out2_va, u32 in_va) noexcept {
  EnsureMp3Tables(base);

  alignas(32) float inp[32];
  alignas(32) float b1[32];
  alignas(32) float b2[32];

  const u8* in_raw = static_cast<const u8*>(REX_RAW_ADDR(in_va));
#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = Bswap32Mask256();
  for (u32 i = 0; i < 32; i += 8) {
    _mm256_store_ps(inp + i, LoadBeF32x8(in_raw + i * 4u, bswap));
  }
  const __m256i rev8 = _mm256_setr_epi32(7, 6, 5, 4, 3, 2, 1, 0);

  // Stage 1: 32 -> 2 x 16 (AVX2 8-wide)
  for (u32 i = 0; i < 16; i += 8) {
    const __m256 a = _mm256_load_ps(inp + i);
    const __m256 b = _mm256_permutevar8x32_ps(_mm256_load_ps(inp + 24 - i), rev8);
    const __m256 c = _mm256_loadu_ps(g_mp3_cos32 + i);
    _mm256_store_ps(b1 + i, _mm256_add_ps(a, b));
    _mm256_store_ps(b1 + 16 + i, _mm256_mul_ps(_mm256_sub_ps(a, b), c));
  }

  // Stage 2: 2 x 16 -> 4 x 8 (AVX2 8-wide)
  const __m256 c16 = _mm256_loadu_ps(g_mp3_cos32 + 16);
  for (u32 o = 0; o < 32; o += 16) {
    const __m256 a = _mm256_load_ps(b1 + o);
    const __m256 b = _mm256_permutevar8x32_ps(_mm256_load_ps(b1 + o + 8), rev8);
    _mm256_store_ps(b2 + o, _mm256_add_ps(a, b));
    _mm256_store_ps(b2 + o + 8, _mm256_mul_ps(_mm256_sub_ps(a, b), c16));
  }

  // Stage 3: 4 x 8 -> 8 x 4 (SSE 4-wide)
  const __m128 c24 = _mm_loadu_ps(g_mp3_cos32 + 24);
  for (u32 o = 0; o < 32; o += 8) {
    const __m128 a = _mm_load_ps(b2 + o);
    const __m128 b = _mm_shuffle_ps(_mm_load_ps(b2 + o + 4), _mm_load_ps(b2 + o + 4), 0x1B);
    _mm_store_ps(b1 + o, _mm_add_ps(a, b));
    _mm_store_ps(b1 + o + 4, _mm_mul_ps(_mm_sub_ps(a, b), c24));
  }
#else
  for (u32 i = 0; i < 32; ++i) {
    inp[i] = LoadBeF32(in_raw + i * 4u);
  }
  for (u32 i = 0; i < 16; ++i) {
    const float a = inp[i], b = inp[31 - i];
    b1[i] = a + b;
    b1[16 + i] = (a - b) * g_mp3_cos32[i];
  }
  for (u32 o = 0; o < 32; o += 16) {
    for (u32 i = 0; i < 8; ++i) {
      const float a = b1[o + i], b = b1[o + 15 - i];
      b2[o + i] = a + b;
      b2[o + 8 + i] = (a - b) * g_mp3_cos32[16 + i];
    }
  }
  for (u32 o = 0; o < 32; o += 8) {
    for (u32 i = 0; i < 4; ++i) {
      const float a = b2[o + i], b = b2[o + 7 - i];
      b1[o + i] = a + b;
      b1[o + 4 + i] = (a - b) * g_mp3_cos32[24 + i];
    }
  }
#endif

  // Stage 4: 8 x 4 -> 16 x 2
  const float c28 = g_mp3_cos32[28];
  const float c29 = g_mp3_cos32[29];
  for (u32 o = 0; o < 32; o += 4) {
    const float a0 = b1[o + 0], b0 = b1[o + 3];
    const float a1 = b1[o + 1], b1v = b1[o + 2];
    b2[o + 0] = a0 + b0;
    b2[o + 1] = a1 + b1v;
    b2[o + 2] = (a0 - b0) * c28;
    b2[o + 3] = (a1 - b1v) * c29;
  }

  // Stage 5: 16 x 2
  const float c30 = g_mp3_cos32[30];
  for (u32 o = 0; o < 32; o += 2) {
    const float a = b2[o], b = b2[o + 1];
    b1[o] = a + b;
    b1[o + 1] = (a - b) * c30;
  }

  // Post-additions (size 4, 8, 16, 32)
  for (u32 o = 0; o < 32; o += 4) {
    b1[o + 2] += b1[o + 3];
  }
  for (u32 o = 0; o < 32; o += 8) {
    b1[o + 4] += b1[o + 6];
    b1[o + 6] += b1[o + 5];
    b1[o + 5] += b1[o + 7];
  }
  for (u32 o = 0; o < 32; o += 16) {
    b1[o + 8]  += b1[o + 12];
    b1[o + 12] += b1[o + 10];
    b1[o + 10] += b1[o + 14];
    b1[o + 14] += b1[o + 9];
    b1[o + 9]  += b1[o + 13];
    b1[o + 13] += b1[o + 11];
    b1[o + 11] += b1[o + 15];
  }
  static constexpr u8 kBr16[16] = {
      16, 24, 20, 28, 18, 26, 22, 30, 17, 25, 21, 29, 19, 27, 23, 31};
  for (u32 i = 0; i < 15; ++i) {
    b1[kBr16[i]] += b1[kBr16[i + 1]];
  }

  // Bit-reversed gather: Y[k] = b1[bitrev5(k)]
  // out1[s * 64B] = Y[16 - s] for s = 0..16
  // out2[s * 64B] = Y[16 + s] for s = 0..15
  static constexpr u8 kBitRev5[32] = {
       0, 16,  8, 24,  4, 20, 12, 28,  2, 18, 10, 26,  6, 22, 14, 30,
       1, 17,  9, 25,  5, 21, 13, 29,  3, 19, 11, 27,  7, 23, 15, 31};

  u8* out1_raw = static_cast<u8*>(REX_RAW_ADDR(out1_va));
  u8* out2_raw = static_cast<u8*>(REX_RAW_ADDR(out2_va));

  const float y16 = b1[kBitRev5[16]];
  StoreBeF32(out1_raw, y16);
  StoreBeF32(out2_raw, y16);
  for (u32 s = 1; s < 16; ++s) {
    StoreBeF32(out1_raw + s * 64u, b1[kBitRev5[16u - s]]);
    StoreBeF32(out2_raw + s * 64u, b1[kBitRev5[16u + s]]);
  }
  StoreBeF32(out1_raw + 16u * 64u, b1[kBitRev5[0]]);
}

// Verified 32-band Polyphase Synthesis Filterbank (matches sub_8264E308/sub_82646528/sub_82633ED8).
template <u32 kRingIdxOff, u32 kSynthBufOff>
inline void PolyphaseSynthNative(PPCContext& ctx, u8* base) noexcept {
  EnsureMp3Tables(base);

  const u32 ctx_obj = ctx.r3.u32;
  const u32 ch = ctx.r4.u32;
  const u32 out_pcm_va = ctx.r5.u32;
  const u32 in_subbands_va = ctx.r6.u32;

  const u32 bo = (static_cast<u32>(REX_LOAD_U8(ctx_obj + ch + kRingIdxOff)) - 1u) & 15u;
  REX_STORE_U8(ctx_obj + ch + kRingIdxOff, static_cast<u8>(bo));

  const u32 synth_base = REX_LOAD_U32(ctx_obj + kSynthBufOff) + ch * 2304u;
  const u32 parity = bo & 1u;
  const u32 inv_parity = parity ^ 1u;

  const u32 off1_floats = ((bo + parity) & 15u) + parity * 288u;
  const u32 out1_va = synth_base + off1_floats * 4u;

  const u32 b_idx = bo + inv_parity;  // in [1, 15]
  const u32 b0_va = synth_base + inv_parity * 1152u;
  const u32 out2_va = b0_va + b_idx * 4u;

  Dct32Native(base, out1_va, out2_va, in_subbands_va);

  const u8* b0_raw = static_cast<const u8*>(REX_RAW_ADDR(b0_va));
  u8* out_raw = static_cast<u8*>(REX_RAW_ADDR(out_pcm_va));

#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = Bswap32Mask256();
  const __m256 alt_sign = _mm256_setr_ps(0.0f, -0.0f, 0.0f, -0.0f, 0.0f, -0.0f, 0.0f, -0.0f);
  const __m256i rev8 = _mm256_setr_epi32(7, 6, 5, 4, 3, 2, 1, 0);

  // Cache b0[0..16][0..15] in native little-endian float32 on stack (1088 bytes)
  // because Loop 2 re-reads b0[15..1] in reverse order!
  alignas(32) float b_le[17 * 16];
  for (u32 i = 0; i < 17 * 16; i += 8) {
    _mm256_store_ps(b_le + i, LoadBeF32x8(b0_raw + i * 4u, bswap));
  }

  alignas(32) float out_le[32];

  // Loop 1: j = 0..15 (16-tap dot with alternating +,- signs)
  const float* w_ptr = g_mp3_decwin + (16u - b_idx);
  for (u32 j = 0; j < 16; ++j) {
    const float* b = b_le + j * 16u;
    const __m256 w0 = _mm256_xor_ps(_mm256_loadu_ps(w_ptr + 0), alt_sign);
    const __m256 w1 = _mm256_xor_ps(_mm256_loadu_ps(w_ptr + 8), alt_sign);
    const __m256 acc =
        _mm256_fmadd_ps(w1, _mm256_load_ps(b + 8), _mm256_mul_ps(w0, _mm256_load_ps(b + 0)));
    out_le[j] = HorizontalSum256(acc);
    w_ptr += 32;
  }

  // Middle sample: j = 16 (8 even taps: 0,2,4,6,8,10,12,14)
  {
    const float* b = b_le + 16u * 16u;
    const __m256 be = _mm256_setr_ps(b[0], b[2], b[4], b[6], b[8], b[10], b[12], b[14]);
    const __m256 we = _mm256_setr_ps(w_ptr[0], w_ptr[2], w_ptr[4], w_ptr[6],
                                     w_ptr[8], w_ptr[10], w_ptr[12], w_ptr[14]);
    out_le[16] = HorizontalSum256(_mm256_mul_ps(we, be));
  }

  // Loop 2: k = 0..14 (out[17..31]), mirrored taps w[-1..-15] paired with b[0..14] and w[0]*b[15]
  const float* w_rev = g_mp3_decwin + (496u + b_idx);
  for (u32 k = 0; k < 15; ++k) {
    const float* b = b_le + (15u - k) * 16u;
    const __m256 w0 = _mm256_permutevar8x32_ps(_mm256_loadu_ps(w_rev - 8), rev8);
    const __m256 w1 = _mm256_setr_ps(w_rev[-9], w_rev[-10], w_rev[-11], w_rev[-12],
                                     w_rev[-13], w_rev[-14], w_rev[-15], w_rev[0]);
    const __m256 acc =
        _mm256_fmadd_ps(w1, _mm256_load_ps(b + 8), _mm256_mul_ps(w0, _mm256_load_ps(b + 0)));
    out_le[17u + k] = -HorizontalSum256(acc);
    w_rev -= 32;
  }

  for (u32 i = 0; i < 32; i += 8) {
    StoreBeF32x8(out_raw + i * 4u, _mm256_load_ps(out_le + i), bswap);
  }
#else
  float b_le[17 * 16];
  for (u32 i = 0; i < 17 * 16; ++i) {
    b_le[i] = LoadBeF32(b0_raw + i * 4u);
  }
  const float* w_ptr = g_mp3_decwin + (16u - b_idx);
  for (u32 j = 0; j < 16; ++j) {
    const float* b = b_le + j * 16u;
    float s = 0.0f;
    for (u32 i = 0; i < 16; i += 2) {
      s = std::fmaf(w_ptr[i], b[i], s);
      s = std::fmaf(-w_ptr[i + 1], b[i + 1], s);
    }
    StoreBeF32(out_raw + j * 4u, s);
    w_ptr += 32;
  }
  {
    const float* b = b_le + 16u * 16u;
    float s = 0.0f;
    for (u32 i = 0; i < 16; i += 2) {
      s = std::fmaf(w_ptr[i], b[i], s);
    }
    StoreBeF32(out_raw + 16u * 4u, s);
  }
  const float* w_rev = g_mp3_decwin + (496u + b_idx);
  for (u32 k = 0; k < 15; ++k) {
    const float* b = b_le + (15u - k) * 16u;
    float s = w_rev[0] * b[15];
    for (u32 i = 0; i < 15; ++i) {
      s = std::fmaf(w_rev[-1 - static_cast<i32>(i)], b[i], s);
    }
    StoreBeF32(out_raw + (17u + k) * 4u, -s);
    w_rev -= 32;
  }
#endif
}

}  // namespace
}  // namespace nascar09::audio

// ============================================================================
// 1. ScaleBuf (sub_82610570 - 20 callers across Pan2D/Pan3D/SubMix/Panners)
// ============================================================================
// dst[i] = src[i] * gain for i in [0, count). Eliminates dcbzl memset(128) and
// 32x stack-spilled simde_mm_shuffle_epi8 per 32 floats.
REX_HOOK_RAW(sub_82610570) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82610570(ctx, base);
  }
  const u32 count = ctx.r6.u32;
  if (count == 0) {
    return;
  }
  u8* dst = static_cast<u8*>(REX_RAW_ADDR(ctx.r3.u32));
  const u8* src = static_cast<const u8*>(REX_RAW_ADDR(ctx.r4.u32));
  const float gain = static_cast<float>(ctx.f1.f64);

  u32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  const __m256 vgain = _mm256_set1_ps(gain);
  for (; i + 16 <= count; i += 16) {
    const __m256 v0 = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    const __m256 v1 = nascar09::audio::LoadBeF32x8(src + (i + 8u) * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_mul_ps(v0, vgain), bswap);
    nascar09::audio::StoreBeF32x8(dst + (i + 8u) * 4u, _mm256_mul_ps(v1, vgain), bswap);
  }
  for (; i + 8 <= count; i += 8) {
    const __m256 v0 = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_mul_ps(v0, vgain), bswap);
  }
#endif
  for (; i < count; ++i) {
    nascar09::audio::StoreBeF32(dst + i * 4u, nascar09::audio::LoadBeF32(src + i * 4u) * gain);
  }
}

// ============================================================================
// 2. RampScaleBuf (sub_82610770 - 16 callers across Gain/Pan2D/Pan3D/Matrix)
// ============================================================================
// 64-sample linear gain ramp: dst[i] = src[i] * (gain + i * step) for i < 64,
// followed by constant tail:  dst[i] = src[i] * (gain + 64 * step) for i < (count & ~3).
REX_HOOK_RAW(sub_82610770) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82610770(ctx, base);
  }
  const u32 n = ctx.r7.u32 & ~3u;
  if (n == 0) {
    return;
  }
  u8* dst = static_cast<u8*>(REX_RAW_ADDR(ctx.r3.u32));
  const u8* src = static_cast<const u8*>(REX_RAW_ADDR(ctx.r4.u32));
  const float gain = static_cast<float>(ctx.f1.f64);
  const float step = static_cast<float>(ctx.f2.f64);
  const float end_gain = std::fmaf(64.0f, step, gain);
  const u32 ramp_end = (n < 64u) ? n : 64u;

  u32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  const __m256 vstep = _mm256_set1_ps(step);
  const __m256 vstep8 = _mm256_set1_ps(8.0f * step);
  __m256 vg = _mm256_fmadd_ps(_mm256_setr_ps(0.f, 1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f),
                              vstep, _mm256_set1_ps(gain));
  for (; i + 8 <= ramp_end; i += 8) {
    const __m256 s = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_mul_ps(s, vg), bswap);
    vg = _mm256_add_ps(vg, vstep8);
  }
#endif
  for (; i < ramp_end; ++i) {
    nascar09::audio::StoreBeF32(
        dst + i * 4u,
        nascar09::audio::LoadBeF32(src + i * 4u) * std::fmaf(static_cast<float>(i), step, gain));
  }

#if defined(__AVX2__) && defined(__FMA__)
  const __m256 vend = _mm256_set1_ps(end_gain);
  for (; i + 16 <= n; i += 16) {
    const __m256 s0 = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    const __m256 s1 = nascar09::audio::LoadBeF32x8(src + (i + 8u) * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_mul_ps(s0, vend), bswap);
    nascar09::audio::StoreBeF32x8(dst + (i + 8u) * 4u, _mm256_mul_ps(s1, vend), bswap);
  }
  for (; i + 8 <= n; i += 8) {
    const __m256 s0 = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_mul_ps(s0, vend), bswap);
  }
#endif
  for (; i < n; ++i) {
    nascar09::audio::StoreBeF32(dst + i * 4u, nascar09::audio::LoadBeF32(src + i * 4u) * end_gain);
  }
}

// ============================================================================
// 3. MacBuf (sub_826138F0 - 5 callers across Send/SubMix/Pan2D/Pan3D)
// ============================================================================
// dst[i] += src[i] * gain for i in [0, count).
REX_HOOK_RAW(sub_826138F0) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_826138F0(ctx, base);
  }
  const u32 count = ctx.r6.u32;
  if (count == 0) {
    return;
  }
  u8* dst = static_cast<u8*>(REX_RAW_ADDR(ctx.r3.u32));
  const u8* src = static_cast<const u8*>(REX_RAW_ADDR(ctx.r4.u32));
  const float gain = static_cast<float>(ctx.f1.f64);

  u32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  const __m256 vgain = _mm256_set1_ps(gain);
  for (; i + 16 <= count; i += 16) {
    const __m256 s0 = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    const __m256 d0 = nascar09::audio::LoadBeF32x8(dst + i * 4u, bswap);
    const __m256 s1 = nascar09::audio::LoadBeF32x8(src + (i + 8u) * 4u, bswap);
    const __m256 d1 = nascar09::audio::LoadBeF32x8(dst + (i + 8u) * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_fmadd_ps(s0, vgain, d0), bswap);
    nascar09::audio::StoreBeF32x8(dst + (i + 8u) * 4u, _mm256_fmadd_ps(s1, vgain, d1), bswap);
  }
  for (; i + 8 <= count; i += 8) {
    const __m256 s0 = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    const __m256 d0 = nascar09::audio::LoadBeF32x8(dst + i * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_fmadd_ps(s0, vgain, d0), bswap);
  }
#endif
  for (; i < count; ++i) {
    const float s = nascar09::audio::LoadBeF32(src + i * 4u);
    const float d = nascar09::audio::LoadBeF32(dst + i * 4u);
    nascar09::audio::StoreBeF32(dst + i * 4u, std::fmaf(s, gain, d));
  }
}

// ============================================================================
// 4. RampMacBuf (sub_82613A60 - 5 callers across Send/Pan2D1/Pan3D)
// ============================================================================
// dst[i] += src[i] * (gain + i * step) for i < 64,
// dst[i] += src[i] * (gain + 64 * step) for i < (count & ~3).
REX_HOOK_RAW(sub_82613A60) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82613A60(ctx, base);
  }
  const u32 n = ctx.r7.u32 & ~3u;
  if (n == 0) {
    return;
  }
  u8* dst = static_cast<u8*>(REX_RAW_ADDR(ctx.r3.u32));
  const u8* src = static_cast<const u8*>(REX_RAW_ADDR(ctx.r4.u32));
  const float gain = static_cast<float>(ctx.f1.f64);
  const float step = static_cast<float>(ctx.f2.f64);
  const float end_gain = std::fmaf(64.0f, step, gain);
  const u32 ramp_end = (n < 64u) ? n : 64u;

  u32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  const __m256 vstep = _mm256_set1_ps(step);
  const __m256 vstep8 = _mm256_set1_ps(8.0f * step);
  __m256 vg = _mm256_fmadd_ps(_mm256_setr_ps(0.f, 1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f),
                              vstep, _mm256_set1_ps(gain));
  for (; i + 8 <= ramp_end; i += 8) {
    const __m256 s = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    const __m256 d = nascar09::audio::LoadBeF32x8(dst + i * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_fmadd_ps(s, vg, d), bswap);
    vg = _mm256_add_ps(vg, vstep8);
  }
#endif
  for (; i < ramp_end; ++i) {
    const float s = nascar09::audio::LoadBeF32(src + i * 4u);
    const float d = nascar09::audio::LoadBeF32(dst + i * 4u);
    nascar09::audio::StoreBeF32(
        dst + i * 4u, std::fmaf(s, std::fmaf(static_cast<float>(i), step, gain), d));
  }

#if defined(__AVX2__) && defined(__FMA__)
  const __m256 vend = _mm256_set1_ps(end_gain);
  for (; i + 16 <= n; i += 16) {
    const __m256 s0 = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    const __m256 d0 = nascar09::audio::LoadBeF32x8(dst + i * 4u, bswap);
    const __m256 s1 = nascar09::audio::LoadBeF32x8(src + (i + 8u) * 4u, bswap);
    const __m256 d1 = nascar09::audio::LoadBeF32x8(dst + (i + 8u) * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_fmadd_ps(s0, vend, d0), bswap);
    nascar09::audio::StoreBeF32x8(dst + (i + 8u) * 4u, _mm256_fmadd_ps(s1, vend, d1), bswap);
  }
  for (; i + 8 <= n; i += 8) {
    const __m256 s0 = nascar09::audio::LoadBeF32x8(src + i * 4u, bswap);
    const __m256 d0 = nascar09::audio::LoadBeF32x8(dst + i * 4u, bswap);
    nascar09::audio::StoreBeF32x8(dst + i * 4u, _mm256_fmadd_ps(s0, vend, d0), bswap);
  }
#endif
  for (; i < n; ++i) {
    const float s = nascar09::audio::LoadBeF32(src + i * 4u);
    const float d = nascar09::audio::LoadBeF32(dst + i * 4u);
    nascar09::audio::StoreBeF32(dst + i * 4u, std::fmaf(s, end_gain, d));
  }
}

// ============================================================================
// 5. ScaleInplace (sub_82614648 - 11 callers across ALL codec outputs)
// ============================================================================
// buf[i] *= gain for i in [0, count) when signed count > 0.
REX_HOOK_RAW(sub_82614648) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82614648(ctx, base);
  }
  const i32 count_s = ctx.r5.s32;
  if (count_s <= 0) {
    return;
  }
  const u32 count = static_cast<u32>(count_s);
  u8* buf = static_cast<u8*>(REX_RAW_ADDR(ctx.r3.u32));
  const float gain = static_cast<float>(ctx.f1.f64);

  u32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  const __m256 vgain = _mm256_set1_ps(gain);
  for (; i + 16 <= count; i += 16) {
    const __m256 v0 = nascar09::audio::LoadBeF32x8(buf + i * 4u, bswap);
    const __m256 v1 = nascar09::audio::LoadBeF32x8(buf + (i + 8u) * 4u, bswap);
    nascar09::audio::StoreBeF32x8(buf + i * 4u, _mm256_mul_ps(v0, vgain), bswap);
    nascar09::audio::StoreBeF32x8(buf + (i + 8u) * 4u, _mm256_mul_ps(v1, vgain), bswap);
  }
  for (; i + 8 <= count; i += 8) {
    const __m256 v0 = nascar09::audio::LoadBeF32x8(buf + i * 4u, bswap);
    nascar09::audio::StoreBeF32x8(buf + i * 4u, _mm256_mul_ps(v0, vgain), bswap);
  }
#endif
  for (; i < count; ++i) {
    nascar09::audio::StoreBeF32(buf + i * 4u, nascar09::audio::LoadBeF32(buf + i * 4u) * gain);
  }
}

// ============================================================================
// 6. Resample Linear Pitch Interpolator (sub_82620588 - all 43 car engines)
// ============================================================================
// Q16.16 linear resampler: dst[k] = fma(src[idx+1] - src[idx], frac * kScale, src[idx]).
// Loads each adjacent (src[idx], src[idx+1]) pair in a single 64-bit load and
// interpolates 4 samples in parallel via SSE/AVX2 without PPC fcfid stack spills.
REX_HOOK_RAW(sub_82620588) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82620588(ctx, base);
  }
  const u32 count = ctx.r4.u32;
  const u8* src = static_cast<const u8*>(REX_RAW_ADDR(ctx.r5.u32));
  u8* dst = static_cast<u8*>(REX_RAW_ADDR(ctx.r6.u32));
  const u32 p_int_va = ctx.r7.u32;
  const u32 p_frac_va = ctx.r8.u32;
  const u64 step = ctx.r9.u32;

  const u32 int_pos = REX_LOAD_U32(p_int_va);
  const u32 frac_pos = REX_LOAD_U16(p_frac_va);
  u64 pos = (static_cast<u64>(int_pos) << 16) | frac_pos;

  // Exact guest constant at 0x820B4DE0 (1.5258e-5f).
  constexpr float kFracScale = 1.5257999621098861e-05f;

  u32 k = 0;
#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  const __m128i bswap128 = nascar09::audio::Bswap32Mask128();
  const __m128 vscale = _mm_set1_ps(kFracScale);
  for (; k + 4 <= count; k += 4) {
    const u64 p0 = pos;
    const u64 p1 = p0 + step;
    const u64 p2 = p1 + step;
    const u64 p3 = p2 + step;
    pos = p3 + step;

    // Fetch 4 adjacent pairs (s0, s1) in 4x 64-bit unaligned loads -> 256-bit bswap!
    u64 q0, q1, q2, q3;
    std::memcpy(&q0, src + (p0 >> 16) * 4u, 8);
    std::memcpy(&q1, src + (p1 >> 16) * 4u, 8);
    std::memcpy(&q2, src + (p2 >> 16) * 4u, 8);
    std::memcpy(&q3, src + (p3 >> 16) * 4u, 8);

    const __m256 pairs = _mm256_castsi256_ps(
        _mm256_shuffle_epi8(_mm256_set_epi64x(static_cast<i64>(q3), static_cast<i64>(q2),
                                              static_cast<i64>(q1), static_cast<i64>(q0)),
                            bswap));
    // pairs = [s0_0, s1_0, s0_1, s1_1 | s0_2, s1_2, s0_3, s1_3]
    const __m128 lo = _mm256_castps256_ps128(pairs);
    const __m128 hi = _mm256_extractf128_ps(pairs, 1);
    const __m128 s0 = _mm_shuffle_ps(lo, hi, 0x88);  // [s0_0, s0_1, s0_2, s0_3]
    const __m128 s1 = _mm_shuffle_ps(lo, hi, 0xDD);  // [s1_0, s1_1, s1_2, s1_3]

    const __m128i fi = _mm_setr_epi32(
        static_cast<i32>(p0 & 0xFFFFu), static_cast<i32>(p1 & 0xFFFFu),
        static_cast<i32>(p2 & 0xFFFFu), static_cast<i32>(p3 & 0xFFFFu));
    const __m128 frac = _mm_mul_ps(_mm_cvtepi32_ps(fi), vscale);
    const __m128 out = _mm_fmadd_ps(_mm_sub_ps(s1, s0), frac, s0);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + k * 4u),
                     _mm_shuffle_epi8(_mm_castps_si128(out), bswap128));
  }
#endif
  for (; k < count; ++k) {
    const u32 idx = static_cast<u32>(pos >> 16);
    const float frac = static_cast<float>(pos & 0xFFFFu) * kFracScale;
    const float s0 = nascar09::audio::LoadBeF32(src + idx * 4u);
    const float s1 = nascar09::audio::LoadBeF32(src + (idx + 1u) * 4u);
    nascar09::audio::StoreBeF32(dst + k * 4u, std::fmaf(s1 - s0, frac, s0));
    pos += step;
  }

  REX_STORE_U32(p_frac_va, static_cast<u32>(pos & 0xFFFFu) << 16);
  REX_STORE_U32(p_int_va, static_cast<u32>(pos >> 16));
}

// ============================================================================
// 7. Direct-Form-I 256-Sample Biquad IIR Filter (sub_82613298 - 7 callers)
// ============================================================================
// AVX2 FMA feedforward across all 256 samples + tight native f32 IIR recurrence.
// Safe for in-place dst == src because all 256 inputs are buffered first.
REX_HOOK_RAW(sub_82613298) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82613298(ctx, base);
  }
  u8* state_raw = static_cast<u8*>(REX_RAW_ADDR(ctx.r3.u32));
  u8* dst_raw = static_cast<u8*>(REX_RAW_ADDR(ctx.r4.u32));
  const u8* src_raw = static_cast<const u8*>(REX_RAW_ADDR(ctx.r5.u32));
  const u8* coeff_raw = static_cast<const u8*>(REX_RAW_ADDR(ctx.r6.u32));

  const float a1 = nascar09::audio::LoadBeF32(coeff_raw + 0);
  const float a2 = nascar09::audio::LoadBeF32(coeff_raw + 4);
  const float b0 = nascar09::audio::LoadBeF32(coeff_raw + 8);
  const float b1 = nascar09::audio::LoadBeF32(coeff_raw + 12);
  const float b2 = nascar09::audio::LoadBeF32(coeff_raw + 16);

  const float x1_init = nascar09::audio::LoadBeF32(state_raw + 0);
  const float x2_init = nascar09::audio::LoadBeF32(state_raw + 4);
  float y1 = nascar09::audio::LoadBeF32(state_raw + 8);
  float y2 = nascar09::audio::LoadBeF32(state_raw + 12);

  // Exact guest anti-denormal bias at 0x8208D844.
  constexpr float kAntiDenormal = 1.000000045813705e-18f;

  alignas(32) float x[258];
  alignas(32) float ff[256];
  alignas(32) float y[256];
  x[0] = x2_init;
  x[1] = x1_init;

#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  for (u32 i = 0; i < 256; i += 8) {
    _mm256_storeu_ps(x + 2 + i, nascar09::audio::LoadBeF32x8(src_raw + i * 4u, bswap));
  }
  const __m256 vb0 = _mm256_set1_ps(b0);
  const __m256 vb1 = _mm256_set1_ps(b1);
  const __m256 vb2 = _mm256_set1_ps(b2);
  const __m256 veps = _mm256_set1_ps(kAntiDenormal);
  for (u32 i = 0; i < 256; i += 8) {
    const __m256 vx0 = _mm256_loadu_ps(x + i + 2);
    const __m256 vx1 = _mm256_loadu_ps(x + i + 1);
    const __m256 vx2 = _mm256_loadu_ps(x + i + 0);
    __m256 acc = _mm256_fmadd_ps(vx2, vb2, _mm256_mul_ps(vx0, vb0));
    acc = _mm256_fmadd_ps(vx1, vb1, acc);
    _mm256_store_ps(ff + i, _mm256_add_ps(acc, veps));
  }
#else
  for (u32 i = 0; i < 256; ++i) {
    x[2 + i] = nascar09::audio::LoadBeF32(src_raw + i * 4u);
  }
  for (u32 i = 0; i < 256; ++i) {
    ff[i] = std::fmaf(x[i + 1], b1, std::fmaf(x[i], b2, x[i + 2] * b0)) + kAntiDenormal;
  }
#endif

  const float neg_a1 = -a1;
  const float neg_a2 = -a2;
  for (u32 i = 0; i < 256; i += 4) {
    const float o0 = std::fmaf(neg_a2, y2, std::fmaf(neg_a1, y1, ff[i + 0]));
    const float o1 = std::fmaf(neg_a2, y1, std::fmaf(neg_a1, o0, ff[i + 1]));
    const float o2 = std::fmaf(neg_a2, o0, std::fmaf(neg_a1, o1, ff[i + 2]));
    const float o3 = std::fmaf(neg_a2, o1, std::fmaf(neg_a1, o2, ff[i + 3]));
    y[i + 0] = o0;
    y[i + 1] = o1;
    y[i + 2] = o2;
    y[i + 3] = o3;
    y2 = o2;
    y1 = o3;
  }

#if defined(__AVX2__) && defined(__FMA__)
  for (u32 i = 0; i < 256; i += 8) {
    nascar09::audio::StoreBeF32x8(dst_raw + i * 4u, _mm256_load_ps(y + i), bswap);
  }
#else
  for (u32 i = 0; i < 256; ++i) {
    nascar09::audio::StoreBeF32(dst_raw + i * 4u, y[i]);
  }
#endif

  nascar09::audio::StoreBeF32(state_raw + 0, x[257]);
  nascar09::audio::StoreBeF32(state_raw + 4, x[256]);
  nascar09::audio::StoreBeF32(state_raw + 8, y[255]);
  nascar09::audio::StoreBeF32(state_raw + 12, y[254]);
}

// ============================================================================
// 8. Float32 Dot Product (sub_826225B0 - 6 callers, Fir64 filters)
// ============================================================================
// Returns sum_{i=0}^{count-1} a[i] * b[i] in f1. Eliminates 32x lvlx/lvrx per 16 floats.
REX_HOOK_RAW(sub_826225B0) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_826225B0(ctx, base);
  }
  const i32 count_s = ctx.r6.s32;
  if (count_s <= 0) {
    ctx.f1.f64 = 0.0;
    return;
  }
  const u32 count = static_cast<u32>(count_s);
  const u8* a_raw = static_cast<const u8*>(REX_RAW_ADDR(ctx.r4.u32));
  const u8* b_raw = static_cast<const u8*>(REX_RAW_ADDR(ctx.r5.u32));

  float sum = 0.0f;
  u32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  __m256 acc0 = _mm256_setzero_ps();
  __m256 acc1 = _mm256_setzero_ps();
  for (; i + 16 <= count; i += 16) {
    const __m256 a0 = nascar09::audio::LoadBeF32x8(a_raw + i * 4u, bswap);
    const __m256 b0 = nascar09::audio::LoadBeF32x8(b_raw + i * 4u, bswap);
    const __m256 a1 = nascar09::audio::LoadBeF32x8(a_raw + (i + 8u) * 4u, bswap);
    const __m256 b1 = nascar09::audio::LoadBeF32x8(b_raw + (i + 8u) * 4u, bswap);
    acc0 = _mm256_fmadd_ps(a0, b0, acc0);
    acc1 = _mm256_fmadd_ps(a1, b1, acc1);
  }
  for (; i + 8 <= count; i += 8) {
    const __m256 a0 = nascar09::audio::LoadBeF32x8(a_raw + i * 4u, bswap);
    const __m256 b0 = nascar09::audio::LoadBeF32x8(b_raw + i * 4u, bswap);
    acc0 = _mm256_fmadd_ps(a0, b0, acc0);
  }
  sum = nascar09::audio::HorizontalSum256(_mm256_add_ps(acc0, acc1));
#endif
  for (; i < count; ++i) {
    sum = std::fmaf(nascar09::audio::LoadBeF32(a_raw + i * 4u),
                    nascar09::audio::LoadBeF32(b_raw + i * 4u), sum);
  }
  ctx.f1.f64 = static_cast<f64>(sum);
}

// ============================================================================
// 9. Master DAC Output Clamp (sub_8260DEE0)
// ============================================================================
// Clamps count big-endian floats in-place to [f1, f2].
REX_HOOK_RAW(sub_8260DEE0) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8260DEE0(ctx, base);
  }
  const u32 count = ctx.r6.u32;
  if (count == 0) {
    return;
  }
  u8* buf = static_cast<u8*>(REX_RAW_ADDR(ctx.r3.u32));
  const float min_v = static_cast<float>(ctx.f1.f64);
  const float max_v = static_cast<float>(ctx.f2.f64);

  u32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  const __m256 vmin = _mm256_set1_ps(min_v);
  const __m256 vmax = _mm256_set1_ps(max_v);
  for (; i + 8 <= count; i += 8) {
    const __m256 v = nascar09::audio::LoadBeF32x8(buf + i * 4u, bswap);
    // Keep v as 2nd operand to preserve NaN semantics matching PPC fcmpu.
    const __m256 clamped = _mm256_min_ps(vmax, _mm256_max_ps(vmin, v));
    nascar09::audio::StoreBeF32x8(buf + i * 4u, clamped, bswap);
  }
#endif
  for (; i < count; ++i) {
    float v = nascar09::audio::LoadBeF32(buf + i * 4u);
    if (v < min_v) {
      v = min_v;
    } else if (v > max_v) {
      v = max_v;
    }
    nascar09::audio::StoreBeF32(buf + i * 4u, v);
  }
}

// ============================================================================
// 10. Master DAC Planar -> Interleaved Channel Pack (sub_826144D0)
// ============================================================================
// Copies raw big-endian u32 words directly without float conversion or byte swaps.
// 6-ch channel map verified from nascar09_recomp.4.cpp:15770-15869:
//   dst[0]=ch0(FL), dst[1]=ch2(FR), dst[2]=ch1(C), dst[3]=ch5(LFE), dst[4]=ch3(SL), dst[5]=ch4(SR).
REX_HOOK_RAW(sub_826144D0) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_826144D0(ctx, base);
  }
  const u32 num_ch = ctx.r5.u32;
  const u32 count = ctx.r6.u32;
  if (count == 0) {
    return;
  }
  n09::g_rwac_dac_frames.fetch_add(1, std::memory_order_relaxed);
  u32* dst = reinterpret_cast<u32*>(REX_RAW_ADDR(ctx.r3.u32));
  const u32 desc = ctx.r4.u32;
  const u32 base_va = REX_LOAD_U32(desc + 4u);

  if (num_ch == 6u) {
    const u32 stride = REX_LOAD_U16(desc + 14u);
    const u32* ch0 = reinterpret_cast<const u32*>(REX_RAW_ADDR(base_va));
    const u32* ch1 = ch0 + stride;
    const u32* ch2 = ch0 + stride * 2u;
    const u32* ch3 = ch0 + stride * 3u;
    const u32* ch4 = ch0 + stride * 4u;
    const u32* ch5 = ch0 + stride * 5u;
    for (u32 i = 0; i < count; ++i) {
      dst[0] = ch0[i];
      dst[1] = ch2[i];
      dst[2] = ch1[i];
      dst[3] = ch5[i];
      dst[4] = ch3[i];
      dst[5] = ch4[i];
      dst += 6;
    }
  } else if (num_ch == 4u) {
    const u32 stride = REX_LOAD_U16(desc + 14u);
    const u32* ch0 = reinterpret_cast<const u32*>(REX_RAW_ADDR(base_va));
    const u32* ch1 = ch0 + stride;
    const u32* ch2 = ch0 + stride * 2u;
    const u32* ch3 = ch0 + stride * 3u;
    u32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
    for (; i + 4 <= count; i += 4) {
      __m128 r0 = _mm_loadu_ps(reinterpret_cast<const float*>(ch0 + i));
      __m128 r1 = _mm_loadu_ps(reinterpret_cast<const float*>(ch1 + i));
      __m128 r2 = _mm_loadu_ps(reinterpret_cast<const float*>(ch2 + i));
      __m128 r3 = _mm_loadu_ps(reinterpret_cast<const float*>(ch3 + i));
      _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
      _mm_storeu_ps(reinterpret_cast<float*>(dst + i * 4u + 0u), r0);
      _mm_storeu_ps(reinterpret_cast<float*>(dst + i * 4u + 4u), r1);
      _mm_storeu_ps(reinterpret_cast<float*>(dst + i * 4u + 8u), r2);
      _mm_storeu_ps(reinterpret_cast<float*>(dst + i * 4u + 12u), r3);
    }
#endif
    for (; i < count; ++i) {
      dst[i * 4u + 0u] = ch0[i];
      dst[i * 4u + 1u] = ch1[i];
      dst[i * 4u + 2u] = ch2[i];
      dst[i * 4u + 3u] = ch3[i];
    }
  } else if (num_ch == 2u) {
    const u32 stride = REX_LOAD_U16(desc + 14u);
    const u32* ch0 = reinterpret_cast<const u32*>(REX_RAW_ADDR(base_va));
    const u32* ch1 = ch0 + stride;
    u32 i = 0;
#if defined(__AVX2__) && defined(__FMA__)
    for (; i + 4 <= count; i += 4) {
      const __m128i l = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ch0 + i));
      const __m128i r = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ch1 + i));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i * 2u + 0u), _mm_unpacklo_epi32(l, r));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i * 2u + 4u), _mm_unpackhi_epi32(l, r));
    }
#endif
    for (; i < count; ++i) {
      dst[i * 2u + 0u] = ch0[i];
      dst[i * 2u + 1u] = ch1[i];
    }
  } else if (num_ch == 1u) {
    std::memcpy(dst, REX_RAW_ADDR(base_va), static_cast<size_t>(count) * 4u);
  }
}

// ============================================================================
// 11. EXm0 XMA2 Ring-Buffer s16be -> Planar f32be Converter (sub_8264F098)
// ============================================================================
// Replaces 1,115 lines of dcbz memset(32) + lvlx/lvrx + PermuteBytes + StoreVectorPair.
REX_HOOK_RAW(sub_8264F098) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8264F098(ctx, base);
  }
  const u32 out0_va = ctx.r4.u32;
  const u32 out1_va = ctx.r5.u32;
  const u32 ring_va = ctx.r6.u32;
  const u32 off_even = static_cast<u32>((ctx.r7.s32 >> 1) << 1);
  const i32 num_ch = ctx.r8.s32;
  const i32 c1 = ctx.r9.s32;
  const i32 c2 = ctx.r10.s32;

  u8* out0 = static_cast<u8*>(REX_RAW_ADDR(out0_va));
  const u8* ring = static_cast<const u8*>(REX_RAW_ADDR(ring_va));
  const u8* src1 = static_cast<const u8*>(REX_RAW_ADDR(ring_va + off_even));

  if (num_ch == 1) {
    if (c1 > 0) {
      nascar09::audio::ConvertMonoS16BeToF32Be(out0, src1, c1);
      out0 += static_cast<size_t>(c1) * 4u;
    }
    if (c2 > 0) {
      nascar09::audio::ConvertMonoS16BeToF32Be(out0, ring, c2);
    }
  } else {
    u8* out1 = static_cast<u8*>(REX_RAW_ADDR(out1_va));
    if (c1 > 0) {
      nascar09::audio::ConvertStereoS16BeToF32Be(out0, out1, src1, c1);
      out0 += static_cast<size_t>(c1) * 4u;
      out1 += static_cast<size_t>(c1) * 4u;
    }
    if (c2 > 0) {
      nascar09::audio::ConvertStereoS16BeToF32Be(out0, out1, ring, c2);
    }
  }
}

// ============================================================================
// 12. EALayer3 / MP3 32-Band Polyphase Synthesis + DCT32 (All 3 Copies)
// ============================================================================
// Copy 1 (EL31): ring_idx_off = 56, synth_buf_off = 76
REX_HOOK_RAW(sub_8264E308) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8264E308(ctx, base);
  }
  nascar09::audio::PolyphaseSynthNative<56u, 76u>(ctx, base);
}

// Copy 2 (EL3/Stream): ring_idx_off = 44, synth_buf_off = 68
REX_HOOK_RAW(sub_82646528) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82646528(ctx, base);
  }
  nascar09::audio::PolyphaseSynthNative<44u, 68u>(ctx, base);
}

// Copy 3 (MP3/Ginsu): ring_idx_off = 56, synth_buf_off = 80
REX_HOOK_RAW(sub_82633ED8) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82633ED8(ctx, base);
  }
  nascar09::audio::PolyphaseSynthNative<56u, 80u>(ctx, base);
}

// Direct hooks for all 3 DCT32 copies in case anything invokes them standalone.
REX_HOOK_RAW(sub_8264D710) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8264D710(ctx, base);
  }
  nascar09::audio::Dct32Native(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

REX_HOOK_RAW(sub_82645930) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82645930(ctx, base);
  }
  nascar09::audio::Dct32Native(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

REX_HOOK_RAW(sub_826332E0) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_826332E0(ctx, base);
  }
  nascar09::audio::Dct32Native(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// ============================================================================
// 13. ReverbIR1 Partitioned FFT Complex Multiply-Accumulate (sub_82611838)
// ============================================================================
// Replaces 602 lines of VMX128 PermuteBytes complex MAC with AVX2 fmaddsub!
// acc[2k+0] += in[2k+0]*ir[2k+0] - in[2k+1]*ir[2k+1]
// acc[2k+1] += in[2k+0]*ir[2k+1] + in[2k+1]*ir[2k+0]
REX_HOOK_RAW(sub_82611838) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82611838(ctx, base);
  }
  const i32 blocks = static_cast<i32>(REX_LOAD_U32(ctx.r3.u32 + 68u)) / 32;
  if (blocks <= 0) {
    return;
  }
  const i16 scale_i16 = static_cast<i16>(REX_LOAD_U16(ctx.r5.u32 + 0u));
  const float inv_scale = 1.0f / static_cast<float>(scale_i16);

  const u8* in_raw = static_cast<const u8*>(REX_RAW_ADDR(ctx.r4.u32));
  const u8* ir_raw = static_cast<const u8*>(REX_RAW_ADDR(ctx.r5.u32 + 16u));
  u8* acc_raw = static_cast<u8*>(REX_RAW_ADDR(ctx.r6.u32));

  const u32 total_floats = static_cast<u32>(blocks) * 32u;
#if defined(__AVX2__) && defined(__FMA__)
  const __m128i bswap16 = nascar09::audio::Bswap16Mask128();
  const __m256i bswap32 = nascar09::audio::Bswap32Mask256();
  const __m256 vscale = _mm256_set1_ps(inv_scale);

  for (u32 i = 0; i < total_floats; i += 8) {
    const __m128i ir16 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(ir_raw + i * 2u)), bswap16);
    const __m256 vir = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(ir16)), vscale);
    const __m256 vin = nascar09::audio::LoadBeF32x8(in_raw + i * 4u, bswap32);
    const __m256 vacc = nascar09::audio::LoadBeF32x8(acc_raw + i * 4u, bswap32);

    const __m256 x_re = _mm256_moveldup_ps(vin);
    const __m256 x_im = _mm256_movehdup_ps(vin);
    const __m256 ir_sw = _mm256_permute_ps(vir, 0xB1);
    const __m256 prod = _mm256_fmaddsub_ps(x_re, vir, _mm256_mul_ps(x_im, ir_sw));
    nascar09::audio::StoreBeF32x8(acc_raw + i * 4u, _mm256_add_ps(vacc, prod), bswap32);
  }
#else
  for (u32 i = 0; i < total_floats; i += 2) {
    const float ir_re = static_cast<float>(nascar09::audio::LoadBeI16(ir_raw + i * 2u)) * inv_scale;
    const float ir_im =
        static_cast<float>(nascar09::audio::LoadBeI16(ir_raw + (i + 1u) * 2u)) * inv_scale;
    const float x_re = nascar09::audio::LoadBeF32(in_raw + i * 4u);
    const float x_im = nascar09::audio::LoadBeF32(in_raw + (i + 1u) * 4u);
    const float a_re = nascar09::audio::LoadBeF32(acc_raw + i * 4u);
    const float a_im = nascar09::audio::LoadBeF32(acc_raw + (i + 1u) * 4u);
    nascar09::audio::StoreBeF32(acc_raw + i * 4u, a_re + (x_re * ir_re - x_im * ir_im));
    nascar09::audio::StoreBeF32(acc_raw + (i + 1u) * 4u, a_im + (x_re * ir_im + x_im * ir_re));
  }
#endif
}

// ============================================================================
// 14. EALayer3/MP3 72-Float IMDCT Overlap-Add (sub_8264D278)
// ============================================================================
REX_HOOK_RAW(sub_8264D278) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8264D278(ctx, base);
  }
  const u32 out_va = ctx.r3.u32;
  const u32 in_va = ctx.r4.u32;
  const u32 prev_va = ctx.r5.u32;
  if (!out_va || !in_va || !prev_va) {
    REX_MUSTTAIL return __imp__sub_8264D278(ctx, base);
  }
  u8* out_raw = static_cast<u8*>(REX_RAW_ADDR(out_va));
  const u8* in_raw = static_cast<const u8*>(REX_RAW_ADDR(in_va));
  u8* prev_raw = static_cast<u8*>(REX_RAW_ADDR(prev_va));

#if defined(__AVX2__) && defined(__FMA__)
  const __m256i bswap = nascar09::audio::Bswap32Mask256();
  for (u32 i = 0; i < 72u; i += 8u) {
    const __m256 vin = nascar09::audio::LoadBeF32x8(in_raw + i * 4u, bswap);
    const __m256 vprev = nascar09::audio::LoadBeF32x8(prev_raw + i * 4u, bswap);
    nascar09::audio::StoreBeF32x8(out_raw + i * 4u, _mm256_add_ps(vin, vprev), bswap);
  }
#else
  for (u32 i = 0; i < 72u; ++i) {
    const float vin = nascar09::audio::LoadBeF32(in_raw + i * 4u);
    const float vprev = nascar09::audio::LoadBeF32(prev_raw + i * 4u);
    nascar09::audio::StoreBeF32(out_raw + i * 4u, vin + vprev);
  }
#endif
  std::memmove(prev_raw, in_raw + 288u, 288u);
}

// ============================================================================
// 15. RWAudioCore Scalar IIR Filter Kernel (sub_8260DF98)
// ============================================================================
REX_HOOK_RAW(sub_8260DF98) {
  if (!nascar09::audio::UseNativeDsp()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8260DF98(ctx, base);
  }
  const i32 count = ctx.r3.s32;
  if (count <= 0) {
    return;
  }
  const u32 add_mode = REX_STACK_LOAD_U32(ctx.r1.u32 + 100u);
  const u32 dst_y_va = REX_STACK_LOAD_U32(ctx.r1.u32 + 84u);
  const u32 out_z_va = REX_STACK_LOAD_U32(ctx.r1.u32 + 92u);
  const u32 in_x_va = ctx.r9.u32;
  const u32 state_va = ctx.r10.u32;
  if (!dst_y_va || !out_z_va || !in_x_va || !state_va) {
    REX_MUSTTAIL return __imp__sub_8260DF98(ctx, base);
  }

  const float a1 = static_cast<float>(ctx.f1.f64);
  const float a2 = static_cast<float>(ctx.f2.f64);
  const float b1 = static_cast<float>(ctx.f3.f64);
  const float b2 = static_cast<float>(ctx.f4.f64);
  float y_prev = static_cast<float>(ctx.f5.f64);

  u8* dst_y_raw = static_cast<u8*>(REX_RAW_ADDR(dst_y_va));
  u8* out_z_raw = static_cast<u8*>(REX_RAW_ADDR(out_z_va));
  const u8* in_x_raw = static_cast<const u8*>(REX_RAW_ADDR(in_x_va));
  const u8* state_raw = static_cast<const u8*>(REX_RAW_ADDR(state_va));

  const u32 n = static_cast<u32>(count);
  if (add_mode == 0u) {
    for (u32 i = 0; i < n; ++i) {
      const float x = nascar09::audio::LoadBeF32(in_x_raw + i * 4u);
      const float s_prev = nascar09::audio::LoadBeF32(state_raw + i * 4u);
      const float s_curr = nascar09::audio::LoadBeF32(state_raw + (i + 1u) * 4u);
      float y = std::fma(-y_prev, a1, x);
      y = std::fma(-s_curr, a2, y);
      nascar09::audio::StoreBeF32(dst_y_raw + i * 4u, y);
      const float z = std::fma(s_prev, b1, s_curr);
      nascar09::audio::StoreBeF32(out_z_raw + i * 4u, z * b2);
      y_prev = nascar09::audio::LoadBeF32(dst_y_raw + i * 4u);
    }
  } else {
    for (u32 i = 0; i < n; ++i) {
      const float x = nascar09::audio::LoadBeF32(in_x_raw + i * 4u);
      const float s_prev = nascar09::audio::LoadBeF32(state_raw + i * 4u);
      const float s_curr = nascar09::audio::LoadBeF32(state_raw + (i + 1u) * 4u);
      float y = std::fma(-y_prev, a1, x);
      y = std::fma(-s_curr, a2, y);
      nascar09::audio::StoreBeF32(dst_y_raw + i * 4u, y);
      const float z = std::fma(s_prev, b1, s_curr);
      const float cur_z = nascar09::audio::LoadBeF32(out_z_raw + i * 4u);
      nascar09::audio::StoreBeF32(out_z_raw + i * 4u, std::fma(z, b2, cur_z));
      y_prev = nascar09::audio::LoadBeF32(dst_y_raw + i * 4u);
    }
  }
}
