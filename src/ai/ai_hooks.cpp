// nascar09 - AI Overhaul Phase 1: Retail Bug Fixes & Spatial Awareness Foundation
//
// Nine targeted, toggleable hooks fixing verified retail EA NASCAR 09 AI defects:
//   1. sub_821D5378 - Outside/inside pass lane selection (FASTEST_LINE bug)
//   2. sub_821DD420 - Outside-pass fabs(rel_x) <= -1.9f sign bug, COL_DRAFT
//                     FASTEST_LINE rejection, and COL=8/9 blind merge guard
//   3. sub_821CFDF0 - True 43-car 2D nearest-threat scanner + pit-stall filter
//   4. sub_821D5798 - Extend lookahead waypoint ring past wp[7] (>179 mph NULL fix)
//   5. sub_821DC940 - Extend lookahead waypoint ring on waypoint advance
//   6. sub_821D18F8 - Fix TrackType==3 inverted hazard width + minimum 2.0s TTL
//   7. sub_821D41A0 - Close-range quarter-panel overlap box fix (2.25m -> 3.10m)
//   8. sub_821DA550 - Safe merge guard stripping blind force=1 in green-flag racing
//   9. sub_821DF6D0 - Safe guard rolling back blind direct line_id writes (courtesy/block)

#include "generated/default/nascar09_funcs.h"
#include "n09_settings.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <utility>

#include <rex/logging/log_category.h>

namespace n09 {
namespace {

constexpr u32 kAddrRaceMgrPtr = 0x82BB3A68u;
constexpr u32 kAddrCoreMgrPtr = 0x82C2C8CCu;
constexpr u32 kAddrSimTimeF64 = 0x82BB3AA8u;
constexpr u32 kAddrFltMax = 0x82003FA4u;
constexpr u32 kAddrPassCooldownDefault = 0x82005B24u;
constexpr u32 kAddrSideLeftBound = 0x8200603Cu;   // f11 in sub_821D41A0 (negative)
constexpr u32 kAddrSideRightBound = 0x82006040u;  // f10 in sub_821D41A0 (positive)

constexpr u32 kMgrRaceCountOffset = 0x3D3A0u;
constexpr u32 kMgrCarArrayOffset = 0x3D2F0u;
constexpr u32 kMaxCars = 43u;

inline bool AiBugfixesActive() noexcept {
  return g_ai_preset.load(std::memory_order_relaxed) != static_cast<i32>(AiPreset::kStock) &&
         g_ai_bugfixes.load(std::memory_order_relaxed);
}

inline f32 LoadF32(u8* base, u32 addr) noexcept {
  return std::bit_cast<f32>(REX_LOAD_U32(addr));
}

inline void StoreF32(u8* base, u32 addr, f32 val) noexcept {
  REX_STORE_U32(addr, std::bit_cast<u32>(val));
}

struct GuestU32Guard {
  u8* base = nullptr;
  u32 addr = 0;
  u32 saved = 0;
  bool active = false;

  GuestU32Guard() = default;

  void Engage(u8* b, u32 a, u32 temp_val) noexcept {
    base = b;
    addr = a;
    saved = REX_LOAD_U32(addr);
    REX_STORE_U32(addr, temp_val);
    active = true;
  }

  ~GuestU32Guard() noexcept {
    if (active) {
      REX_STORE_U32(addr, saved);
    }
  }

  GuestU32Guard(const GuestU32Guard&) = delete;
  GuestU32Guard& operator=(const GuestU32Guard&) = delete;
};

struct GuestFloatGuard {
  GuestU32Guard inner;

  GuestFloatGuard() = default;

  GuestFloatGuard(u8* base, u32 addr, f32 temp_val) noexcept {
    Engage(base, addr, temp_val);
  }

  void Engage(u8* base, u32 addr, f32 temp_val) noexcept {
    inner.Engage(base, addr, std::bit_cast<u32>(temp_val));
  }

  GuestFloatGuard(const GuestFloatGuard&) = delete;
  GuestFloatGuard& operator=(const GuestFloatGuard&) = delete;
};

// Phase 1 diagnostics counters.
std::atomic<u64> g_outside_lane_fixed{0};
std::atomic<u64> g_outside_pass_brake_fixed{0};
std::atomic<u64> g_draft_fastest_line_fixed{0};
std::atomic<u64> g_scanner_runs{0};
std::atomic<u64> g_waypoints_extended{0};
std::atomic<u64> g_hazards_fixed{0};
std::atomic<u64> g_hazards_cleared_past{0};
std::atomic<u64> g_blind_merges_prevented{0};

void ClearPassedHazard(u8* base, u32 ai) noexcept {
  if (ai == 0u) return;
  const u32 haz_wp = REX_LOAD_U32(ai + 0xF34u);
  const u32 wp0 = REX_LOAD_U32(ai + 0x2D8u);
  if (haz_wp == 0u || wp0 == 0u) return;

  f32 lap_len = 0.0f;
  const u32 core_mgr = REX_LOAD_U32(kAddrCoreMgrPtr);
  if (core_mgr != 0u) {
    const u32 ai_db = REX_LOAD_U32(core_mgr + 0x60u);
    if (ai_db != 0u) {
      lap_len = LoadF32(base, ai_db + 0x1B8u);
    }
  }

  const f32 s_car = LoadF32(base, wp0 + 0xACu);
  const f32 s_haz = LoadF32(base, haz_wp + 0xACu);
  f32 delta = s_haz - s_car;
  if (lap_len > 10.0f) {
    const f32 half_lap = lap_len * 0.5f;
    if (delta > half_lap) delta -= lap_len;
    else if (delta < -half_lap) delta += lap_len;
  }

  const f32 sim_time = LoadF32(base, ai + 0x2A0u);
  const f32 haz_exp = LoadF32(base, haz_wp + 0xC0u);
  if (delta <= 0.0f || sim_time >= haz_exp) {
    StoreF32(base, ai + 0xF2Cu, 1.0f);
    StoreF32(base, ai + 0xF30u, -1.0f);
    REX_STORE_U32(ai + 0xF34u, 0u);
    StoreF32(base, ai + 0x1C0u, 0.0f);
    g_hazards_cleared_past.fetch_add(1, std::memory_order_relaxed);
  }
}

void ExtendLookaheadWaypoints(u8* base, u32 ai) noexcept {
  if (ai == 0u) {
    return;
  }
  const u32 branch_id = REX_LOAD_U32(ai + 0x118u);
  for (u32 k = 8u; k <= 10u; ++k) {
    const u32 prev_wp = REX_LOAD_U32(ai + 0x2D8u + (k - 1u) * 4u);
    if (prev_wp == 0u) {
      REX_STORE_U32(ai + 0x2D8u + k * 4u, 0u);
      continue;
    }
    const u32 alt = REX_LOAD_U32(prev_wp + 0x134u);
    const u32 next_wp =
        (branch_id != 0u && alt != 0u && REX_LOAD_U32(alt + 0x150u) == branch_id)
            ? alt
            : REX_LOAD_U32(prev_wp + 0x130u);
    REX_STORE_U32(ai + 0x2D8u + k * 4u, next_wp);
    if (k == 8u && next_wp != 0u) {
      g_waypoints_extended.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

}  // namespace

void LogAiStats() {
  const auto preset = static_cast<AiPreset>(g_ai_preset.load(std::memory_order_relaxed));
  const auto rb =
      static_cast<AiRubberBandingMode>(g_ai_rubber_banding.load(std::memory_order_relaxed));
  REXLOG_INFO(
      "[AI] Stats: preset={} rubber_banding={} bugfixes={} outside_lane_fixed={} "
      "outside_pass_brake_fixed={} draft_fastest_line_fixed={} scanner_runs={} "
      "waypoints_extended={} hazards_fixed={} hazards_cleared_past={} blind_merges_prevented={}",
      AiPresetName(preset), AiRubberBandingName(rb),
      g_ai_bugfixes.load(std::memory_order_relaxed) ? 1 : 0,
      g_outside_lane_fixed.load(std::memory_order_relaxed),
      g_outside_pass_brake_fixed.load(std::memory_order_relaxed),
      g_draft_fastest_line_fixed.load(std::memory_order_relaxed),
      g_scanner_runs.load(std::memory_order_relaxed),
      g_waypoints_extended.load(std::memory_order_relaxed),
      g_hazards_fixed.load(std::memory_order_relaxed),
      g_hazards_cleared_past.load(std::memory_order_relaxed),
      g_blind_merges_prevented.load(std::memory_order_relaxed));
}

}  // namespace n09

// ============================================================================
// Hook 1: sub_821D5378 - Outside / Inside Pass Lane Selection Fix
// ============================================================================
REX_HOOK_RAW(sub_821D5378) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D5378(ctx, base);
  }

  // Both callers in sub_821DD420 keep f1 = *(f32*)0x82005B24 live across this call
  // and immediately pass it to sub_821DA550. Preserve f1 unconditionally.
  const u64 saved_f1 = ctx.f1.u64;
  const u32 ai = ctx.r3.u32;
  const u32 opp_car = ctx.r4.u32;

  const i32 mode = static_cast<i32>(REX_LOAD_U32(ai + 100u));
  const u32 car_self = REX_LOAD_U32(ai + 444u);
  if (mode == 12 || mode == 13 || mode == 14 ||
      (car_self != 0u && REX_LOAD_U8(car_self + 4424u) != 0u)) {
    ctx.r3.s64 = 21;
    ctx.f1.u64 = saved_f1;
    return;
  }

  ctx.r3.u64 = opp_car;
  ctx.r4.s64 = 0;
  sub_821D49F0(ctx, base);
  const i32 opp_line = ctx.r3.s32;

  const u32 reason = REX_LOAD_U32(ai + 0xF68u);
  i32 out_lane = 7;
  if (reason == 24u) {
    // COL == 4: pass outside.
    if (opp_line == 11 || opp_line == 7 || opp_line == 6 || opp_line == 10) {
      out_lane = 8;
      if (opp_line != 7) {
        n09::g_outside_lane_fixed.fetch_add(1, std::memory_order_relaxed);
      }
    } else {
      out_lane = 7;
    }
  } else if (reason == 25u) {
    // COL == 5: pass inside.
    if (opp_line == 11 || opp_line == 8 || opp_line == 9) {
      out_lane = 7;
    } else {
      out_lane = 8;
    }
  } else {
    out_lane = (opp_line == 7) ? 8 : 7;
  }

  ctx.r3.s64 = out_lane;
  ctx.f1.u64 = saved_f1;
}

// ============================================================================
// Hook 2: sub_821DD420 - Outside-Pass Sign Bug, COL_DRAFT FASTEST_LINE,
//                        and COL=8/9 Blind Direct line_id Guard
// ============================================================================
REX_HOOK_RAW(sub_821DD420) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DD420(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const i32 slot_idx = ctx.r4.s32;
  if (ai == 0u || slot_idx < 0 || slot_idx >= 10) {
    REX_MUSTTAIL return __imp__sub_821DD420(ctx, base);
  }

  const u32 slot_base = ai + static_cast<u32>(slot_idx) * 0x80u;
  const i32 col = static_cast<i32>(REX_LOAD_U32(slot_base + 0x39Cu));
  const u32 opp_car = REX_LOAD_U32(slot_base + 0x330u);
  const f32 rel_x = n09::LoadF32(base, slot_base + 0x358u);
  const u32 clear_l = REX_LOAD_U32(ai + 0x27Cu);
  const u32 clear_r = REX_LOAD_U32(ai + 0x280u);
  const i32 cur_line = static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu));

  {
    n09::GuestFloatGuard ttc_guard;
    n09::GuestU32Guard col_guard;

    // Fix A: retail tests fabs(rel_x) <= -1.9f (always false), slamming brakes
    // on outside passers with TTC < 3.0s even when laterally clear.
    if (col == 4 && std::fabs(rel_x) >= 1.9f) {
      ttc_guard.Engage(base, slot_base + 0x398u, 999.0f);
      n09::g_outside_pass_brake_fixed.fetch_add(1, std::memory_order_relaxed);
    }

    // Fix B: COL=8 forces RIGHT_LINE (8) and COL=9 forces LEFT_LINE (7) directly
    // without checking clear flags or side-by-side occupancy.
    const bool block_col8 =
        col == 8 && cur_line != 8 &&
        (clear_r == 0u || static_cast<i32>(REX_LOAD_U32(ai + 0xA4u)) != -1);
    const bool block_col9 =
        col == 9 && cur_line != 7 &&
        (clear_l == 0u || static_cast<i32>(REX_LOAD_U32(ai + 0xA0u)) != -1);
    if (block_col8 || block_col9) {
      col_guard.Engage(base, slot_base + 0x39Cu, 0u);
      n09::g_blind_merges_prevented.fetch_add(1, std::memory_order_relaxed);
    }

    __imp__sub_821DD420(ctx, base);
  }

  // Fix C: allow COL_DRAFT (1) to align behind cars on FASTEST_LINE (11).
  if (col == 1 && opp_car != 0u && cur_line >= 6 && cur_line != 11 && clear_l != 0u &&
      clear_r != 0u && static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu)) == cur_line &&
      n09::LoadF32(base, ai + 0x2A0u) > n09::LoadF32(base, ai + 0xF08u)) {
    ctx.r3.u64 = opp_car;
    ctx.r4.s64 = 0;
    sub_821D49F0(ctx, base);
    if (ctx.r3.s32 == 11) {
      REX_STORE_U32(ai + 0xF68u, 23u);
      REX_STORE_U32(ai + 0xF6Cu, REX_LOAD_U32(opp_car + 0x1578u));
      ctx.r3.u64 = ai;
      ctx.r4.s64 = 11;
      ctx.r6.s64 = 0;
      ctx.f1.f64 = static_cast<f64>(n09::LoadF32(base, n09::kAddrPassCooldownDefault));
      sub_821DA550(ctx, base);
      if ((ctx.r3.u32 & 0xFFu) != 0u) {
        n09::g_draft_fastest_line_fixed.fetch_add(1, std::memory_order_relaxed);
      } else {
        REX_STORE_U32(ai + 0x138u, 0xFFFFFFFFu);
      }
    }
  }
}

// ============================================================================
// Hook 3: sub_821CFDF0 - True 43-Car 2D Threat Scanner + Pit-Stall Filter
// ============================================================================
REX_HOOK_RAW(sub_821CFDF0) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821CFDF0(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai == 0u) {
    return;
  }

  // Clear 8 directional zone indices (0=FRONT .. 7=REAR).
  for (u32 i = 0u; i < 8u; ++i) {
    REX_STORE_U32(ai + 0x94u + i * 4u, 0xFFFFFFFFu);
  }

  // Reset all 10 OpponentSlot entries using the native slot initializer.
  for (u32 i = 0u; i < 10u; ++i) {
    ctx.r3.u64 = ai + 0x32Cu + i * 0x80u;
    sub_821CDD18(ctx, base);
  }

  const u32 mgr = REX_LOAD_U32(n09::kAddrRaceMgrPtr);
  const u32 self_car = REX_LOAD_U32(ai + 0x1BCu);
  if (mgr != 0u && self_car != 0u) {
    const u32 self_veh = REX_LOAD_U32(self_car + 0x10F8u);
    if (self_veh != 0u) {
      const f32 self_x = n09::LoadF32(base, self_veh + 0x3E58u);
      const f32 self_z = n09::LoadF32(base, self_veh + 0x3E60u);
      const u32 race_cnt = std::min<u32>(REX_LOAD_U32(mgr + n09::kMgrRaceCountOffset), n09::kMaxCars);

      struct Candidate {
        u32 car = 0u;
        f32 d2 = 0.0f;
      };
      Candidate top[10]{};
      int count = 0;

      for (u32 i = 0u; i < race_cnt; ++i) {
        const u32 other_car = REX_LOAD_U32(mgr + n09::kMgrCarArrayOffset + i * 4u);
        if (other_car == 0u || other_car == self_car) {
          continue;
        }
        const i32 other_id = static_cast<i32>(REX_LOAD_U32(other_car + 0x1680u));
        if (other_id < 0 || other_id >= static_cast<i32>(n09::kMaxCars)) {
          continue;
        }
        if (REX_LOAD_U32(other_car + 0x68u) == 6u) {
          continue;  // IN_PITSTALL
        }
        if (REX_LOAD_U32(other_car + 0x64u) == 1u) {
          continue;  // RETIRED
        }
        const u32 other_veh = REX_LOAD_U32(other_car + 0x10F8u);
        if (other_veh == 0u || REX_LOAD_U8(other_veh + 0x3D90u) != 0u) {
          continue;
        }
        const f32 dx = n09::LoadF32(base, other_veh + 0x3E58u) - self_x;
        const f32 dz = n09::LoadF32(base, other_veh + 0x3E60u) - self_z;
        const f32 d2 = dx * dx + dz * dz;

        if (count == 10 && d2 >= top[9].d2) {
          continue;
        }
        int pos = count < 10 ? count : 9;
        while (pos > 0 && d2 < top[pos - 1].d2) {
          top[pos] = top[pos - 1];
          --pos;
        }
        top[pos] = Candidate{other_car, d2};
        if (count < 10) {
          ++count;
        }
      }

      for (int k = 0; k < count; ++k) {
        const u32 slot = ai + 0x32Cu + static_cast<u32>(k) * 0x80u;
        REX_STORE_U32(slot + 0x04u, top[k].car);
        n09::StoreF32(base, slot + 0x5Cu, top[k].d2);
      }
    }
  }

  if (REX_LOAD_U8(ai + 0x130u) != 0u) {
    REX_STORE_U8(ai + 0x130u, 0u);
  }
  n09::g_scanner_runs.fetch_add(1, std::memory_order_relaxed);
}

// ============================================================================
// Hooks 4 & 5: sub_821D5798 & sub_821DC940 - >179 mph Lookahead Waypoint Fill
// ============================================================================
REX_HOOK_RAW(sub_821D5798) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D5798(ctx, base);
  }
  const u32 ai = ctx.r3.u32;
  __imp__sub_821D5798(ctx, base);
  n09::ExtendLookaheadWaypoints(base, ai);
}

REX_HOOK_RAW(sub_821DC940) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DC940(ctx, base);
  }
  const u32 ai = ctx.r3.u32;
  __imp__sub_821DC940(ctx, base);
  const u64 ret_r3 = ctx.r3.u64;
  if (ctx.r3.u32 != 0u && ai != 0u && REX_LOAD_U32(ai + 0x2D8u) != 0u) {
    n09::ExtendLookaheadWaypoints(base, ai);
    n09::ClearPassedHazard(base, ai);
  }
  ctx.r3.u64 = ret_r3;
}

// ============================================================================
// Hook 6: sub_821D18F8 - Wreck Hazard TrackType==3 Width & TTL Fix
// ============================================================================
REX_HOOK_RAW(sub_821D18F8) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D18F8(ctx, base);
  }

  const u32 wp = ctx.r3.u32;
  if (wp == 0u || REX_LOAD_U32(wp + 0x150u) != 0u) {
    return;
  }
  const f32 cur_exp = n09::LoadF32(base, wp + 0xC0u);
  const f32 flt_max = n09::LoadF32(base, n09::kAddrFltMax);
  if (cur_exp >= flt_max) {
    return;
  }

  const f32 haz_speed = static_cast<f32>(ctx.f1.f64);
  const f32 ttl = static_cast<f32>(ctx.f2.f64);
  f32 min_lat = static_cast<f32>(ctx.f3.f64);
  f32 max_lat = static_cast<f32>(ctx.f4.f64);
  if (min_lat > max_lat) {
    std::swap(min_lat, max_lat);
  }

  REX_STORE_U32(wp + 0x160u, 1u);
  const f32 sim_time = static_cast<f32>(std::bit_cast<f64>(REX_LOAD_U64(n09::kAddrSimTimeF64)));

  if (sim_time > cur_exp) {
    n09::StoreF32(base, wp + 0xB8u, min_lat);
    n09::StoreF32(base, wp + 0xBCu, max_lat);
    n09::StoreF32(base, wp + 0x164u, haz_speed);
  } else {
    const f32 cur_speed = n09::LoadF32(base, wp + 0x164u);
    if (haz_speed <= cur_speed) {
      const f32 cur_min = n09::LoadF32(base, wp + 0xB8u);
      const f32 cur_max = n09::LoadF32(base, wp + 0xBCu);
      if (cur_min > cur_max) {
        n09::StoreF32(base, wp + 0xB8u, min_lat);
        n09::StoreF32(base, wp + 0xBCu, max_lat);
      } else {
        if (min_lat < cur_min) n09::StoreF32(base, wp + 0xB8u, min_lat);
        if (max_lat > cur_max) n09::StoreF32(base, wp + 0xBCu, max_lat);
      }
      n09::StoreF32(base, wp + 0x164u, haz_speed);
    }
  }

  const f32 effective_ttl = std::max(ttl, 0.85f);
  n09::StoreF32(base, wp + 0xC0u, sim_time + effective_ttl);
  n09::g_hazards_fixed.fetch_add(1, std::memory_order_relaxed);
}

// ============================================================================
// Hook 7: sub_821D41A0 - Close-Range Quarter-Panel Overlap Box Fix
// ============================================================================
REX_HOOK_RAW(sub_821D41A0) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D41A0(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const i32 slot_idx = ctx.r4.s32;
  __imp__sub_821D41A0(ctx, base);

  if (ai == 0u || slot_idx < 0 || slot_idx >= 10) {
    return;
  }

  const u32 slot_base = ai + static_cast<u32>(slot_idx) * 0x80u;
  if (REX_LOAD_U8(slot_base + 0x32Du) == 0u) {
    return;
  }
  const u32 opp_car = REX_LOAD_U32(slot_base + 0x330u);
  if (opp_car == 0u) {
    return;
  }

  // Opponent front/rear sample offsets are +-2.25m (sub_821CF2B0). Promote any
  // sample within (-3.10m, +3.10m) to SIDE_L/SIDE_R (never write .rdata).
  const f32 left_bound = n09::LoadF32(base, n09::kAddrSideLeftBound);
  const f32 right_bound = n09::LoadF32(base, n09::kAddrSideRightBound);
  for (i32 pt = 0; pt < 3; ++pt) {
    const u32 pt_addr = slot_base + 0x334u + static_cast<u32>(pt) * 12u;
    const f32 rel_x = n09::LoadF32(base, pt_addr);
    const f32 rel_z = n09::LoadF32(base, pt_addr + 8u);
    if (rel_z <= -3.10f || rel_z >= 3.10f) {
      continue;
    }
    if (rel_x < 0.0f) {
      const f32 cur_left = n09::LoadF32(base, ai + 0x8Cu);
      if (rel_x > cur_left) {
        if (rel_x > left_bound) {
          const f32 self_m = n09::LoadF32(base, ai + 0x2B4u);
          const f32 opp_m = n09::LoadF32(base, opp_car + 0x2B4u);
          n09::StoreF32(base, ai + 0x2B4u, std::min(self_m, opp_m));
          REX_STORE_U32(ai + 0xA0u, static_cast<u32>(slot_idx));
          REX_STORE_U32(ai + 0xC0u, static_cast<u32>(pt));
          if (static_cast<i32>(REX_LOAD_U32(ai + 0xA8u)) == slot_idx) {
            REX_STORE_U32(ai + 0xA8u, 0xFFFFFFFFu);
          }
        }
        n09::StoreF32(base, ai + 0x8Cu, rel_x);
      }
    } else {
      const f32 cur_right = n09::LoadF32(base, ai + 0x90u);
      if (rel_x < cur_right) {
        if (rel_x < right_bound) {
          const f32 self_m = n09::LoadF32(base, ai + 0x2B0u);
          const f32 opp_m = n09::LoadF32(base, opp_car + 0x2B0u);
          n09::StoreF32(base, ai + 0x2B0u, std::min(self_m, opp_m));
          REX_STORE_U32(ai + 0xA4u, static_cast<u32>(slot_idx));
          REX_STORE_U32(ai + 0xC4u, static_cast<u32>(pt));
          if (static_cast<i32>(REX_LOAD_U32(ai + 0xACu)) == slot_idx) {
            REX_STORE_U32(ai + 0xACu, 0xFFFFFFFFu);
          }
        }
        n09::StoreF32(base, ai + 0x90u, rel_x);
      }
    }
  }
}

// ============================================================================
// Hook 8: sub_821DA550 - Safe Merge Guard (Strip Blind force=1 in Racing)
// ============================================================================
REX_HOOK_RAW(sub_821DA550) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DA550(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const i32 target_line = ctx.r4.s32;
  const u32 force = ctx.r6.u32 & 0xFFu;
  bool stripped_force = false;

  if (force != 0u && ai != 0u) {
    const i32 mode = static_cast<i32>(REX_LOAD_U32(ai + 0x64u));
    const i32 cur_line = static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu));
    const u8 on_track = REX_LOAD_U8(ai + 0x10Cu);
    if (mode == 3 && cur_line >= 5 && target_line >= 5 && target_line < 15 && on_track != 0u) {
      ctx.r6.u64 = 0;
      stripped_force = true;
    }
  }

  __imp__sub_821DA550(ctx, base);
  if (stripped_force && (ctx.r3.u32 & 0xFFu) == 0u) {
    n09::g_blind_merges_prevented.fetch_add(1, std::memory_order_relaxed);
  }
}

// ============================================================================
// Hook 9: sub_821DF6D0 - Safe Direct line_id Write Guard (Courtesy / Blocking)
// ============================================================================
REX_HOOK_RAW(sub_821DF6D0) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DF6D0(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  struct LaneTransitionSnapshot {
    u32 line_id = 0u;
    u32 f_fc = 0u;
    u32 f_104 = 0u;
    u32 f_1b4 = 0u;
    u32 f_1d4 = 0u;
    u32 f_f08 = 0u;
    u32 f_f0c = 0u;
    u32 f_f10 = 0u;
    u32 f_f14 = 0u;
    u32 f_f18 = 0u;
    u32 f_f1c = 0u;
  };
  LaneTransitionSnapshot snap{};
  if (ai != 0u) {
    snap.line_id = REX_LOAD_U32(ai + 0x7Cu);
    snap.f_fc = REX_LOAD_U32(ai + 0xFCu);
    snap.f_104 = REX_LOAD_U32(ai + 0x104u);
    snap.f_1b4 = REX_LOAD_U32(ai + 0x1B4u);
    snap.f_1d4 = REX_LOAD_U32(ai + 0x1D4u);
    snap.f_f08 = REX_LOAD_U32(ai + 0xF08u);
    snap.f_f0c = REX_LOAD_U32(ai + 0xF0Cu);
    snap.f_f10 = REX_LOAD_U32(ai + 0xF10u);
    snap.f_f14 = REX_LOAD_U32(ai + 0xF14u);
    snap.f_f18 = REX_LOAD_U32(ai + 0xF18u);
    snap.f_f1c = REX_LOAD_U32(ai + 0xF1Cu);
  }

  __imp__sub_821DF6D0(ctx, base);

  if (ai != 0u && static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) == 3) {
    const i32 new_line = static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu));
    if (new_line != static_cast<i32>(snap.line_id)) {
      const bool blocked_right =
          (new_line == 8 || new_line == 9) &&
          (REX_LOAD_U32(ai + 0x280u) == 0u || static_cast<i32>(REX_LOAD_U32(ai + 0xA4u)) != -1);
      const bool blocked_left =
          (new_line == 7 || new_line == 6) &&
          (REX_LOAD_U32(ai + 0x27Cu) == 0u || static_cast<i32>(REX_LOAD_U32(ai + 0xA0u)) != -1);
      if (blocked_right || blocked_left) {
        REX_STORE_U32(ai + 0x7Cu, snap.line_id);
        REX_STORE_U32(ai + 0xFCu, snap.f_fc);
        REX_STORE_U32(ai + 0x104u, snap.f_104);
        REX_STORE_U32(ai + 0x1B4u, snap.f_1b4);
        REX_STORE_U32(ai + 0x1D4u, snap.f_1d4);
        REX_STORE_U32(ai + 0xF08u, snap.f_f08);
        REX_STORE_U32(ai + 0xF0Cu, snap.f_f0c);
        REX_STORE_U32(ai + 0xF10u, snap.f_f10);
        REX_STORE_U32(ai + 0xF14u, snap.f_f14);
        REX_STORE_U32(ai + 0xF18u, snap.f_f18);
        REX_STORE_U32(ai + 0xF1Cu, snap.f_f1c);
        n09::g_blind_merges_prevented.fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
}
