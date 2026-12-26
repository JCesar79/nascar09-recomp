// nascar09 - Phase 4: Native HDR Luminance Readback Stabilization Hook

#include "generated/default/nascar09_funcs.h"
#include "n09_settings.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <mutex>

#include <rex/logging/log_category.h>
#include <rex/settings_registry.h>

#include <string>

namespace {

constexpr u32 kLumGlobalAddr = 0x82DEAE8Cu;
constexpr u32 kNumBlocks = 180u * 80u;      // 14,400 float4 blocks
constexpr u32 kTotalPixels = kNumBlocks * 4u;  // 57,600 pixels (320x180)
constexpr double kLogEps = 1.0e-4;
constexpr float kMaxValidLum = 65504.0f;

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

  if (n09::g_targeted_hdr_readback.load(std::memory_order_relaxed)) {
    const u32 phys = lum_buf & 0x1FFFFFFFu;
    if (phys != 0 && phys != g_bound_lum_phys.load(std::memory_order_relaxed)) {
      g_bound_lum_phys.store(phys, std::memory_order_relaxed);
      auto res = REX_SETTINGS().SetText("gpu.xenos.readback_resolve_address", std::to_string(phys));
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

  double sum = 0.0;
  u32 valid_px = 0;
  u32 zero_px = 0;
  u32 bad_px = 0;
  float min_px = kMaxValidLum;
  float max_px = 0.0f;

  for (u32 i = 0; i < kNumBlocks; ++i) {
    const u32 off_dwords = REX_LOAD_U32(idx_tbl + i * 16u);
    const u32 ea = (lum_buf + (off_dwords << 2)) & ~0xFu;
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
      sum += std::log(static_cast<double>(p) + kLogEps);
    }
  }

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

namespace n09 {

void LogGraphicsStats() {
  std::lock_guard<std::mutex> lock(g_hdr_mutex);
  REXLOG_INFO(
      "[GFX] Stats: hdr_lum_stabilize={} calls={} rejected={} median_clamped={} last_lum={:.5f}",
      g_hdr_lum_stabilize.load(std::memory_order_relaxed) ? 1 : 0, g_calls, g_rejected,
      g_median_clamped, g_last_out);
}

}  // namespace n09
