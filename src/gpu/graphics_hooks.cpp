// nascar09 - Phase 4: Native HDR Luminance Readback Stabilization Hook

#include "generated/default/nascar09_funcs.h"
#include "n09_settings.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <mutex>

#if defined(__AVX2__) && defined(__FMA__)
#include <immintrin.h>
#endif

#include <rex/logging/log_category.h>
#include <rex/settings_registry.h>

#include <string>

namespace {

constexpr u32 kLumGlobalAddr = 0x82DEAE8Cu;
constexpr u32 kNumBlocks = 180u * 80u;      // 14,400 float4 blocks
constexpr u32 kTotalPixels = kNumBlocks * 4u;  // 57,600 pixels (320x180)
constexpr double kLogEps = 1.0e-4;
constexpr float kLogEpsf = 1.0e-4f;
constexpr float kMaxValidLum = 65504.0f;
constexpr double kLn2 = 0.693147180559945309417;

// Fast float32 natural log using sqrt(0.5)..sqrt(2) range reduction + atanh series.
// Max error < 3e-8 across positive finite floats.
inline float FastLogf(float x) noexcept {
  constexpr u32 kInvSqrt2Bits = 0x3F3504F3u;
  const u32 bits = std::bit_cast<u32>(x);
  const u32 u = bits - kInvSqrt2Bits;
  const i32 e = static_cast<i32>(u) >> 23;
  const float m = std::bit_cast<float>((u & 0x007FFFFFu) + kInvSqrt2Bits);
  const float t = (m - 1.0f) / (m + 1.0f);
  const float t2 = t * t;
  const float poly =
      std::fma(std::fma(std::fma(1.0f / 7.0f, t2, 1.0f / 5.0f), t2, 1.0f / 3.0f), t2, 1.0f);
  const float ln_m = 2.0f * t * poly;
  return std::fma(static_cast<float>(e), static_cast<float>(kLn2), ln_m);
}

#if defined(__AVX2__) && defined(__FMA__)
inline __m256 FastLogx8(__m256 x) noexcept {
  const __m256i kInvSqrt2 = _mm256_set1_epi32(0x3F3504F3);
  const __m256i kMantMask = _mm256_set1_epi32(0x007FFFFF);
  const __m256i bits = _mm256_castps_si256(x);
  const __m256i u = _mm256_sub_epi32(bits, kInvSqrt2);
  const __m256i e_i = _mm256_srai_epi32(u, 23);
  const __m256 m = _mm256_castsi256_ps(_mm256_add_epi32(_mm256_and_si256(u, kMantMask), kInvSqrt2));
  const __m256 one = _mm256_set1_ps(1.0f);
  const __m256 t = _mm256_div_ps(_mm256_sub_ps(m, one), _mm256_add_ps(m, one));
  const __m256 t2 = _mm256_mul_ps(t, t);
  __m256 poly = _mm256_set1_ps(1.0f / 7.0f);
  poly = _mm256_fmadd_ps(poly, t2, _mm256_set1_ps(1.0f / 5.0f));
  poly = _mm256_fmadd_ps(poly, t2, _mm256_set1_ps(1.0f / 3.0f));
  poly = _mm256_fmadd_ps(poly, t2, one);
  const __m256 ln_m = _mm256_mul_ps(_mm256_add_ps(t, t), poly);
  return _mm256_fmadd_ps(_mm256_cvtepi32_ps(e_i), _mm256_set1_ps(static_cast<float>(kLn2)), ln_m);
}

inline float HorizontalSum256(__m256 v) noexcept {
  const __m128 lo = _mm256_castps256_ps128(v);
  const __m128 hi = _mm256_extractf128_ps(v, 1);
  __m128 s = _mm_add_ps(lo, hi);
  s = _mm_add_ps(s, _mm_movehl_ps(s, s));
  s = _mm_add_ss(s, _mm_shuffle_ps(s, s, 0x55));
  return _mm_cvtss_f32(s);
}
#endif

std::mutex g_hdr_mutex;
u64 g_calls = 0;
u64 g_rejected = 0;
u64 g_median_clamped = 0;
u32 g_anomaly_logs = 0;
bool g_has_valid = false;
float g_hist[3] = {0.0f, 0.0f, 0.0f};
float g_last_out = 0.0f;
std::atomic<u32> g_bound_lum_phys{0};
std::atomic<bool> g_bound_lum_warned{false};
std::atomic<u32> g_apt_camera_va{0};
std::atomic<f32> g_applied_apt_aspect{0.0f};
std::atomic<u64> g_proj_aspect_overrides{0};

std::mutex g_readback_filter_mutex;
std::atomic<bool> g_readback_filter_suspended{false};
std::atomic<i32> g_custom_car_bake_grace{0};
std::atomic<u64> g_custom_car_bakes{0};
std::atomic<u64> g_custom_car_encodes_done{0};
std::atomic<u32> g_custom_car_last_nonzero_rgb{0};
std::atomic<u32> g_custom_car_last_nonzero_dxt{0};

void SetReadbackFilterSuspended(bool suspend) {
  std::lock_guard<std::mutex> lock(g_readback_filter_mutex);
  if (suspend) {
    if (!g_readback_filter_suspended.load(std::memory_order_relaxed)) {
      g_readback_filter_suspended.store(true, std::memory_order_release);
      (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle,
                                   "gpu.xenos.readback_resolve_address", "0");
      (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle,
                                   "gpu.xenos.readback_resolve_format", "-1");
      REXLOG_INFO(
          "[GFX] CustomCarBake active - temporarily suspended targeted HDR readback filter");
    }
  } else {
    if (g_readback_filter_suspended.load(std::memory_order_relaxed)) {
      g_readback_filter_suspended.store(false, std::memory_order_release);
      if (n09::g_targeted_hdr_readback.load(std::memory_order_relaxed)) {
        (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle,
                                     "gpu.xenos.readback_resolve_format", "36");
        const u32 phys = g_bound_lum_phys.load(std::memory_order_relaxed);
        if (phys != 0u) {
          (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle,
                                       "gpu.xenos.readback_resolve_address", std::to_string(phys));
        }
        REXLOG_INFO(
            "[GFX] CustomCarBake complete - restored targeted HDR readback filter (fmt=36 "
            "addr=0x{:08X})",
            phys);
      }
    }
  }
}

inline float Median3(float a, float b, float c) noexcept {
  if (a > b) std::swap(a, b);
  if (b > c) std::swap(b, c);
  if (a > b) std::swap(a, b);
  return b;
}

}  // namespace

REX_HOOK_RAW(sub_825BDD50) {
  if (!n09::g_hdr_lum_stabilize.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_825BDD50(ctx, base);
  }

  const u32 lum_buf = ctx.r3.u32;
  const u32 idx_tbl = ctx.r4.u32;
  if (!lum_buf || !idx_tbl) {
    return;
  }

  if (g_readback_filter_suspended.load(std::memory_order_acquire)) {
    const i32 prev = g_custom_car_bake_grace.fetch_sub(1, std::memory_order_acq_rel);
    if (prev <= 1) {
      g_custom_car_bake_grace.store(0, std::memory_order_relaxed);
      SetReadbackFilterSuspended(false);
    }
  }

  if (n09::g_targeted_hdr_readback.load(std::memory_order_relaxed)) {
    const u32 phys = lum_buf & 0x1FFFFFFFu;
    if (phys != 0u && phys != g_bound_lum_phys.load(std::memory_order_relaxed)) {
      g_bound_lum_phys.store(phys, std::memory_order_relaxed);
      if (!g_readback_filter_suspended.load(std::memory_order_acquire)) {
        auto res = REX_SETTINGS().SetText(rex::SettingLayer::kTitle,
                                          "gpu.xenos.readback_resolve_address",
                                          std::to_string(phys));
        if (res) {
          REXLOG_INFO("[HDR] Bound targeted resolve readback address=0x{:08X} (va=0x{:08X})", phys,
                      lum_buf);
        } else if (!g_bound_lum_warned.exchange(true, std::memory_order_relaxed)) {
          REXLOG_WARN(
              "[HDR] Failed to set gpu.xenos.readback_resolve_address (unpatched SDK?): {}",
              res.error().GetDescription());
        }
      }
    }
  }

  double sum = 0.0;
  u32 valid_px = 0;
  u32 zero_px = 0;
  u32 bad_px = 0;
  float min_px = kMaxValidLum;
  float max_px = 0.0f;

  auto accum_scalar_block = [&](u32 ea) noexcept {
    for (u32 lane = 0; lane < 4u; ++lane) {
      const float p = std::bit_cast<float>(REX_LOAD_U32(ea + lane * 4u));
      if (!std::isfinite(p) || p < 0.0f || p > kMaxValidLum) {
        ++bad_px;
        continue;
      }
      if (p == 0.0f) {
        ++zero_px;
      }
      if (p < min_px) min_px = p;
      if (p > max_px) max_px = p;
      ++valid_px;
      sum += static_cast<double>(FastLogf(p + kLogEpsf));
    }
  };

#if defined(__AVX2__) && defined(__FMA__)
  const __m128i bswap128 = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  const __m256 v_zero = _mm256_setzero_ps();
  const __m256 v_eps = _mm256_set1_ps(kLogEpsf);
  const __m256 v_max_valid = _mm256_set1_ps(kMaxValidLum);
  __m256 v_min = _mm256_set1_ps(kMaxValidLum);
  __m256 v_max = _mm256_setzero_ps();

  u32 i = 0;
  for (; i + 1u < kNumBlocks; i += 2u) {
    const u32 off0 = REX_LOAD_U32(idx_tbl + i * 16u);
    const u32 off1 = REX_LOAD_U32(idx_tbl + (i + 1u) * 16u);
    const u32 ea0 = (lum_buf + (off0 << 2)) & ~0xFu;
    const u32 ea1 = (lum_buf + (off1 << 2)) & ~0xFu;
    const __m128i r0 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(REX_RAW_ADDR(ea0))), bswap128);
    const __m128i r1 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(REX_RAW_ADDR(ea1))), bswap128);
    const __m256 v = _mm256_castsi256_ps(_mm256_set_m128i(r1, r0));
    // Valid & strictly positive: (v > 0.0f) && (v <= 65504.0f) (ordered compare rejects NaN/Inf).
    const __m256 ok_gt0 = _mm256_cmp_ps(v, v_zero, _CMP_GT_OQ);
    const __m256 ok_le = _mm256_cmp_ps(v, v_max_valid, _CMP_LE_OQ);
    if (_mm256_movemask_ps(_mm256_and_ps(ok_gt0, ok_le)) == 0xFF) [[likely]] {
      v_min = _mm256_min_ps(v_min, v);
      v_max = _mm256_max_ps(v_max, v);
      const __m256 lv = FastLogx8(_mm256_add_ps(v, v_eps));
      sum += static_cast<double>(HorizontalSum256(lv));
      valid_px += 8u;
    } else {
      accum_scalar_block(ea0);
      accum_scalar_block(ea1);
    }
  }
  for (; i < kNumBlocks; ++i) {
    const u32 off_dwords = REX_LOAD_U32(idx_tbl + i * 16u);
    const u32 ea = (lum_buf + (off_dwords << 2)) & ~0xFu;
    accum_scalar_block(ea);
  }
  {
    alignas(32) float mins[8];
    alignas(32) float maxs[8];
    _mm256_store_ps(mins, v_min);
    _mm256_store_ps(maxs, v_max);
    for (int k = 0; k < 8; ++k) {
      if (mins[k] < min_px) min_px = mins[k];
      if (maxs[k] > max_px) max_px = maxs[k];
    }
  }
#else
  for (u32 i = 0; i < kNumBlocks; ++i) {
    const u32 off_dwords = REX_LOAD_U32(idx_tbl + i * 16u);
    const u32 ea = (lum_buf + (off_dwords << 2)) & ~0xFu;
    accum_scalar_block(ea);
  }
#endif

  if (valid_px == 0) {
    min_px = 0.0f;
  }
  const float raw_lum =
      (valid_px > 0) ? static_cast<float>(std::exp(sum / static_cast<double>(valid_px))) : 0.0f;

  bool rejected = false;
  float out_lum = 0.0f;
  u64 call_id = 0;
  bool should_log = false;

  {
    std::lock_guard<std::mutex> lock(g_hdr_mutex);
    call_id = ++g_calls;

    const bool invalid = !std::isfinite(raw_lum) || valid_px < (kTotalPixels / 2u) ||
                         zero_px == kTotalPixels || raw_lum <= 1.05e-4f;

    if (invalid && g_has_valid) {
      rejected = true;
      ++g_rejected;
      out_lum = g_last_out;
    } else if (!invalid) {
      if (!g_has_valid) {
        g_hist[0] = raw_lum;
        g_hist[1] = raw_lum;
        g_hist[2] = raw_lum;
        g_has_valid = true;
      } else {
        g_hist[0] = g_hist[1];
        g_hist[1] = g_hist[2];
        g_hist[2] = raw_lum;
      }
      out_lum = Median3(g_hist[0], g_hist[1], g_hist[2]);
      if (std::fabs(raw_lum - out_lum) > std::max(out_lum * 0.10f, 1.0e-4f)) {
        ++g_median_clamped;
      }
      g_last_out = out_lum;
    } else {
      out_lum = 0.0f;
    }

    if (call_id <= 15u) {
      should_log = true;
    } else if ((rejected || std::fabs(raw_lum - out_lum) > std::max(out_lum * 0.15f, 1.0e-4f)) &&
               g_anomaly_logs < 25u) {
      ++g_anomaly_logs;
      should_log = true;
    }
  }

  REX_STORE_U32(kLumGlobalAddr, std::bit_cast<u32>(out_lum));

  if (should_log) {
    REXLOG_INFO(
        "[HDR] call={} buf=0x{:08X} raw={:.5f} out={:.5f} zeros={} bad={} min={:.4f} max={:.4f}{}",
        call_id, lum_buf, raw_lum, out_lum, zero_px, bad_px, min_px, max_px,
        rejected ? " [REJECTED]" : "");
  }
}

REX_HOOK_RAW(sub_825663E8) {  // RenderLoop dirty-state bitmask flush (bits 1..42)
  if (!n09::g_native_crt_math.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_825663E8(ctx, base);
  }
  const u32 obj = ctx.r3.u32;
  if (obj == 0u) {
    return;
  }
  constexpr u64 kValidBits = 0x000007FFFFFFFFFEULL;  // bits 1..42 inclusive
  u64 mask = REX_LOAD_U64(obj + 616u);
  if ((mask & kValidBits) == 0u) {
    return;
  }
  u32 cur_min_bit = 1u;
  while (true) {
    const u64 cur = REX_LOAD_U64(obj + 616u);
    const u64 rem = cur & kValidBits & (~0ULL << cur_min_bit);
    if (rem == 0u) {
      break;
    }
    const u32 bit = static_cast<u32>(std::countr_zero(rem));
    REX_STORE_U64(obj + 616u, cur & ~(1ULL << bit));
    const u32 table = REX_LOAD_U32(obj + 608u);
    const u32 entry = table + bit * 24u;
    const u32 val = REX_LOAD_U32(obj + 632u + bit * 4u);
    ctx.r3.u64 = REX_LOAD_U32(entry + 16u);
    ctx.r4.u64 = val;
    sub_82562D40(ctx, base);
    ctx.r5.u64 = ctx.r3.u64;
    ctx.r4.u64 = REX_LOAD_U32(entry + 12u);
    ctx.r3.u64 = obj;
    sub_82562620(ctx, base);
    cur_min_bit = bit + 1u;
    if (cur_min_bit > 42u) {
      break;
    }
  }
}

namespace n09 {

void LogGraphicsStats() {
  std::lock_guard<std::mutex> lock(g_hdr_mutex);
  REXLOG_INFO(
      "[GFX] Stats: hdr_lum_stabilize={} calls={} rejected={} median_clamped={} last_lum={:.5f} "
      "aspect_override={:.4f} proj_overrides={} custom_car_bakes={} custom_car_encodes={} "
      "last_bake_rgb={} last_bake_dxt={}",
      g_hdr_lum_stabilize.load(std::memory_order_relaxed) ? 1 : 0, g_calls, g_rejected,
      g_median_clamped, g_last_out,
      g_aspect_ratio_override.load(std::memory_order_relaxed),
      g_proj_aspect_overrides.load(std::memory_order_relaxed),
      g_custom_car_bakes.load(std::memory_order_relaxed),
      g_custom_car_encodes_done.load(std::memory_order_relaxed),
      g_custom_car_last_nonzero_rgb.load(std::memory_order_relaxed),
      g_custom_car_last_nonzero_dxt.load(std::memory_order_relaxed));
}

}  // namespace n09

// ============================================================================
// PC QoL Aspect Ratio & HUD Scaling Hooks
// - sub_8259C9B0: Universal 3D camera submission (true Hor+ scaling)
// - sub_823FEB48: EA Apt UI projection SetAspectRatio(float)
// - sub_82667220: VP6 video player pixel aspect setup
// ============================================================================

REX_HOOK_RAW(sub_8259C9B0) {
  const float target_aspect = n09::g_aspect_ratio_override.load(std::memory_order_relaxed);
  const u32 bank = ctx.r3.u32;
  const u32 slot = ctx.r4.u32;
  const u32 is_ortho = ctx.r5.u32;
  const float orig_aspect = static_cast<float>(ctx.f2.f64);
  const bool apply = target_aspect > 0.5f && is_ortho == 0u && orig_aspect >= 1.25f &&
                     orig_aspect <= 1.85f && std::fabs(target_aspect - orig_aspect) > 0.01f;
  if (apply) {
    ctx.f2.f64 = static_cast<double>(target_aspect);
  }
  __imp__sub_8259C9B0(ctx, base);
  if (apply && bank != 0u) {
    const u32 proj_dst = bank + slot * 160u + 224u;
    const float m00 = std::bit_cast<float>(REX_LOAD_U32(proj_dst));
    if (std::isfinite(m00) && m00 != 0.0f) {
      REX_STORE_U32(proj_dst, std::bit_cast<u32>(m00 * (orig_aspect / target_aspect)));
      g_proj_aspect_overrides.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

REX_HOOK_RAW(sub_823FEB48) {
  const u32 cam = ctx.r3.u32;
  g_apt_camera_va.store(cam, std::memory_order_release);
  const float target_aspect = n09::g_aspect_ratio_override.load(std::memory_order_relaxed);
  if (target_aspect > 0.5f) {
    ctx.f1.f64 = static_cast<double>(target_aspect);
    const float prev = g_applied_apt_aspect.exchange(target_aspect, std::memory_order_relaxed);
    if (std::fabs(prev - target_aspect) > 0.001f) {
      REXLOG_INFO("[GFX] EA Apt UI aspect ratio set to {:.4f} (cam=0x{:08X})", target_aspect, cam);
    }
  }
  REX_MUSTTAIL return __imp__sub_823FEB48(ctx, base);
}

REX_HOOK_RAW(sub_82667220) {
  const u32 obj = ctx.r3.u32;
  __imp__sub_82667220(ctx, base);
  const float target_aspect = n09::g_aspect_ratio_override.load(std::memory_order_relaxed);
  if (obj != 0u && target_aspect > 0.5f) {
    const float pixel_aspect = (16.0f / 9.0f) / target_aspect;
    REX_STORE_U32(obj + 140u, std::bit_cast<u32>(pixel_aspect));
  }
}

// ============================================================================
// Paint Booth Custom Car Baking Hooks (CustomCarBakeObj)
// - sub_825CD948: CustomCarBakeObj::OnRenderEvent (15-pass SCRAPE bake FSM)
// - sub_825BD440: CustomCarBakeObj::StartDxtEncode (untile + launch DxtEncoder)
// - sub_825BD5D0: CustomCarBakeObj::FinishDxtEncode (unlock + free untiled buf)
// ============================================================================

REX_HOOK_RAW(sub_825CD948) {
  const u32 bake_obj = ctx.r3.u32;
  const u32 event_id = ctx.r4.u32;
  __imp__sub_825CD948(ctx, base);
  if (event_id == 0x4E4F524Du && bake_obj != 0u) {
    const u32 param_obj = REX_LOAD_U32(bake_obj + 156u);
    const u32 val_ptr = (param_obj != 0u) ? REX_LOAD_U32(param_obj + 76u) : 0u;
    const bool bake_active = (val_ptr != 0u) && (REX_LOAD_U8(val_ptr) != 0u);
    const bool is_encoding = (REX_LOAD_U8(bake_obj + 124u) != 0u);
    if (bake_active || is_encoding) {
      g_custom_car_bake_grace.store(12, std::memory_order_relaxed);
      SetReadbackFilterSuspended(true);
    }
  }
}

REX_HOOK_RAW(sub_825BD440) {
  const u32 bake_obj = ctx.r3.u32;
  g_custom_car_bake_grace.store(12, std::memory_order_relaxed);
  SetReadbackFilterSuspended(true);
  __imp__sub_825BD440(ctx, base);
  if (bake_obj != 0u) {
    const u32 untiled_va = REX_LOAD_U32(bake_obj + 116u);
    const u32 dxt_dst_va = REX_LOAD_U32(bake_obj + 128u);
    u32 nonzero_any = 0u;
    u32 nonzero_rgb = 0u;
    u32 first_nz = 0u;
    if (untiled_va != 0u) {
      for (u32 i = 0u; i < 4096u; ++i) {
        const u32 px = REX_LOAD_U32(untiled_va + i * 1024u);
        if (px != 0u) {
          if (nonzero_any == 0u) {
            first_nz = px;
          }
          ++nonzero_any;
          if ((px & 0x00FFFFFFu) != 0u) {
            ++nonzero_rgb;
          }
        }
      }
    }
    const u64 n = g_custom_car_bakes.fetch_add(1, std::memory_order_relaxed) + 1u;
    g_custom_car_last_nonzero_rgb.store(nonzero_rgb, std::memory_order_relaxed);
    REXLOG_INFO(
        "[GFX] CustomCarBakeObj::StartDxtEncode #{} untiled=0x{:08X} dxt_dst=0x{:08X} "
        "nonzero_rgb={}/4096 nonzero_any={}/4096 first_nz=0x{:08X}",
        n, untiled_va, dxt_dst_va, nonzero_rgb, nonzero_any, first_nz);
  }
}

REX_HOOK_RAW(sub_825BD5D0) {
  const u32 bake_obj = ctx.r3.u32;
  const u32 dxt_dst_va = (bake_obj != 0u) ? REX_LOAD_U32(bake_obj + 128u) : 0u;
  u32 nonzero_dxt = 0u;
  u32 first_dxt = 0u;
  if (dxt_dst_va != 0u) {
    for (u32 i = 0u; i < 1024u; ++i) {
      const u32 w = REX_LOAD_U32(dxt_dst_va + i * 512u);
      if (w != 0u) {
        if (nonzero_dxt == 0u) {
          first_dxt = w;
        }
        ++nonzero_dxt;
      }
    }
  }
  __imp__sub_825BD5D0(ctx, base);
  const u64 n = g_custom_car_encodes_done.fetch_add(1, std::memory_order_relaxed) + 1u;
  g_custom_car_last_nonzero_dxt.store(nonzero_dxt, std::memory_order_relaxed);
  REXLOG_INFO(
      "[GFX] CustomCarBakeObj::FinishDxtEncode #{} dxt_dst=0x{:08X} nonzero_dxt={}/1024 "
      "first_dxt=0x{:08X}",
      n, dxt_dst_va, nonzero_dxt, first_dxt);
}
