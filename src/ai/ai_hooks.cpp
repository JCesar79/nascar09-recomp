// nascar09 - AI Overhaul Phases 1-4: Bug Fixes, Racecraft, Controls & Fair Physics
//
// Phase 1 (ai_bugfixes) - nine targeted hooks fixing verified retail defects:
//   1. sub_821D5378 - Outside/inside pass lane selection (FASTEST_LINE bug)
//   2. sub_821DD420 - Outside-pass fabs(rel_x) <= -1.9f sign bug, COL_DRAFT
//                     FASTEST_LINE rejection, and COL=8/9 blind merge guard
//   3. sub_821CFDF0 - True 43-car 2D nearest-threat scanner + pit-stall filter
//   4. sub_821D5798 - Extend lookahead waypoint ring past wp[7] (>179 mph NULL fix)
//   5. sub_821DC940 - Extend lookahead waypoint ring on waypoint advance
//   6. sub_821D18F8 - Preserve [+1.0, -1.0] speed-only sentinel; extend TTL on lateral hazards
//   7. sub_821D41A0 - Close-range quarter-panel overlap box fix (2.25m -> 3.10m)
//   8. sub_821DA550 - Safe merge guard stripping blind force=1 in green-flag racing
//   9. sub_821DF6D0 - Safe guard rolling back blind direct line_id writes (courtesy/block)
//
// Phase 2 (ai_racecraft) - unlocking dormant/half-wired retail AI systems:
//   - sub_821DAB08 - Fix wrong-waypoint bug when ai+0xF18 <= 0
//   - sub_821E3408 - Revive dead FASTEST_LINE groove blender (Courtesy-scaled radius),
//                    Fitness late-race composure, MaxSpeedRatingDifferenceToDraft
//                    (ai_db+0xAC8), Reputation draft attraction & Speedway (0) drafting
//   - sub_821E1460 - Expand OP_DRAFT runs (SS=45m), recalibrated OP_BATTLE (2.5-4.0s)
//                    with Fitness + late-race drive (Status/Fitness/Intimidation),
//                    Courtesy-gated bump-and-run (0xC)
//   - sub_821DA550 - Faster retail lane blend_step (0.011) & trimmed cooldown (0.60x)
//   - sub_821DF6D0 - Narrow closing-speed deadzone + wire ai+0xE4 intimidation,
//                    ai+0x4C Courtesy & ai+0x5C Reputation
//   - sub_821CF5A8 - Replace backwards +5% dirty-air speed cheat with subtle aero tight
//   - sub_82338B18 - Scale AI slipstream by player draft strength (sub_821B0B00(mgr, 3))
//
// Phase 3 (ai_controls) - controls smoothness, caution/pit awareness & spin recovery:
//   - sub_821DC0E8 - Eliminate simultaneous throttle+brake drag
//   - sub_821D3790 - Pit-exit/caution forward spacing + smooth overspeed/soft-cap cliffs
//                    (preserving retail TC/ABS)
//   - sub_821D4D10 - Fix >100m caution catch-up pack split
//   - sub_821D27E8 - Enable spin detection under active yellow caution
//   - sub_821DBDB8 - Hold brakes during spin rejoin when fast oncoming traffic approaches
//
// Phase 4 (ai_rubber_banding & ai_fair_physics) - fairness & consistency:
//   - sub_82231B78 - Anti-rubber-banding AI SpeedComp multiplier (car+0xF88)
//   - sub_8223B740 - Anti-rubber-banding player SpeedComp assist (sc+84..100)
//   - sub_82362220 - AI-only tire wear falloff (2x/55% Enhanced, 3x/45% Simulation)
//   - sub_82359F40 - Balanced high-difficulty AI physics scaling (AIStrength > 100)
//
// Phase 5 (Groups 5A + 5B + 5C) - structural EA AI fixes, strategy & traffic:
//   5A (ai_controls):
//     - sub_821DC0E8 + sub_821D1C18 - Fix alternating decel=0.0f & apex stale brake
//     - sub_821D3790 - Fix unconditional steering-angle throttle cut (-1.5%..-35%)
//     - sub_821D3280 - Short-track 4->3 downshift lug prevention
//   5B (ai_strategy):
//     - sub_821DCE00 - Tire-wear pit thresholds, laps-rem guard & split cautions
//     - sub_821DD098 - Laps-remaining fuel + 2-tire / splash-and-go pit service
//     - sub_821DA458 - Fix 0x8A64 vs 0x8784 pit-window stagger (3-7 lap spread)
//     - sub_821D84B0 + sub_821CFC90 - Null-roster ai+0x20 guard & live qual rating
//     - sub_821D0808 - Revive Consistency loose-car mistakes & fix +20% grip boost
//   5C (ai_bugfixes / ai_racecraft):
//     - sub_821DEE38 - Sync clear flags, TireWearToTakeHighLine guard & lapped yield
//     - sub_821DA800 + sub_821D3790 - Fix side-rub stale grip & per-wheel bump grip
//     - sub_821E0318 - Cap runaway ai+0xF30 & revive opp+0x19A wreck squeeze
//     - sub_821D3D58 - Fix right-corridor hazard slew +0.1f vs -0.1f sign typo
//     - sub_821DDEB8 - Restore ai+0x08/0x0C/0x14 after pit stops / aborted pits
//     - sub_821DA550 / sub_821E1460 / sub_821DF6D0 / sub_821E3408 extensions:
//       sync clear flags, courtesy-stall unlock, teammate draft & OP_FALLBACK (0xE)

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
constexpr u32 kAddrTrackType = 0x82C84C98u;
constexpr u32 kAddrDraftMgrPtr = 0x82B25B88u;
constexpr u32 kAddrGlobalThrSub = 0x82B2E9D8u;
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

inline bool AiRacecraftActive() noexcept {
  return g_ai_preset.load(std::memory_order_relaxed) != static_cast<i32>(AiPreset::kStock) &&
         g_ai_racecraft.load(std::memory_order_relaxed);
}

inline bool AiControlsActive() noexcept {
  return g_ai_preset.load(std::memory_order_relaxed) != static_cast<i32>(AiPreset::kStock) &&
         g_ai_controls.load(std::memory_order_relaxed);
}

inline bool AiFairPhysicsActive() noexcept {
  return g_ai_preset.load(std::memory_order_relaxed) != static_cast<i32>(AiPreset::kStock) &&
         g_ai_fair_physics.load(std::memory_order_relaxed);
}

inline bool AiStrategyActive() noexcept {
  return g_ai_preset.load(std::memory_order_relaxed) != static_cast<i32>(AiPreset::kStock) &&
         g_ai_strategy.load(std::memory_order_relaxed);
}

inline i32 GetSessionType(u8* base) noexcept {
  const u32 core_mgr = REX_LOAD_U32(kAddrCoreMgrPtr);
  if (core_mgr == 0u) return 0;
  const u32 sess_ptr = REX_LOAD_U32(core_mgr + 0x88u);
  return sess_ptr != 0u ? static_cast<i32>(REX_LOAD_U32(sess_ptr)) : 0;
}

inline void SyncClearFlags(u8* base, u32 ai) noexcept {
  if (ai == 0u) return;
  const f32 sim_time = std::bit_cast<f32>(REX_LOAD_U32(ai + 0x2A0u));
  const f32 cl_time = std::bit_cast<f32>(REX_LOAD_U32(ai + 0x274u));
  const f32 cr_time = std::bit_cast<f32>(REX_LOAD_U32(ai + 0x278u));
  const bool cl = (cl_time < sim_time) && (static_cast<i32>(REX_LOAD_U32(ai + 0xA0u)) == -1);
  const bool cr = (cr_time < sim_time) && (static_cast<i32>(REX_LOAD_U32(ai + 0xA4u)) == -1);
  REX_STORE_U32(ai + 0x27Cu, cl ? 1u : 0u);
  REX_STORE_U32(ai + 0x280u, cr ? 1u : 0u);
}

struct BoolScopeGuard {
  bool* flag = nullptr;
  bool prev = false;
  BoolScopeGuard(bool* f, bool val) noexcept : flag(f), prev(f ? *f : false) {
    if (flag) *flag = val;
  }
  ~BoolScopeGuard() noexcept {
    if (flag) *flag = prev;
  }
  BoolScopeGuard(const BoolScopeGuard&) = delete;
  BoolScopeGuard& operator=(const BoolScopeGuard&) = delete;
};

thread_local bool g_dc0e8_racing_lookahead = false;
thread_local bool g_d84b0_qual_init = false;

struct BumpGripBackup {
  f32 grip[4] = {};
  u32 mask = 0u;
  bool active = false;
};
BumpGripBackup g_bump_grip[kMaxCars]{};

inline bool IsAiSimulationPreset() noexcept {
  return g_ai_preset.load(std::memory_order_relaxed) == static_cast<i32>(AiPreset::kSimulation);
}

inline bool IsGreenFlag(u8* base) noexcept {
  const u32 core_mgr = REX_LOAD_U32(kAddrCoreMgrPtr);
  if (core_mgr == 0u) return false;
  const u32 rules = REX_LOAD_U32(core_mgr + 0x3Cu);
  return rules != 0u && REX_LOAD_U32(rules + 0xF0u) == 0u;
}

inline u32 NextLocalRand() noexcept {
  static std::atomic<u32> s_rng{0x9E3779B9u};
  u32 x = s_rng.load(std::memory_order_relaxed);
  for (;;) {
    u32 nx = x;
    nx ^= nx << 13;
    nx ^= nx >> 17;
    nx ^= nx << 5;
    if (s_rng.compare_exchange_weak(x, nx, std::memory_order_relaxed)) {
      return nx;
    }
  }
}

inline f32 LoadF32(u8* base, u32 addr) noexcept {
  return std::bit_cast<f32>(REX_LOAD_U32(addr));
}

inline void StoreF32(u8* base, u32 addr, f32 val) noexcept {
  REX_STORE_U32(addr, std::bit_cast<u32>(val));
}

inline f32 GetCarSpeed(u8* base, u32 car) noexcept {
  if (car == 0u) return 0.0f;
  const u32 veh = REX_LOAD_U32(car + 0x10F8u);
  if (veh == 0u) return 0.0f;
  const f32 vx = LoadF32(base, veh + 0x3AA4u);
  const f32 vy = LoadF32(base, veh + 0x3AA8u);
  const f32 vz = LoadF32(base, veh + 0x3AACu);
  return std::sqrt(vx * vx + vy * vy + vz * vz);
}

inline f32 GetTrackSpeedRating(u8* base, u32 ai, u32 track_type) noexcept {
  if (ai == 0u) return 0.5f;
  // Verified from sub_821CFC90 / sub_821D84B0 / sub_8231422C:
  //   0 = Speedway (+0x2C), 1 = SuperSpeedway (+0x28),
  //   2 = ShortTrack (+0x24), 3 = RoadCourse (+0x30).
  switch (track_type) {
    case 0u: return LoadF32(base, ai + 0x2Cu);  // Speedway
    case 1u: return LoadF32(base, ai + 0x28u);  // SuperSpeedway
    case 2u: return LoadF32(base, ai + 0x24u);  // ShortTrack
    case 3u: return LoadF32(base, ai + 0x30u);  // RoadCourse
    default: return 0.5f;
  }
}

inline f32 GetLateRaceDrive(u8* base, u32 ai) noexcept {
  if (ai == 0u) return 0.5f;
  const f32 status = std::clamp(LoadF32(base, ai + 0x48u), 0.0f, 1.0f);
  const f32 fitness = std::clamp(LoadF32(base, ai + 0x40u), 0.0f, 1.0f);
  const f32 intim = std::clamp(LoadF32(base, ai + 0x44u), 0.0f, 1.0f);
  return 0.35f * status + 0.35f * fitness + 0.30f * intim;
}

inline f32 GetRaceProgress(u8* base, u32 ai, i32* total_laps_out = nullptr) noexcept {
  if (total_laps_out) *total_laps_out = 0;
  if (ai == 0u) return 0.0f;
  const u32 core_mgr = REX_LOAD_U32(kAddrCoreMgrPtr);
  if (core_mgr == 0u) return 0.0f;
  const u32 rules = REX_LOAD_U32(core_mgr + 0x3Cu);
  if (rules == 0u) return 0.0f;
  const i32 total_laps = static_cast<i32>(REX_LOAD_U32(rules + 0x10u));
  if (total_laps_out) *total_laps_out = total_laps;
  if (total_laps <= 0) return 0.0f;
  const u32 self_car = REX_LOAD_U32(ai + 0x1BCu);
  if (self_car == 0u) return 0.0f;
  const i32 cur_lap = static_cast<i32>(REX_LOAD_U32(self_car + 0x1110u));
  return std::clamp(static_cast<f32>(cur_lap) / static_cast<f32>(total_laps), 0.0f, 1.0f);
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

// Phase 2 diagnostics counters.
std::atomic<u64> g_groove_blends_active{0};
std::atomic<u64> g_draft_partners_set{0};
std::atomic<u64> g_draft_runs_launched{0};
std::atomic<u64> g_battles_triggered{0};
std::atomic<u64> g_bump_and_runs{0};
std::atomic<u64> g_intimidations_yielded{0};
std::atomic<u64> g_deadzone_passes_unlocked{0};
std::atomic<u64> g_dab08_wp_fixed{0};
std::atomic<u64> g_aero_tight_ticks{0};
std::atomic<u64> g_slipstream_synced{0};
std::atomic<u64> g_clutch_moves{0};

// Phase 3 diagnostics counters.
std::atomic<u64> g_brake_drag_fixed{0};
std::atomic<u64> g_throttle_cliffs_smoothed{0};
std::atomic<u64> g_caution_catchups_fixed{0};
std::atomic<u64> g_caution_pit_avoids{0};
std::atomic<u64> g_caution_spins_detected{0};
std::atomic<u64> g_unsafe_rejoins_held{0};

// Phase 4 diagnostics counters.
std::atomic<u64> g_rubber_band_blocked{0};
std::atomic<u64> g_rubber_band_damped{0};
std::atomic<u64> g_tire_wear_ticks{0};
std::atomic<u64> g_fair_physics_scaled{0};

// Phase 5 diagnostics counters.
std::atomic<u64> g_decel_bug_fixed{0};
std::atomic<u64> g_coast_brake_cleared{0};
std::atomic<u64> g_steer_thr_cut_fixed{0};
std::atomic<u64> g_shorttrack_downshifts{0};
std::atomic<u64> g_tire_pits_deferred{0};
std::atomic<u64> g_caution_splits_stayed{0};
std::atomic<u64> g_smart_pit_services{0};
std::atomic<u64> g_pit_staggers_fixed{0};
std::atomic<u64> g_qual_ratings_wired{0};
std::atomic<u64> g_mistakes_triggered{0};
std::atomic<u64> g_highline_guarded{0};
std::atomic<u64> g_lapped_yields_fixed{0};
std::atomic<u64> g_bump_grips_fixed{0};
std::atomic<u64> g_hazard_squeezes_fixed{0};
std::atomic<u64> g_corridor_slew_fixed{0};
std::atomic<u64> g_postpit_spacing_fixed{0};
std::atomic<u64> g_courtesy_stalls_fixed{0};
std::atomic<u64> g_teammate_drafts{0};
std::atomic<u64> g_fallback_runs{0};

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
      "[AI] Stats: preset={} rubber_banding={} bugfixes={} racecraft={} controls={} fair_physics={} strategy={} "
      "outside_lane_fixed={} outside_pass_brake_fixed={} draft_fastest_line_fixed={} "
      "scanner_runs={} waypoints_extended={} hazards_fixed={} hazards_cleared_past={} "
      "blind_merges_prevented={} groove_blends={} draft_partners={} draft_runs={} battles={} "
      "bump_and_runs={} intimidations_yielded={} deadzone_passes={} dab08_wp_fixed={} "
      "aero_tight={} slipstream_synced={} clutch_moves={} brake_drag_fixed={} "
      "throttle_cliffs_smoothed={} caution_catchups_fixed={} caution_pit_avoids={} "
      "caution_spins_detected={} unsafe_rejoins_held={} rubber_band_blocked={} "
      "rubber_band_damped={} tire_wear_ticks={} fair_physics_scaled={} "
      "decel_bug_fixed={} coast_brake_cleared={} steer_thr_cut_fixed={} shorttrack_downshifts={} "
      "tire_pits_deferred={} caution_splits_stayed={} smart_pit_services={} pit_staggers_fixed={} "
      "qual_ratings_wired={} mistakes_triggered={} highline_guarded={} lapped_yields_fixed={} "
      "bump_grips_fixed={} hazard_squeezes_fixed={} corridor_slew_fixed={} postpit_spacing_fixed={} "
      "courtesy_stalls_fixed={} teammate_drafts={} fallback_runs={}",
      AiPresetName(preset), AiRubberBandingName(rb),
      g_ai_bugfixes.load(std::memory_order_relaxed) ? 1 : 0,
      g_ai_racecraft.load(std::memory_order_relaxed) ? 1 : 0,
      g_ai_controls.load(std::memory_order_relaxed) ? 1 : 0,
      g_ai_fair_physics.load(std::memory_order_relaxed) ? 1 : 0,
      g_ai_strategy.load(std::memory_order_relaxed) ? 1 : 0,
      g_outside_lane_fixed.load(std::memory_order_relaxed),
      g_outside_pass_brake_fixed.load(std::memory_order_relaxed),
      g_draft_fastest_line_fixed.load(std::memory_order_relaxed),
      g_scanner_runs.load(std::memory_order_relaxed),
      g_waypoints_extended.load(std::memory_order_relaxed),
      g_hazards_fixed.load(std::memory_order_relaxed),
      g_hazards_cleared_past.load(std::memory_order_relaxed),
      g_blind_merges_prevented.load(std::memory_order_relaxed),
      g_groove_blends_active.load(std::memory_order_relaxed),
      g_draft_partners_set.load(std::memory_order_relaxed),
      g_draft_runs_launched.load(std::memory_order_relaxed),
      g_battles_triggered.load(std::memory_order_relaxed),
      g_bump_and_runs.load(std::memory_order_relaxed),
      g_intimidations_yielded.load(std::memory_order_relaxed),
      g_deadzone_passes_unlocked.load(std::memory_order_relaxed),
      g_dab08_wp_fixed.load(std::memory_order_relaxed),
      g_aero_tight_ticks.load(std::memory_order_relaxed),
      g_slipstream_synced.load(std::memory_order_relaxed),
      g_clutch_moves.load(std::memory_order_relaxed),
      g_brake_drag_fixed.load(std::memory_order_relaxed),
      g_throttle_cliffs_smoothed.load(std::memory_order_relaxed),
      g_caution_catchups_fixed.load(std::memory_order_relaxed),
      g_caution_pit_avoids.load(std::memory_order_relaxed),
      g_caution_spins_detected.load(std::memory_order_relaxed),
      g_unsafe_rejoins_held.load(std::memory_order_relaxed),
      g_rubber_band_blocked.load(std::memory_order_relaxed),
      g_rubber_band_damped.load(std::memory_order_relaxed),
      g_tire_wear_ticks.load(std::memory_order_relaxed),
      g_fair_physics_scaled.load(std::memory_order_relaxed),
      g_decel_bug_fixed.load(std::memory_order_relaxed),
      g_coast_brake_cleared.load(std::memory_order_relaxed),
      g_steer_thr_cut_fixed.load(std::memory_order_relaxed),
      g_shorttrack_downshifts.load(std::memory_order_relaxed),
      g_tire_pits_deferred.load(std::memory_order_relaxed),
      g_caution_splits_stayed.load(std::memory_order_relaxed),
      g_smart_pit_services.load(std::memory_order_relaxed),
      g_pit_staggers_fixed.load(std::memory_order_relaxed),
      g_qual_ratings_wired.load(std::memory_order_relaxed),
      g_mistakes_triggered.load(std::memory_order_relaxed),
      g_highline_guarded.load(std::memory_order_relaxed),
      g_lapped_yields_fixed.load(std::memory_order_relaxed),
      g_bump_grips_fixed.load(std::memory_order_relaxed),
      g_hazard_squeezes_fixed.load(std::memory_order_relaxed),
      g_corridor_slew_fixed.load(std::memory_order_relaxed),
      g_postpit_spacing_fixed.load(std::memory_order_relaxed),
      g_courtesy_stalls_fixed.load(std::memory_order_relaxed),
      g_teammate_drafts.load(std::memory_order_relaxed),
      g_fallback_runs.load(std::memory_order_relaxed));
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
// Hook 6: sub_821D18F8 - Preserve Speed-Only Sentinel & Extend Lateral TTL
// ============================================================================
REX_HOOK_RAW(sub_821D18F8) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D18F8(ctx, base);
  }

  const f32 ttl = static_cast<f32>(ctx.f2.f64);
  const f32 min_lat = static_cast<f32>(ctx.f3.f64);
  const f32 max_lat = static_cast<f32>(ctx.f4.f64);

  // Preserve EA's intentional [min_lat > max_lat] (+1.0, -1.0) speed-only
  // sentinel used during caution/restart (0x82AD2330) and Road Courses
  // (TrackType == 3). Only extend sub-second TTL on real physical wreck
  // hazards where min_lat <= max_lat.
  if (min_lat <= max_lat && ttl < 0.85f) {
    ctx.f2.f64 = 0.85;
    n09::g_hazards_fixed.fetch_add(1, std::memory_order_relaxed);
  }

  REX_MUSTTAIL return __imp__sub_821D18F8(ctx, base);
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
// Hook 8: sub_821DA550 - Safe Merge Guard + Responsive Retail Lane Blending
// ============================================================================
REX_HOOK_RAW(sub_821DA550) {
  const bool bugfixes = n09::AiBugfixesActive();
  const bool racecraft = n09::AiRacecraftActive();
  if (!bugfixes && !racecraft) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DA550(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const i32 target_line = ctx.r4.s32;
  const u32 force = ctx.r6.u32 & 0xFFu;
  bool stripped_force = false;
  bool racing_lane_change = false;
  i32 prev_line = 0;

  if (ai != 0u) {
    const i32 mode = static_cast<i32>(REX_LOAD_U32(ai + 0x64u));
    prev_line = static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu));
    const u8 on_track = REX_LOAD_U8(ai + 0x10Cu);
    racing_lane_change =
        (mode == 3 && on_track != 0u && prev_line >= 5 && target_line >= 5 && target_line < 15);
    if (bugfixes && racing_lane_change) {
      n09::SyncClearFlags(base, ai);
    }
    if (bugfixes && force != 0u && racing_lane_change) {
      ctx.r6.u64 = 0;
      stripped_force = true;
    }
    if (racecraft && racing_lane_change && ctx.f1.f64 > 0.0 && ctx.f1.f64 < 0.011) {
      ctx.f1.f64 = 0.011;  // ~1.5s smooth blend instead of 3.33s (0.005)
    }
  }

  __imp__sub_821DA550(ctx, base);
  const bool accepted = (ctx.r3.u32 & 0xFFu) != 0u;
  if (stripped_force && !accepted) {
    n09::g_blind_merges_prevented.fetch_add(1, std::memory_order_relaxed);
  }
  if (racecraft && accepted && racing_lane_change &&
      static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu)) == target_line && target_line != prev_line) {
    const f32 sim_time = n09::LoadF32(base, ai + 0x2A0u);
    const f32 cd = n09::LoadF32(base, ai + 0xF08u) - sim_time;
    if (cd > 2.0f) {
      n09::StoreF32(base, ai + 0xF08u, sim_time + cd * 0.60f);
    }
  }
}

// ============================================================================
// Hook 9: sub_821DF6D0 - Safe Direct line_id Guard + Deadzone Fix + Intimidation
// ============================================================================
REX_HOOK_RAW(sub_821DF6D0) {
  const bool bugfixes = n09::AiBugfixesActive();
  const bool racecraft = n09::AiRacecraftActive();
  if (!bugfixes && !racecraft) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DF6D0(ctx, base);
  }

  // Verified ABI: r3=opp_car (ahead), r4=self_ai (trailing), r8=opp_wp,
  // f1=rel_z, f2=rel_v_eff (negative when closing), f3=opp_lat.
  const u32 ai = ctx.r3.u32;
  const u32 self_ai = ctx.r4.u32;
  const u32 opp_wp = ctx.r8.u32;
  const f32 rel_z = static_cast<f32>(ctx.f1.f64);
  const f32 rel_v = static_cast<f32>(ctx.f2.f64);
  const f32 opp_lat = static_cast<f32>(ctx.f3.f64);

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
  if (bugfixes && ai != 0u) {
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

  if (bugfixes && ai != 0u && static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) == 3) {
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

  if (!racecraft || ai == 0u || self_ai == 0u) {
    return;
  }

  const u32 core_mgr = REX_LOAD_U32(n09::kAddrCoreMgrPtr);
  const u32 rules = core_mgr != 0u ? REX_LOAD_U32(core_mgr + 0x3Cu) : 0u;
  const bool green_flag = (rules != 0u && REX_LOAD_U32(rules + 0xF0u) == 0u);
  if (!green_flag) {
    return;
  }

  // Phase 2E-1: narrow closing-speed deadzone & courtesy stall so faster cars
  // pick a pass lane before hitting the 7-8m COA_FOLLOW wall.
  if (ctx.r3.s32 == 10 && static_cast<i32>(REX_LOAD_U32(self_ai + 0x64u)) == 3 &&
      REX_LOAD_U32(self_ai + 0x11Cu) == 0u && REX_LOAD_U32(ai + 0x11Cu) == 0u && opp_wp != 0u) {
    const bool deadzone_hit = (rel_z > 8.0f && rel_z < 30.0f && rel_v <= -1.2f);
    bool courtesy_stall_hit = false;
    if (!deadzone_hit && rel_z > 6.0f && rel_z < 22.0f) {
      const u32 ai_db = core_mgr != 0u ? REX_LOAD_U32(core_mgr + 0x60u) : 0u;
      f32 status_diff = 0.05f;
      f32 aggr_cap = 0.75f;
      if (ai_db != 0u) {
        const f32 d_val = n09::LoadF32(base, ai_db + 0xAB4u);
        const f32 a_val = n09::LoadF32(base, ai_db + 0xAB8u);
        if (std::isfinite(d_val) && d_val > 0.0f) status_diff = d_val;
        if (std::isfinite(a_val) && a_val > 0.0f) aggr_cap = a_val;
      }
      if (n09::LoadF32(base, self_ai + 0x48u) >= n09::LoadF32(base, ai + 0x48u) + status_diff &&
          n09::LoadF32(base, ai + 0x20u) <= aggr_cap) {
        const f32 self_spd = n09::GetCarSpeed(base, REX_LOAD_U32(self_ai + 0x1BCu));
        const f32 opp_spd = n09::GetCarSpeed(base, REX_LOAD_U32(ai + 0x1BCu));
        courtesy_stall_hit = (self_spd > opp_spd + 0.35f);
      }
    }
    if (deadzone_hit || courtesy_stall_hit) {
      PPCContext sub_ctx = ctx;
      sub_ctx.r3.u64 = self_ai;
      sub_ctx.r4.u64 = opp_wp;
      sub_821DAB08(sub_ctx, base);
      const f32 self_lat = static_cast<f32>(sub_ctx.f1.f64);
      const f32 wp_left = n09::LoadF32(base, opp_wp + 0x7Cu);
      const f32 wp_right = n09::LoadF32(base, opp_wp + 0x80u);
      const bool clear_l = REX_LOAD_U32(self_ai + 0x27Cu) != 0u;
      const bool clear_r = REX_LOAD_U32(self_ai + 0x280u) != 0u;
      const bool room_l = opp_lat > 3.0f - wp_left;
      const bool room_r = opp_lat < wp_right - 4.0f;

      bool picked = false;
      if (opp_lat > self_lat - 1.0f && room_l && clear_l) {
        ctx.r3.s64 = 3;
        picked = true;
      } else if (opp_lat < self_lat && room_r && clear_r) {
        ctx.r3.s64 = 4;
        picked = true;
      } else if (clear_l && room_l) {
        ctx.r3.s64 = 3;
        picked = true;
      } else if (clear_r && room_r) {
        ctx.r3.s64 = 4;
        picked = true;
      }
      if (picked) {
        if (deadzone_hit) {
          n09::g_deadzone_passes_unlocked.fetch_add(1, std::memory_order_relaxed);
        } else {
          n09::g_courtesy_stalls_fixed.fetch_add(1, std::memory_order_relaxed);
        }
      }
    }
  }

  // Phase 2E-2: wire retail's computed ai+0xE4 Intimidation pressure meter,
  // ai+0x4C Courtesy rating, and ai+0x5C Reputation rating so pressured or
  // courteous AI cars safely yield high (especially to high-Reputation drivers).
  if (static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) == 3 && REX_LOAD_U32(ai + 0x11Cu) == 0u &&
      rel_z > 4.0f && rel_z < 20.0f) {
    const u32 opp_veh = REX_LOAD_U32(ai + 0x10F8u);
    if (opp_veh != 0u && REX_LOAD_U32(opp_veh + 0x3AB4u) == 4u) {
      const f32 opp_composure = n09::LoadF32(base, ai + 0xE4u);
      const f32 opp_courtesy = n09::LoadF32(base, ai + 0x4Cu);
      const f32 self_rep = n09::LoadF32(base, self_ai + 0x5Cu);
      const f32 opp_rep = n09::LoadF32(base, ai + 0x5Cu);
      const f32 composure_thresh =
          (self_rep > 0.78f && (self_rep - opp_rep) > 0.15f) ? 0.80f : 0.72f;
      const i32 opp_line = static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu));
      const bool yield_trigger =
          (opp_composure < composure_thresh) || (opp_courtesy > 0.75f && rel_v <= -1.8f);
      if (yield_trigger && (opp_line == 7 || opp_line == 11) &&
          REX_LOAD_U32(ai + 0x280u) != 0u && static_cast<i32>(REX_LOAD_U32(ai + 0xA4u)) == -1 &&
          n09::LoadF32(base, ai + 0x2A0u) > n09::LoadF32(base, ai + 0xF08u)) {
        PPCContext sub_ctx = ctx;
        sub_ctx.r3.u64 = ai;
        sub_ctx.r4.s64 = 8;
        sub_ctx.r6.s64 = 0;
        sub_ctx.f1.f64 = 0.011;
        sub_821DA550(sub_ctx, base);
        if ((sub_ctx.r3.u32 & 0xFFu) != 0u) {
          n09::g_intimidations_yielded.fetch_add(1, std::memory_order_relaxed);
          if (ctx.r3.s32 == 10 && REX_LOAD_U32(self_ai + 0x27Cu) != 0u) {
            ctx.r3.s64 = 3;
          }
        }
      }
    }
  }
}

// ============================================================================
// Hook 10 (Phase 2A): sub_821DAB08 - Fix Wrong-Waypoint Bug (ai+0xF18 <= 0)
// ============================================================================
REX_HOOK_RAW(sub_821DAB08) {
  if (!n09::AiRacecraftActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DAB08(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const u32 wp = ctx.r4.u32;
  if (ai != 0u && wp != 0u && static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) == 3 &&
      n09::LoadF32(base, ai + 0xF18u) <= 0.0f) {
    PPCContext sub_ctx = ctx;
    sub_ctx.r3.u64 = ai;
    sub_ctx.r4.u64 = REX_LOAD_U32(ai + 0x7Cu);
    sub_ctx.r5.u64 = wp;
    sub_821D9668(sub_ctx, base);
    ctx.f1.u64 = sub_ctx.f1.u64;
    n09::g_dab08_wp_fixed.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  REX_MUSTTAIL return __imp__sub_821DAB08(ctx, base);
}

// ============================================================================
// Hook 11 (Phase 2B): sub_821E3408 - Revive Dead FASTEST_LINE Groove Blender
//                                    & Wire MaxSpeedRatingDifferenceToDraft
// ============================================================================
REX_HOOK_RAW(sub_821E3408) {
  if (!n09::AiRacecraftActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821E3408(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const f32 prev_1ac = ai != 0u ? n09::LoadF32(base, ai + 0x1ACu) : 0.0f;
  const i32 prev_1b0 = ai != 0u ? static_cast<i32>(REX_LOAD_U32(ai + 0x1B0u)) : 0;

  __imp__sub_821E3408(ctx, base);

  if (ai == 0u || static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) != 3 ||
      REX_LOAD_U8(ai + 0x10Cu) == 0u || REX_LOAD_U32(ai + 0x11Cu) != 0u) {
    return;
  }

  // 1. Revive EA's built-in FASTEST_LINE (11) multi-groove proximity blender.
  // Retail bug at loc_821E3AFC reads *(float*)(opp + 0x48) (Status 0..1) cast
  // to int instead of *(int*)(opp + 0x7C) (line_id 7 or 8).
  // Courtesy (ai+0x4C) scales the separation radius between 24m and 34m.
  const f32 self_courtesy = std::clamp(n09::LoadF32(base, ai + 0x4Cu), 0.0f, 1.0f);
  const f32 blend_radius = 24.0f + self_courtesy * 10.0f;
  const f32 blend_radius_sq = blend_radius * blend_radius;
  if (REX_LOAD_U32(ai + 0x7Cu) == 11u) {
    f32 best_dist = blend_radius;
    i32 best_dir = 0;

    for (u32 slot = 0u; slot < 10u; ++slot) {
      const u32 slot_base = ai + slot * 0x80u;
      const u32 opp = REX_LOAD_U32(slot_base + 0x330u);
      if (opp == 0u) continue;
      const f32 dist_sq = n09::LoadF32(base, slot_base + 0x388u);
      if (dist_sq >= blend_radius_sq) continue;
      const f32 dist = std::sqrt(std::max(0.0f, dist_sq));
      if (dist >= best_dist) continue;

      const i32 opp_line = static_cast<i32>(REX_LOAD_U32(opp + 0x7Cu));
      const f32 rel_z = n09::LoadF32(base, slot_base + 0x360u);
      if (opp_line == 7 || opp_line == 6) {
        best_dist = dist;
        best_dir = 2;  // blend toward RIGHT_LINE
      } else if ((opp_line == 8 || opp_line == 9) && rel_z < 6.0f) {
        best_dist = dist;
        best_dir = 1;  // blend toward LEFT_LINE
      }
    }

    if (best_dir == 0) {
      const i32 side_l = static_cast<i32>(REX_LOAD_U32(ai + 0xA0u));
      const i32 side_r = static_cast<i32>(REX_LOAD_U32(ai + 0xA4u));
      if (side_l >= 0 && side_l < 10) {
        const f32 dist_sq = n09::LoadF32(base, ai + static_cast<u32>(side_l) * 0x80u + 0x388u);
        const f32 dist = std::sqrt(std::max(0.0f, dist_sq));
        if (dist < best_dist) {
          best_dist = dist;
          best_dir = 2;
        }
      }
      if (side_r >= 0 && side_r < 10) {
        const f32 dist_sq = n09::LoadF32(base, ai + static_cast<u32>(side_r) * 0x80u + 0x388u);
        const f32 dist = std::sqrt(std::max(0.0f, dist_sq));
        if (dist < best_dist) {
          best_dist = dist;
          best_dir = 1;
        }
      }
    }

    if (best_dir != 0 && best_dist < blend_radius) {
      const f32 target_w = std::clamp(1.0f - best_dist / blend_radius, 0.0f, 1.0f);
      n09::StoreF32(base, ai + 0x1A8u, target_w);
      if (prev_1b0 == 0) {
        n09::StoreF32(base, ai + 0x1ACu, 0.0f);
        REX_STORE_U32(ai + 0x1B0u, static_cast<u32>(best_dir));
      } else {
        f32 next_w = prev_1ac;
        if (target_w > next_w) {
          next_w = std::min(target_w, next_w + 0.01f);
        } else {
          next_w = std::max(target_w, next_w - 0.01f);
        }
        n09::StoreF32(base, ai + 0x1ACu, next_w);
        REX_STORE_U32(ai + 0x1B0u,
                      static_cast<u32>(next_w <= 0.02f ? best_dir : prev_1b0));
      }
      n09::g_groove_blends_active.fetch_add(1, std::memory_order_relaxed);
    } else {
      const f32 next_w = std::max(0.0f, prev_1ac - 0.01f);
      n09::StoreF32(base, ai + 0x1A8u, 0.0f);
      n09::StoreF32(base, ai + 0x1ACu, next_w);
      REX_STORE_U32(ai + 0x1B0u, next_w > 0.0f ? static_cast<u32>(prev_1b0) : 0u);
    }
  }

  // 1b. Fitness (ai+0x40) late-race composure stability on ai+0xE4.
  const f32 race_prog = n09::GetRaceProgress(base, ai);
  if (race_prog > 0.50f) {
    const f32 fitness = std::clamp(n09::LoadF32(base, ai + 0x40u), 0.0f, 1.0f);
    const f32 comp = n09::LoadF32(base, ai + 0xE4u);
    const f32 drift = (fitness - 0.5f) * 0.0015f * (race_prog - 0.5f) * 2.0f;
    n09::StoreF32(base, ai + 0xE4u, std::clamp(comp + drift, 0.50f, 1.00f));
  }

  // 2. Wire unread MaxSpeedRatingDifferenceToDraft (ai_db+0xAC8), enable draft
  //    partner selection on Speedways (TrackType == 0) + SuperSpeedways (1),
  //    expand SuperSpeedway range to 45m, and bias toward higher Reputation (0x5C).
  const u32 track_type = REX_LOAD_U32(n09::kAddrTrackType);
  if ((track_type == 1u || track_type == 0u) && REX_LOAD_U8(ai + 0x13Cu) == 0u) {
    f32 max_diff = 0.05f;
    const u32 core_mgr = REX_LOAD_U32(n09::kAddrCoreMgrPtr);
    if (core_mgr != 0u) {
      const u32 ai_db = REX_LOAD_U32(core_mgr + 0x60u);
      if (ai_db != 0u) {
        const f32 db_val = n09::LoadF32(base, ai_db + 0xAC8u);
        if (db_val > 0.0f && db_val <= 1.0f) {
          max_diff = db_val;
        }
      }
    }

    const f32 max_d2 = (track_type == 1u) ? 2025.0f : 900.0f;
    const f32 self_rating = n09::GetTrackSpeedRating(base, ai, track_type);
    const u32 teammate = REX_LOAD_U32(ai + 0xEE4u);
    const u32 zone_offsets[3] = {0x94u, 0x98u, 0x9Cu};  // FRONT, FL, FR
    i32 best_id = -1;
    bool best_is_teammate = false;
    f32 best_score = max_d2 * 1.20f;

    const i32 cur_partner = static_cast<i32>(REX_LOAD_U32(ai + 0x138u));
    bool cur_partner_valid = false;

    for (u32 z = 0u; z < 3u; ++z) {
      const i32 slot = static_cast<i32>(REX_LOAD_U32(ai + zone_offsets[z]));
      if (slot < 0 || slot >= 10) continue;
      const u32 slot_base = ai + static_cast<u32>(slot) * 0x80u;
      const u32 opp = REX_LOAD_U32(slot_base + 0x330u);
      if (opp == 0u || static_cast<i32>(REX_LOAD_U32(opp + 0x64u)) != 3) continue;
      const i32 opp_id = static_cast<i32>(REX_LOAD_U32(opp + 0x1680u));
      if (opp_id < 0 || opp_id >= static_cast<i32>(n09::kMaxCars)) continue;
      const f32 d2 = n09::LoadF32(base, slot_base + 0x388u);
      if (d2 >= max_d2) continue;
      const f32 opp_rating = n09::GetTrackSpeedRating(base, opp, track_type);
      const bool rating_ok = (opp_rating >= self_rating - max_diff);
      if (opp_id == cur_partner && rating_ok) {
        cur_partner_valid = true;
      }
      if (rating_ok) {
        const f32 opp_rep = std::clamp(n09::LoadF32(base, opp + 0x5Cu), 0.0f, 1.0f);
        const bool is_tm = (teammate != 0u && opp == teammate);
        const f32 score = d2 * (1.15f - 0.30f * opp_rep) * (is_tm ? 0.70f : 1.0f);
        if (score < best_score) {
          best_score = score;
          best_id = opp_id;
          best_is_teammate = is_tm;
        }
      }
    }

    if (track_type == 1u) {
      if (cur_partner != -1 && !cur_partner_valid) {
        REX_STORE_U32(ai + 0x138u, static_cast<u32>(best_id));
        if (best_id != -1) {
          n09::g_draft_partners_set.fetch_add(1, std::memory_order_relaxed);
          if (best_is_teammate) {
            n09::g_teammate_drafts.fetch_add(1, std::memory_order_relaxed);
          }
        }
      }
    } else {
      REX_STORE_U32(ai + 0x138u, static_cast<u32>(best_id));
      if (best_id != -1) {
        n09::g_draft_partners_set.fetch_add(1, std::memory_order_relaxed);
        if (best_is_teammate) {
          n09::g_teammate_drafts.fetch_add(1, std::memory_order_relaxed);
        }
      }
    }
  }
}

// ============================================================================
// Hook 12 (Phase 2C): sub_821E1460 - Expand OP_DRAFT, OP_BATTLE (6s),
//                                    and Dormant Bump-and-Run (OP=0xC)
// ============================================================================
REX_HOOK_RAW(sub_821E1460) {
  const bool bugfixes = n09::AiBugfixesActive();
  const bool racecraft = n09::AiRacecraftActive();
  if (!bugfixes && !racecraft) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821E1460(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const i32 slot_idx = ctx.r4.s32;
  const i32 zone = ctx.r5.s32;

  if (bugfixes && ai != 0u && static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) == 3 &&
      n09::IsGreenFlag(base)) {
    n09::SyncClearFlags(base, ai);
  }

  __imp__sub_821E1460(ctx, base);

  if (!racecraft || ai == 0u || slot_idx < 0 || slot_idx >= 10 ||
      static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) != 3 || REX_LOAD_U32(ai + 0x11Cu) != 0u) {
    return;
  }

  const u32 slot_base = ai + static_cast<u32>(slot_idx) * 0x80u;
  const u32 opp = REX_LOAD_U32(slot_base + 0x330u);
  if (opp == 0u) return;
  const i32 opp_id = static_cast<i32>(REX_LOAD_U32(opp + 0x1680u));
  if (opp_id < 0 || opp_id >= static_cast<i32>(n09::kMaxCars)) return;

  const u32 plan_base = ai + static_cast<u32>(opp_id) * 0x28u + 0x82Cu;
  const i32 cur_op = static_cast<i32>(REX_LOAD_U32(plan_base + 0x20u));
  const u32 track_type = REX_LOAD_U32(n09::kAddrTrackType);

  i32 total_laps = 0;
  const f32 race_prog = n09::GetRaceProgress(base, ai, &total_laps);
  const f32 self_drive = n09::GetLateRaceDrive(base, ai);
  const bool clutch = (total_laps >= 4 && race_prog >= 0.75f && self_drive > 0.72f);

  // 1. Recalibrated OP_BATTLE (0xD) side-by-side threshold by TrackType
  //    (0=Speedway, 1=SuperSpeedway, 2=ShortTrack, 3=RoadCourse) with Fitness
  //    & late-race drive (Status/Fitness/Intimidation) modulation and mid-pack clearance.
  if ((zone == 3 || zone == 4) && cur_op != 13) {
    const i32 front_slot = static_cast<i32>(REX_LOAD_U32(ai + 0x94u));
    const i32 diag_slot =
        static_cast<i32>(REX_LOAD_U32(ai + (zone == 3 ? 0x9Cu : 0x98u)));
    const bool front_clear =
        (front_slot == -1) ||
        (front_slot >= 0 && front_slot < 10 &&
         n09::LoadF32(base, ai + static_cast<u32>(front_slot) * 0x80u + 0x360u) > 12.0f);
    const bool diag_clear =
        (diag_slot == -1) ||
        (diag_slot >= 0 && diag_slot < 10 &&
         n09::LoadF32(base, ai + static_cast<u32>(diag_slot) * 0x80u + 0x360u) > 10.0f);
    if (front_clear && diag_clear) {
      f32 sbs_thresh = 3.5f;
      if (track_type == 1u) sbs_thresh = 2.5f;
      else if (track_type == 3u) sbs_thresh = 4.0f;

      const f32 sbs_timer = n09::LoadF32(base, plan_base + 0x04u);
      if (sbs_timer > sbs_thresh) {
        n09::StoreF32(base, plan_base + 0x04u, sbs_timer * 0.25f);
        f32 eff_self = n09::LoadF32(base, ai + 0x20u);
        f32 eff_opp = n09::LoadF32(base, opp + 0x20u);
        if (race_prog > 0.50f) {
          const f32 self_fit = std::clamp(n09::LoadF32(base, ai + 0x40u), 0.0f, 1.0f);
          const f32 opp_fit = std::clamp(n09::LoadF32(base, opp + 0x40u), 0.0f, 1.0f);
          eff_self *= (0.90f + 0.20f * self_fit);
          eff_opp *= (0.90f + 0.20f * opp_fit);
        }
        if (total_laps >= 4 && race_prog >= 0.75f) {
          if (self_drive > 0.72f) eff_self *= 1.15f;
          if (n09::GetLateRaceDrive(base, opp) > 0.72f) eff_opp *= 1.15f;
        }
        const f32 self_roll = static_cast<f32>(n09::NextLocalRand() % 100u) * eff_self;
        const f32 opp_roll = static_cast<f32>(n09::NextLocalRand() % 100u) * eff_opp;
        if (self_roll > opp_roll) {
          REX_STORE_U32(plan_base + 0x20u, 13u);   // OP_BATTLE
          REX_STORE_U32(slot_base + 0x3A4u, 3u);   // COA_BEAT (+4.0 m/s)
          n09::g_battles_triggered.fetch_add(1, std::memory_order_relaxed);
          if (clutch) {
            n09::g_clutch_moves.fetch_add(1, std::memory_order_relaxed);
          }
        }
      }
    }
    return;
  }

  if (zone != 0) {
    return;
  }

  const f32 rel_x = n09::LoadF32(base, slot_base + 0x358u);
  const f32 rel_z = n09::LoadF32(base, slot_base + 0x360u);
  const f32 rel_v = n09::LoadF32(base, slot_base + 0x36Cu);
  const f32 dist_sq = n09::LoadF32(base, slot_base + 0x388u);
  const f32 self_spd = n09::GetCarSpeed(base, REX_LOAD_U32(ai + 0x1BCu));
  const f32 opp_spd = n09::GetCarSpeed(base, opp);
  const i32 cur_line = static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu));

  // 2. Expand OP_DRAFT (1) on SuperSpeedway (1) & Speedway (0) and peel out
  //    to pass once a closing run builds (late-race drive boosts closing runs).
  if ((track_type == 1u || track_type == 0u) &&
      opp_id == static_cast<i32>(REX_LOAD_U32(ai + 0x138u))) {
    const f32 max_draft_d2 = (track_type == 1u) ? 2025.0f : 900.0f;
    const f32 close_thresh = (track_type == 1u) ? 7.5f : 10.0f;
    const f32 min_draft_spd = (track_type == 1u) ? 73.0f : 67.0f;
    if (dist_sq < max_draft_d2 && rel_v > -3.0f && opp_spd > min_draft_spd &&
        self_spd <= opp_spd + 3.5f) {
      const f32 draft_t = n09::LoadF32(base, plan_base + 0x08u);
      const f32 draft_lim = n09::LoadF32(base, plan_base + 0x0Cu);
      const f32 run_delta =
          (track_type == 1u) ? (clutch ? 0.85f : 1.20f) : (clutch ? 0.70f : 0.90f);
      const f32 run_z =
          (track_type == 1u) ? (clutch ? 14.0f : 12.0f) : (clutch ? 14.0f : 12.5f);
      const bool has_run =
          (draft_lim > 0.0f && draft_t > draft_lim) ||
          (self_spd > opp_spd + run_delta && rel_z < run_z && rel_z > 5.0f);
      if (!has_run) {
        if (cur_op != 3 && cur_op != 4 && cur_op != 11 && cur_op != 12) {
          REX_STORE_U32(plan_base + 0x20u, 1u);   // OP_DRAFT
          REX_STORE_U32(slot_base + 0x39Cu, 1u);  // COL_DRAFT
          if (rel_z > close_thresh) {
            REX_STORE_U32(slot_base + 0x3A4u, 2u);  // COA_ADVANCE
          } else {
            REX_STORE_U32(slot_base + 0x3A4u, 1u);  // COA_FOLLOW
            n09::StoreF32(base, slot_base + 0x394u, n09::LoadF32(base, ai + 0x08u));
          }
        }
      } else {
        const bool clear_l = REX_LOAD_U32(ai + 0x27Cu) != 0u &&
                             static_cast<i32>(REX_LOAD_U32(ai + 0xA0u)) == -1;
        const bool clear_r = REX_LOAD_U32(ai + 0x280u) != 0u &&
                             static_cast<i32>(REX_LOAD_U32(ai + 0xA4u)) == -1;
        i32 pass_op = 0;
        if ((cur_line == 7 || cur_line == 6) && clear_r) {
          pass_op = 4;  // OP_PASS_OUTSIDE
        } else if (clear_l) {
          pass_op = 3;  // OP_PASS_INSIDE
        } else if (clear_r) {
          pass_op = 4;  // OP_PASS_OUTSIDE
        }
        if (pass_op != 0) {
          REX_STORE_U32(plan_base + 0x20u, static_cast<u32>(pass_op));
          n09::StoreF32(base, plan_base + 0x08u, 0.0f);
          REX_STORE_U32(slot_base + 0x39Cu, pass_op == 4 ? 4u : 5u);
          REX_STORE_U32(slot_base + 0x3A4u, 2u);  // COA_ADVANCE
          n09::g_draft_runs_launched.fetch_add(1, std::memory_order_relaxed);
          if (clutch) {
            n09::g_clutch_moves.fetch_add(1, std::memory_order_relaxed);
          }
        }
      }
    }
  }

  // 3. Wire dormant bump-and-run (OP=0xC -> retail sub_821DA800 / opp+0xF48)
  //    for low-Courtesy, high-Aggression AI on ShortTrack (2) or Speedway (0),
  //    never punting own teammate (ai+0xEE4).
  const u32 teammate = REX_LOAD_U32(ai + 0xEE4u);
  const bool bump_op_ok = (cur_op == 11) || (track_type == 2u && cur_op == 10);
  if ((track_type == 2u || track_type == 0u) && bump_op_ok && opp != teammate) {
    const u32 opp_veh = REX_LOAD_U32(opp + 0x10F8u);
    if (opp_veh != 0u && REX_LOAD_U32(opp_veh + 0x3AB4u) == 4u) {
      const f32 self_aggr = n09::LoadF32(base, ai + 0x20u);
      const f32 self_courtesy = n09::LoadF32(base, ai + 0x4Cu);
      const f32 sim_time = n09::LoadF32(base, ai + 0x2A0u);
      const f32 last_bump = n09::LoadF32(base, opp + 0xF48u);
      if (self_aggr > 0.80f && self_courtesy < 0.55f && rel_z > 4.5f && rel_z < 6.5f &&
          std::fabs(rel_x) < 1.2f && self_spd > opp_spd + 0.5f &&
          (cur_line == 7 || cur_line == 11) && sim_time > last_bump + 15.0f) {
        REX_STORE_U32(plan_base + 0x20u, 0xCu);
        n09::g_bump_and_runs.fetch_add(1, std::memory_order_relaxed);
      }
    }
  }

  // 4. Trigger dormant OP_FALLBACK (0xE) when boxed in on Speedway/SuperSpeedway
  //    so retail backs off to 20m and auto-transitions to OP_CHARGE (0xC).
  if ((track_type == 0u || track_type == 1u) && n09::IsGreenFlag(base) &&
      (cur_op == 10 || cur_op == 11) && rel_z > 4.5f && rel_z < 8.5f &&
      REX_LOAD_U32(ai + 0x27Cu) == 0u && REX_LOAD_U32(ai + 0x280u) == 0u &&
      n09::LoadF32(base, plan_base + 0x00u) > 4.0f && self_spd > 55.0f) {
    REX_STORE_U32(plan_base + 0x20u, 0xEu);
    n09::g_fallback_runs.fetch_add(1, std::memory_order_relaxed);
  }
}

// ============================================================================
// Hook 13 (Phase 2D): sub_821CF5A8 - Fix Backwards +5% Dirty-Air Cheat
// ============================================================================
REX_HOOK_RAW(sub_821CF5A8) {
  if (!n09::AiRacecraftActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821CF5A8(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai == 0u) {
    return;
  }

  const u32 track_type = REX_LOAD_U32(n09::kAddrTrackType);
  if (track_type == 1u || !n09::IsGreenFlag(base)) {
    n09::StoreF32(base, ai + 0xF7Cu, 1.0f);
    return;
  }

  const f32 wake = std::clamp(static_cast<f32>(ctx.f1.f64), 0.0f, 1.0f);
  const f32 penalty = std::min(wake * wake * 0.018f, 0.018f);
  n09::StoreF32(base, ai + 0xF7Cu, 1.0f - penalty);
  if (penalty > 0.0005f) {
    n09::g_aero_tight_ticks.fetch_add(1, std::memory_order_relaxed);
  }
}

// ============================================================================
// Hook 14 (Phase 2F): sub_82338B18 - AI Slipstream Parity w/ Player Draft
// ============================================================================
REX_HOOK_RAW(sub_82338B18) {
  if (!n09::AiRacecraftActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82338B18(ctx, base);
  }

  const u32 veh = ctx.r3.u32;
  if (veh != 0u && REX_LOAD_U32(veh + 0x3AB4u) == 4u && n09::IsGreenFlag(base)) {
    const u32 draft_mgr = REX_LOAD_U32(n09::kAddrDraftMgrPtr);
    if (draft_mgr != 0u) {
      const f32 wx = n09::LoadF32(base, veh + 17544u);
      const f32 wy = n09::LoadF32(base, veh + 17548u);
      const f32 wz = n09::LoadF32(base, veh + 17552u);
      if (std::fabs(wx) + std::fabs(wy) + std::fabs(wz) > 1e-4f) {
        PPCContext sub_ctx = ctx;
        sub_ctx.r3.u64 = draft_mgr;
        sub_ctx.r4.s64 = 3;
        sub_821B0B00(sub_ctx, base);
        const f32 raw_mult = static_cast<f32>(sub_ctx.f1.f64);
        if (std::isfinite(raw_mult)) {
          const f32 mult = std::clamp(raw_mult, 0.5f, 2.0f);
          if (std::fabs(mult - 1.0f) > 0.001f) {
            n09::GuestFloatGuard gx(base, veh + 17544u, wx * mult);
            n09::GuestFloatGuard gy(base, veh + 17548u, wy * mult);
            n09::GuestFloatGuard gz(base, veh + 17552u, wz * mult);
            __imp__sub_82338B18(ctx, base);
            n09::g_slipstream_synced.fetch_add(1, std::memory_order_relaxed);
            return;
          }
        }
      }
    }
  }

  REX_MUSTTAIL return __imp__sub_82338B18(ctx, base);
}

// ============================================================================
// Hook 15 (Phase 3A & 5A): sub_821DC0E8 - Eliminate Throttle+Brake Drag,
//   Arm Decel Lookahead Fix & Clear Stale Apex Coast-Band Brake
// ============================================================================
REX_HOOK_RAW(sub_821DC0E8) {
  if (!n09::AiControlsActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DC0E8(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const f32 pre_brake = (ai != 0u) ? n09::LoadF32(base, ai + 0x240u) : 0.0f;
  const u32 self_car = (ai != 0u) ? REX_LOAD_U32(ai + 0x1BCu) : 0u;
  const i32 mode = (ai != 0u) ? static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) : -1;
  const bool racing_lookahead =
      (ai != 0u && mode == 3 && REX_LOAD_U32(ai + 0x11Cu) == 0u && self_car != 0u &&
       REX_LOAD_U32(self_car + 0x16B8u) == 0u && n09::IsGreenFlag(base));

  {
    n09::BoolScopeGuard guard(&n09::g_dc0e8_racing_lookahead, racing_lookahead);
    __imp__sub_821DC0E8(ctx, base);
  }

  if (ai != 0u && mode == 3) {
    // Phase 5A Bug 1B: coast-band (-1.0 <= sim_spd - corner_spd < 0.9) writes
    // retail coast throttle without clearing previous tick's brake.
    if (REX_LOAD_U32(ai + 0x11Cu) == 0u && pre_brake > 0.05f &&
        n09::LoadF32(base, ai + 0x240u) == pre_brake && self_car != 0u) {
      const u32 self_veh = REX_LOAD_U32(self_car + 0x10F8u);
      if (self_veh != 0u) {
        PPCContext sub_ctx = ctx;
        sub_ctx.r3.u64 = self_veh;
        sub_823393C0(sub_ctx, base);
        const f32 coast = static_cast<f32>(sub_ctx.f1.f64);
        if (std::fabs(n09::LoadF32(base, ai + 0x238u) - coast) < 1e-4f) {
          n09::StoreF32(base, ai + 0x240u, std::max(0.0f, pre_brake - 0.15f));
          n09::g_coast_brake_cleared.fetch_add(1, std::memory_order_relaxed);
        }
      }
    }

    const f32 brake = n09::LoadF32(base, ai + 0x240u);
    const f32 throttle = n09::LoadF32(base, ai + 0x238u);
    if (brake > 0.05f && throttle > 0.0f) {
      const f32 max_t = std::max(0.0f, 1.0f - brake * 4.0f);
      if (throttle > max_t) {
        n09::StoreF32(base, ai + 0x238u, max_t);
        n09::g_brake_drag_fixed.fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
}

// ============================================================================
// Hook 16 (Phase 3B, 3D, 5A & 5C): sub_821D3790 - Pit/Caution Spacing,
//   Steering Throttle-Cut Fix, Smooth Cliffs & Per-Wheel Bump-Grip Restore
// ============================================================================
REX_HOOK_RAW(sub_821D3790) {
  const bool controls = n09::AiControlsActive();
  const bool bugfixes = n09::AiBugfixesActive();
  if (!controls && !bugfixes) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D3790(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai == 0u) {
    REX_MUSTTAIL return __imp__sub_821D3790(ctx, base);
  }

  const i32 mode = static_cast<i32>(REX_LOAD_U32(ai + 0x64u));
  const u32 self_car = REX_LOAD_U32(ai + 0x1BCu);
  const u32 self_veh = self_car != 0u ? REX_LOAD_U32(self_car + 0x10F8u) : 0u;
  const f32 pre_f3c = n09::LoadF32(base, ai + 0xF3Cu);

  // Phase 3D: read-only forward hazard spacing in pit-exit (8) or active
  // yellow caution (rules+0xF0 in 1..4) ONLY — NEVER during rolling starts (7)
  // or restart formation (5/6), and NEVER call sub_821CFDF0 (which wipes slots).
  if (controls) {
    const u32 core_mgr_3d = REX_LOAD_U32(n09::kAddrCoreMgrPtr);
    const u32 rules_3d = core_mgr_3d != 0u ? REX_LOAD_U32(core_mgr_3d + 0x3Cu) : 0u;
    const u32 flag_3d = rules_3d != 0u ? REX_LOAD_U32(rules_3d + 0xF0u) : 0u;
    const bool in_active_caution_3d =
        (mode == 12 || mode == 13 || mode == 14) && flag_3d >= 1u && flag_3d <= 4u;
    if ((mode == 8 || in_active_caution_3d) && self_car != 0u && self_veh != 0u &&
        REX_LOAD_U32(self_car + 0x16B8u) == 0u) {
      const u32 mgr = REX_LOAD_U32(n09::kAddrRaceMgrPtr);
      const u32 wp0 = REX_LOAD_U32(ai + 0x2D8u);
      if (mgr != 0u && wp0 != 0u) {
        f32 fx = n09::LoadF32(base, wp0 + 0x3Cu);
        f32 fz = n09::LoadF32(base, wp0 + 0x44u);
        const f32 flen = std::hypot(fx, fz);
        if (flen > 1e-4f) {
          fx /= flen;
          fz /= flen;
          const f32 rx = fz;
          const f32 rz = -fx;
          const f32 sx = n09::LoadF32(base, self_veh + 0x3E58u);
          const f32 sz = n09::LoadF32(base, self_veh + 0x3E60u);
          const f32 self_spd = n09::GetCarSpeed(base, self_car);
          const u32 self_pit = REX_LOAD_U32(ai + 0x11Cu);
          const u32 race_cnt =
              std::min<u32>(REX_LOAD_U32(mgr + n09::kMgrRaceCountOffset), n09::kMaxCars);

          for (u32 i = 0u; i < race_cnt; ++i) {
            const u32 opp = REX_LOAD_U32(mgr + n09::kMgrCarArrayOffset + i * 4u);
            if (opp == 0u || opp == self_car) continue;
            if (REX_LOAD_U32(opp + 0x64u) == 1u || REX_LOAD_U32(opp + 0x68u) == 6u) {
              continue;
            }
            if (REX_LOAD_U32(opp + 0x11Cu) != self_pit) continue;
            const u32 opp_veh = REX_LOAD_U32(opp + 0x10F8u);
            if (opp_veh == 0u) continue;
            const f32 dx = n09::LoadF32(base, opp_veh + 0x3E58u) - sx;
            const f32 dz = n09::LoadF32(base, opp_veh + 0x3E60u) - sz;
            const f32 fwd = dx * fx + dz * fz;
            const f32 lat = std::fabs(dx * rx + dz * rz);
            if (fwd > 2.0f && fwd < 18.0f && lat < 1.75f) {
              const f32 opp_spd = n09::GetCarSpeed(base, opp);
              // Only intervene for genuinely stopped/wrecked/crawling obstacles
              // under caution, never normal high-speed caution deceleration or pacing.
              const bool hazard_ahead =
                  (mode == 8) ? (opp_spd < self_spd - 6.0f || opp_spd < 12.0f)
                              : (opp_spd < 12.0f && fwd < 16.0f);
              if (hazard_ahead) {
                const f32 safe_spd = std::max(0.0f, opp_spd + (fwd - 6.0f) * 0.5f);
                if (safe_spd < n09::LoadF32(base, ai + 0x2B8u)) {
                  n09::StoreF32(base, ai + 0x2B8u, safe_spd);
                  n09::g_caution_pit_avoids.fetch_add(1, std::memory_order_relaxed);
                }
              }
            }
          }
        }
      }
    }
  }

  const f32 in_brake = n09::LoadF32(base, ai + 0x240u);
  const f32 cur_spd = n09::LoadF32(base, ai + 0x254u);
  const f32 soft_cap = n09::LoadF32(base, ai + 0x80u);

  // Phase 5A: attenuate unconditional steering-angle throttle cut (-1.5%..-35%)
  // when rear grip is high, preserving actual steering ai+0x22C and retail TC.
  {
    n09::GuestFloatGuard steer_guard;
    if (controls && mode == 3 && REX_LOAD_U8(ai + 0x10Cu) != 0u &&
        REX_LOAD_U32(ai + 0x11Cu) == 0u && n09::IsGreenFlag(base) && in_brake == 0.0f &&
        self_veh != 0u && cur_spd > 20.0f &&
        n09::LoadF32(base, self_veh + 0x41B4u) >= 0.85f &&
        n09::LoadF32(base, self_veh + 0x42CCu) >= 0.85f) {
      const f32 steer = n09::LoadF32(base, ai + 0x22Cu);
      if (std::fabs(steer) > 0.03f) {
        const u32 tt = REX_LOAD_U32(n09::kAddrTrackType);
        const f32 scale = (tt == 1u) ? 0.0f : (tt == 0u ? 0.25f : 0.40f);
        steer_guard.Engage(base, ai + 0x22Cu, steer * scale);
        n09::g_steer_thr_cut_fixed.fetch_add(1, std::memory_order_relaxed);
      }
    }
    __imp__sub_821D3790(ctx, base);
  }

  // Phase 5C: restore per-wheel pre-bump grip individually when ai+0xF3C expires,
  // avoiding retail's LF->RF / LR->RR right-side tire healing bug.
  if (bugfixes && self_car != 0u && self_veh != 0u && pre_f3c >= 0.0f &&
      n09::LoadF32(base, ai + 0xF3Cu) < 0.0f) {
    const i32 cid = static_cast<i32>(REX_LOAD_U32(self_car + 0x1680u));
    if (cid >= 0 && cid < static_cast<i32>(n09::kMaxCars) && n09::g_bump_grip[cid].active) {
      for (u32 w = 0u; w < 4u; ++w) {
        if ((n09::g_bump_grip[cid].mask & (1u << w)) != 0u) {
          n09::StoreF32(base, self_veh + 0x3FD0u + w * 0x118u, n09::g_bump_grip[cid].grip[w]);
        }
      }
      n09::g_bump_grip[cid].active = false;
      n09::g_bump_grip[cid].mask = 0u;
      n09::g_bump_grips_fixed.fetch_add(1, std::memory_order_relaxed);
    }
  }

  // Phase 3B: smooth overspeed & ai+0x80 soft-cap cliffs during green-flag
  // racing while leaving retail rear-grip TC and front-lock ABS untouched.
  if (controls && mode == 3 && self_veh != 0u && in_brake == 0.0f) {
    const bool tc_inactive = n09::LoadF32(base, self_veh + 0x41B4u) >= 0.75f &&
                             n09::LoadF32(base, self_veh + 0x42CCu) >= 0.75f;
    const bool abs_inactive = n09::LoadF32(base, self_veh + 0x3F84u) >= 0.75f &&
                              n09::LoadF32(base, self_veh + 0x409Cu) >= 0.75f;
    if (tc_inactive && abs_inactive) {
      const f32 eff_target =
          std::min(n09::LoadF32(base, ai + 0x2B8u), n09::LoadF32(base, ai + 0x84u));
      const f32 excess = cur_spd - eff_target;
      const f32 soft_over = cur_spd - soft_cap;
      const bool case1 = (excess > 0.0f && excess < 2.5f);
      const bool case2 = (!case1 && soft_over > 0.0f && soft_over < 3.0f && excess <= 0.0f);
      if (case1 || case2) {
        PPCContext sub_ctx = ctx;
        sub_ctx.r3.u64 = self_veh;
        sub_823393F0(sub_ctx, base);
        const f32 cruise = static_cast<f32>(sub_ctx.f1.f64);

        sub_ctx = ctx;
        sub_ctx.r3.u64 = self_veh;
        sub_823393C0(sub_ctx, base);
        const f32 coast = static_cast<f32>(sub_ctx.f1.f64);

        f32 new_thr = 0.0f;
        f32 new_brk = 0.0f;
        if (case1) {
          const f32 t = std::clamp(excess / 2.2f, 0.0f, 1.0f);
          new_thr = cruise + (coast - cruise) * t;
          new_brk = (excess > 1.8f) ? std::min(0.15f, (excess - 1.8f) * 0.04f) : 0.0f;
        } else {
          const f32 t = std::clamp(soft_over / 3.0f, 0.0f, 1.0f);
          new_thr = cruise + (0.15f - cruise) * t;
          new_brk = (soft_over > 2.0f) ? 0.025f * (soft_over - 2.0f) : 0.0f;
        }

        const f32 thr_ceil = n09::LoadF32(base, ai + 0x134u);
        if (new_thr > thr_ceil) new_thr = thr_ceil;
        new_thr -= std::fabs(n09::LoadF32(base, n09::kAddrGlobalThrSub));
        if (new_thr < 0.0f) new_thr = 0.0f;
        n09::StoreF32(base, ai + 0x238u, new_thr);
        n09::StoreF32(base, ai + 0x240u, new_brk);
        n09::g_throttle_cliffs_smoothed.fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
}

// ============================================================================
// Hook 17 (Phase 3C): sub_821D4D10 - Fix >100m Caution Catch-Up Pack Split
// ============================================================================
REX_HOOK_RAW(sub_821D4D10) {
  if (!n09::AiControlsActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D4D10(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const i32 car_ahead_id = ctx.r4.s32;

  __imp__sub_821D4D10(ctx, base);

  if (ai == 0u || car_ahead_id < 0) {
    return;
  }
  const i32 mode = static_cast<i32>(REX_LOAD_U32(ai + 0x64u));
  if (mode != 12 && mode != 13 && mode != 14) {
    return;
  }
  const u32 self_car = REX_LOAD_U32(ai + 0x1BCu);
  if (self_car == 0u || REX_LOAD_U32(self_car + 0x16B8u) != 0u) {
    return;  // Exclude pace car
  }
  const u32 core_mgr = REX_LOAD_U32(n09::kAddrCoreMgrPtr);
  const u32 rules = core_mgr != 0u ? REX_LOAD_U32(core_mgr + 0x3Cu) : 0u;
  const u32 flag_state = rules != 0u ? REX_LOAD_U32(rules + 0xF0u) : 0u;
  // Active yellow caution ONLY — never during rolling starts (7) or restarts (5/6).
  if (flag_state < 1u || flag_state > 4u) {
    return;
  }
  const f32 pace_spd = rules != 0u ? n09::LoadF32(base, rules + 0x3Cu) : 0.0f;
  const f32 ret_spd = static_cast<f32>(ctx.f1.f64);
  if (pace_spd <= 10.0f || ret_spd > pace_spd * 0.92f) {
    return;
  }
  const u32 race_mgr = REX_LOAD_U32(n09::kAddrRaceMgrPtr);
  if (race_mgr == 0u) {
    return;
  }

  PPCContext sub_ctx = ctx;
  sub_ctx.r3.u64 = race_mgr;
  sub_ctx.r4.s64 = car_ahead_id;
  sub_82235278(sub_ctx, base);
  const u32 car_ahead = sub_ctx.r3.u32;
  if (car_ahead == 0u) {
    return;
  }

  sub_ctx = ctx;
  sub_ctx.r3.u64 = ai;
  sub_ctx.r4.u64 = car_ahead;
  sub_821CFB30(sub_ctx, base);
  const f32 gap = static_cast<f32>(sub_ctx.f1.f64);
  if (gap <= 100.0f) {
    return;
  }

  // Read-only 25m clearance scan across race_mgr (OpponentSlot is stale in modes 12..14).
  const u32 self_veh = REX_LOAD_U32(self_car + 0x10F8u);
  if (self_veh != 0u) {
    const f32 sx = n09::LoadF32(base, self_veh + 0x3E58u);
    const f32 sz = n09::LoadF32(base, self_veh + 0x3E60u);
    const u32 race_cnt =
        std::min<u32>(REX_LOAD_U32(race_mgr + n09::kMgrRaceCountOffset), n09::kMaxCars);
    for (u32 i = 0u; i < race_cnt; ++i) {
      const u32 other = REX_LOAD_U32(race_mgr + n09::kMgrCarArrayOffset + i * 4u);
      if (other == 0u || other == self_car) continue;
      if (REX_LOAD_U32(other + 0x64u) == 1u || REX_LOAD_U32(other + 0x68u) == 6u) {
        continue;
      }
      const u32 oveh = REX_LOAD_U32(other + 0x10F8u);
      if (oveh == 0u) continue;
      const f32 dx = n09::LoadF32(base, oveh + 0x3E58u) - sx;
      const f32 dz = n09::LoadF32(base, oveh + 0x3E60u) - sz;
      if (dx * dx + dz * dz < 625.0f) {
        return;  // Car within 25m; don't rush catch-up
      }
    }
  }

  const f32 catchup_spd = std::min(pace_spd * 1.35f, n09::LoadF32(base, ai + 0x84u));
  if (catchup_spd > ret_spd) {
    ctx.f1.f64 = static_cast<f64>(catchup_spd);
    if (n09::LoadF32(base, ai + 0x2B8u) <= pace_spd * 0.92f) {
      n09::StoreF32(base, ai + 0x2B8u, catchup_spd);
    }
    n09::g_caution_catchups_fixed.fetch_add(1, std::memory_order_relaxed);
  }
}

// ============================================================================
// Hook 18 (Phase 3E-1): sub_821D27E8 - Spin Detection Under Active Caution
//   (Self-contained per-car check; NEVER mutates shared global rules+0xF0)
// ============================================================================
REX_HOOK_RAW(sub_821D27E8) {
  if (!n09::AiControlsActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D27E8(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const u32 core_mgr = REX_LOAD_U32(n09::kAddrCoreMgrPtr);
  const u32 rules = core_mgr != 0u ? REX_LOAD_U32(core_mgr + 0x3Cu) : 0u;
  const u32 flag_state = rules != 0u ? REX_LOAD_U32(rules + 0xF0u) : 0u;

  if (flag_state == 0u) {
    REX_MUSTTAIL return __imp__sub_821D27E8(ctx, base);
  }

  // Only run self-contained per-car spin check during active yellow caution
  // (1..4) — never mutate rules+0xF0 and never touch rolling starts (7).
  if (ai != 0u && flag_state >= 1u && flag_state <= 4u &&
      REX_LOAD_U32(ai + 0x11Cu) == 0u) {
    const i32 mode = static_cast<i32>(REX_LOAD_U32(ai + 0x64u));
    if (mode != 12 && mode != 13 && mode != 14) {
      return;
    }
    const i32 line_id = static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu));
    if (line_id <= 4) {
      return;  // Already in recovery
    }
    const u32 self_car = REX_LOAD_U32(ai + 0x1BCu);
    if (self_car == 0u || REX_LOAD_U32(self_car + 0x16B8u) != 0u) {
      return;  // Exclude pace car
    }
    const u32 self_veh = REX_LOAD_U32(self_car + 0x10F8u);
    if (self_veh == 0u) {
      return;
    }

    const f32 vx = n09::LoadF32(base, self_veh + 0x3AA4u);
    const f32 vz = n09::LoadF32(base, self_veh + 0x3AACu);
    const f32 spd = std::hypot(vx, vz);
    i32 spin_cnt = static_cast<i32>(REX_LOAD_U32(ai + 0x28Cu));

    if (spd > 2.0f) {
      const f32 yaw = n09::LoadF32(base, self_veh + 0x3E68u);
      f32 diff = std::atan2(-vx, -vz) - yaw;
      constexpr f32 kPi = 3.14159265358979323846f;
      if (diff > kPi) diff -= 2.0f * kPi;
      else if (diff < -kPi) diff += 2.0f * kPi;
      if (std::fabs(diff) > 0.55f) {
        spin_cnt += 5;
      } else if (spin_cnt > 0) {
        spin_cnt -= 1;
      }
    } else if (spin_cnt > 0) {
      spin_cnt -= 1;
    }

    REX_STORE_U32(ai + 0x28Cu, static_cast<u32>(spin_cnt));
    const i32 spin_thresh = static_cast<i32>(REX_LOAD_U32(ai + 0x124u));
    if (spin_thresh > 0 && spin_cnt > spin_thresh) {
      REX_STORE_U32(ai + 0x28Cu, 0u);
      n09::StoreF32(base, ai + 0xF18u, 0.0f);
      REX_STORE_U32(ai + 0x1D4u, 0u);
      REX_STORE_U32(ai + 0x7Cu, 0u);
      n09::g_caution_spins_detected.fetch_add(1, std::memory_order_relaxed);
    }
    return;
  }

  REX_MUSTTAIL return __imp__sub_821D27E8(ctx, base);
}

// ============================================================================
// Hook 19 (Phase 3E-2): sub_821DBDB8 - Traffic-Safe Spin Rejoin Throttle Hold
// ============================================================================
REX_HOOK_RAW(sub_821DBDB8) {
  if (!n09::AiControlsActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DBDB8(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  __imp__sub_821DBDB8(ctx, base);

  if (ai == 0u || n09::LoadF32(base, ai + 0x238u) <= 0.1f) {
    return;
  }
  const u32 self_car = REX_LOAD_U32(ai + 0x1BCu);
  const u32 self_veh = self_car != 0u ? REX_LOAD_U32(self_car + 0x10F8u) : 0u;
  const u32 mgr = REX_LOAD_U32(n09::kAddrRaceMgrPtr);
  if (self_veh == 0u || mgr == 0u) {
    return;
  }

  const f32 sx = n09::LoadF32(base, self_veh + 0x3E58u);
  const f32 sz = n09::LoadF32(base, self_veh + 0x3E60u);
  const u32 race_cnt = std::min<u32>(REX_LOAD_U32(mgr + n09::kMgrRaceCountOffset), n09::kMaxCars);

  for (u32 i = 0u; i < race_cnt; ++i) {
    const u32 other_car = REX_LOAD_U32(mgr + n09::kMgrCarArrayOffset + i * 4u);
    if (other_car == 0u || other_car == self_car) continue;
    if (REX_LOAD_U32(other_car + 0x64u) == 1u || REX_LOAD_U32(other_car + 0x68u) == 6u) {
      continue;
    }
    const u32 oveh = REX_LOAD_U32(other_car + 0x10F8u);
    if (oveh == 0u) continue;
    const f32 ovx = n09::LoadF32(base, oveh + 0x3AA4u);
    const f32 ovz = n09::LoadF32(base, oveh + 0x3AACu);
    const f32 ospd = std::hypot(ovx, ovz);
    if (ospd < 18.0f) continue;

    const f32 dx = sx - n09::LoadF32(base, oveh + 0x3E58u);
    const f32 dz = sz - n09::LoadF32(base, oveh + 0x3E60u);
    const f32 d2 = dx * dx + dz * dz;
    if (d2 > 2025.0f || d2 < 4.0f) continue;

    const f32 vx_dir = ovx / ospd;
    const f32 vz_dir = ovz / ospd;
    const f32 along = dx * vx_dir + dz * vz_dir;
    const f32 perp = std::fabs(dx * (-vz_dir) + dz * vx_dir);
    const f32 ttc = along / ospd;
    if (along > 0.0f && ttc < 2.2f && perp < 6.5f) {
      n09::StoreF32(base, ai + 0x238u, 0.0f);
      n09::StoreF32(base, ai + 0x240u, 1.0f);
      n09::g_unsafe_rejoins_held.fetch_add(1, std::memory_order_relaxed);
      break;
    }
  }
}

// ============================================================================
// Hook 20 (Phase 4A): sub_82231B78 - Anti-Rubber-Banding AI SpeedComp Mult
// ============================================================================
REX_HOOK_RAW(sub_82231B78) {
  const auto preset = static_cast<n09::AiPreset>(n09::g_ai_preset.load(std::memory_order_relaxed));
  const auto rb =
      static_cast<n09::AiRubberBandingMode>(n09::g_ai_rubber_banding.load(std::memory_order_relaxed));
  if (preset == n09::AiPreset::kStock || rb == n09::AiRubberBandingMode::kStock) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82231B78(ctx, base);
  }

  const u32 car = ctx.r4.u32;
  if (rb == n09::AiRubberBandingMode::kOff) {
    if (car != 0u) {
      n09::StoreF32(base, car + 0xF88u, 1.0f);
      n09::g_rubber_band_blocked.fetch_add(1, std::memory_order_relaxed);
    }
    return;
  }

  // Mild mode: damp retail slingshot by 0.35x and clamp to +-2.5%.
  __imp__sub_82231B78(ctx, base);
  if (car != 0u) {
    const f32 raw = n09::LoadF32(base, car + 0xF88u);
    if (std::isfinite(raw)) {
      const f32 damped = 1.0f + std::clamp((raw - 1.0f) * 0.35f, -0.025f, 0.025f);
      n09::StoreF32(base, car + 0xF88u, damped);
      n09::g_rubber_band_damped.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

// ============================================================================
// Hook 21 (Phase 4A): sub_8223B740 - Anti-Rubber-Banding Player SpeedComp Assist
// ============================================================================
REX_HOOK_RAW(sub_8223B740) {
  const auto preset = static_cast<n09::AiPreset>(n09::g_ai_preset.load(std::memory_order_relaxed));
  const auto rb =
      static_cast<n09::AiRubberBandingMode>(n09::g_ai_rubber_banding.load(std::memory_order_relaxed));
  if (preset == n09::AiPreset::kStock || rb == n09::AiRubberBandingMode::kStock) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8223B740(ctx, base);
  }

  if (rb == n09::AiRubberBandingMode::kOff) {
    ctx.f1.f64 = 0.0;
  } else {
    ctx.f1.f64 *= 0.35;
  }
  REX_MUSTTAIL return __imp__sub_8223B740(ctx, base);
}

// ============================================================================
// Hook 22 (Phase 4B): sub_82362220 - Fair AI Tire Wear Falloff
// ============================================================================
REX_HOOK_RAW(sub_82362220) {
  if (!n09::AiFairPhysicsActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82362220(ctx, base);
  }

  const u32 veh = ctx.r3.u32;
  if (veh == 0u || REX_LOAD_U32(veh + 0x3AB4u) != 4u) {
    REX_MUSTTAIL return __imp__sub_82362220(ctx, base);
  }

  const bool sim = n09::IsAiSimulationPreset();
  const f32 rate_mult = sim ? 3.0f : 2.0f;
  const f32 wear_floor = sim ? 0.45f : 0.55f;

  f32 pre_wear[4]{};
  f32 tmp_in[4]{};
  bool valid[4]{};
  for (u32 w = 0u; w < 4u; ++w) {
    const u32 wear_addr = veh + 16356u + w * 280u;
    const f32 pw = n09::LoadF32(base, wear_addr);
    if (std::isfinite(pw) && pw > 0.0f && pw <= 1.05f) {
      valid[w] = true;
      pre_wear[w] = pw;
      if (pw < 0.70f) {
        // Lift temporarily above retail's 0.6875f floor so the retail call
        // computes a true single-tick delta instead of snapping wear back up.
        tmp_in[w] = 0.80f;
        n09::StoreF32(base, wear_addr, 0.80f);
      } else {
        tmp_in[w] = pw;
      }
    }
  }

  __imp__sub_82362220(ctx, base);

  bool wore = false;
  for (u32 w = 0u; w < 4u; ++w) {
    if (!valid[w]) continue;
    const u32 wear_addr = veh + 16356u + w * 280u;
    const u32 grip_addr = veh + 16336u + w * 280u;
    const f32 post_tmp = n09::LoadF32(base, wear_addr);
    const f32 retail_delta = std::max(0.0f, tmp_in[w] - post_tmp);
    if (retail_delta > 0.0f) {
      wore = true;
    }
    const f32 new_wear = std::clamp(pre_wear[w] - retail_delta * rate_mult, wear_floor, pre_wear[w]);
    n09::StoreF32(base, wear_addr, new_wear);
    if (post_tmp > 0.01f && std::fabs(new_wear - post_tmp) > 1e-6f) {
      const f32 grip = n09::LoadF32(base, grip_addr);
      n09::StoreF32(base, grip_addr, grip * (new_wear / post_tmp));
    }
  }
  if (wore) {
    n09::g_tire_wear_ticks.fetch_add(1, std::memory_order_relaxed);
  }
}

// ============================================================================
// Hook 23 (Phase 4C): sub_82359F40 - Balanced High-Difficulty AI Physics Scaling
// ============================================================================
REX_HOOK_RAW(sub_82359F40) {
  if (!n09::AiFairPhysicsActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82359F40(ctx, base);
  }

  const f32 raw_mult = static_cast<f32>(ctx.f1.f64);
  if (std::isfinite(raw_mult) && raw_mult > 1.0f) {
    const f32 excess = raw_mult - 1.0f;
    const f32 capped = n09::IsAiSimulationPreset()
                           ? (1.0f + std::min(excess * 0.35f, 0.03f))
                           : (1.0f + std::min(excess * 0.70f, 0.08f));
    if (capped < raw_mult - 1e-5f) {
      ctx.f1.f64 = static_cast<f64>(capped);
      n09::g_fair_physics_scaled.fetch_add(1, std::memory_order_relaxed);
    }
  }
  REX_MUSTTAIL return __imp__sub_82359F40(ctx, base);
}

// ============================================================================
// Hook 24 (Phase 5A): sub_821D1C18 - Fix Alternating Zero-Decel Lookahead Bug
// ============================================================================
REX_HOOK_RAW(sub_821D1C18) {
  if (!n09::g_dc0e8_racing_lookahead || !n09::AiControlsActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D1C18(ctx, base);
  }

  __imp__sub_821D1C18(ctx, base);

  if (std::isfinite(ctx.f1.f64) && ctx.f1.f64 > 0.0) {
    const u32 track_type = REX_LOAD_U32(n09::kAddrTrackType);
    ctx.f1.f64 *= (track_type == 3u) ? 1.65 : 1.75;
    n09::g_decel_bug_fixed.fetch_add(1, std::memory_order_relaxed);
  }
}

// ============================================================================
// Hook 25 (Phase 5A): sub_821D3280 - Short-Track Downshift Lug Prevention
// ============================================================================
REX_HOOK_RAW(sub_821D3280) {
  if (!n09::AiControlsActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D3280(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai != 0u && REX_LOAD_U32(n09::kAddrTrackType) == 2u &&
      static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) == 3) {
    const u32 car = REX_LOAD_U32(ai + 0x1BCu);
    const u32 veh = car != 0u ? REX_LOAD_U32(car + 0x10F8u) : 0u;
    if (veh != 0u && n09::LoadF32(base, veh + 0x4420u) <= 0.0f) {
      const i32 cur_gear = static_cast<i32>(REX_LOAD_U32(veh + 0x43D0u));
      if (cur_gear >= 3 && cur_gear <= 5) {
        const u32 ds_addr = veh + 0x442Cu + static_cast<u32>(cur_gear) * 4u;
        const f32 orig_ds = n09::LoadF32(base, ds_addr);
        const f32 upshift = n09::LoadF32(base, veh + 0x4428u);
        const f32 raised_ds = std::min(orig_ds * 1.12f, upshift * 0.85f);
        if (raised_ds > orig_ds + 1.0f) {
          n09::GuestFloatGuard ds_guard(base, ds_addr, raised_ds);
          __imp__sub_821D3280(ctx, base);
          if (static_cast<i32>(REX_LOAD_U32(veh + 0x43D0u)) < cur_gear) {
            n09::g_shorttrack_downshifts.fetch_add(1, std::memory_order_relaxed);
          }
          return;
        }
      }
    }
  }

  REX_MUSTTAIL return __imp__sub_821D3280(ctx, base);
}

// ============================================================================
// Hook 26 (Phase 5B): sub_821DCE00 - Tire-Wear Pit Thresholds, Laps-Rem Guard
//                                    & Split Caution Strategy
// ============================================================================
REX_HOOK_RAW(sub_821DCE00) {
  if (!n09::AiStrategyActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DCE00(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai == 0u) {
    REX_MUSTTAIL return __imp__sub_821DCE00(ctx, base);
  }
  const u32 car = REX_LOAD_U32(ai + 0x1BCu);
  if (car == 0u || REX_LOAD_U32(car + 0x16B8u) != 0u) {
    REX_MUSTTAIL return __imp__sub_821DCE00(ctx, base);
  }
  {
    PPCContext sub_ctx = ctx;
    sub_ctx.r3.u64 = car;
    sub_8223B0B8(sub_ctx, base);
    if ((sub_ctx.r3.u32 & 0xFFu) != 0u) {
      REX_MUSTTAIL return __imp__sub_821DCE00(ctx, base);
    }
  }
  const u32 veh = REX_LOAD_U32(car + 0x10F8u);
  if (veh == 0u || REX_LOAD_U32(veh + 0x3AB4u) != 4u) {
    REX_MUSTTAIL return __imp__sub_821DCE00(ctx, base);
  }

  // Never interfere with mandatory/penalty/damage pits.
  const u32 pit_reason_1198 = REX_LOAD_U32(car + 0x1198u);
  if (pit_reason_1198 == 1u || pit_reason_1198 == 3u ||
      static_cast<i32>(REX_LOAD_U32(car + 0x11A4u)) > 0 || REX_LOAD_U32(veh + 0x3AB0u) == 1u) {
    REX_MUSTTAIL return __imp__sub_821DCE00(ctx, base);
  }

  const u32 core_mgr = REX_LOAD_U32(n09::kAddrCoreMgrPtr);
  const u32 rules = core_mgr != 0u ? REX_LOAD_U32(core_mgr + 0x3Cu) : 0u;
  if (rules == 0u) {
    REX_MUSTTAIL return __imp__sub_821DCE00(ctx, base);
  }
  const u32 flag = REX_LOAD_U32(rules + 0xF0u);
  const i32 total_laps = static_cast<i32>(REX_LOAD_U32(rules + 0x10u));
  const i32 cur_lap = static_cast<i32>(REX_LOAD_U32(car + 0x1110u));
  const i32 laps_rem = total_laps - cur_lap;

  f32 w[4]{};
  f32 sum_w = 0.0f;
  f32 min_wear = 1.0f;
  for (u32 i = 0u; i < 4u; ++i) {
    w[i] = n09::LoadF32(base, veh + 0x3FE4u + i * 0x118u);
    sum_w += w[i];
    if (w[i] < min_wear) min_wear = w[i];
  }
  const f32 avg_wear = sum_w * 0.25f;

  const bool sim = n09::IsAiSimulationPreset();
  const bool fair_on = n09::AiFairPhysicsActive();
  const f32 avg_thresh = fair_on ? (sim ? 0.56f : 0.62f) : 0.78f;
  const f32 min_thresh = fair_on ? (sim ? 0.48f : 0.54f) : 0.72f;

  bool want_tire_pit = false;
  bool stay_out_caution = false;

  if (flag == 0u) {
    want_tire_pit = (laps_rem > 3) && (avg_wear < avg_thresh || min_wear < min_thresh);
  } else if (flag >= 3u && flag <= 5u) {
    const f32 cur_fuel = n09::LoadF32(base, veh + 0x3F24u);
    const f32 lpl = n09::LoadF32(base, veh + 0x4AF8u);
    const f32 fuel_laps = cur_fuel * lpl;
    if (laps_rem <= 2 && min_wear >= 0.55f) {
      want_tire_pit = false;
    } else {
      want_tire_pit = (avg_wear < avg_thresh + 0.14f || min_wear < min_thresh + 0.14f);
    }

    if (laps_rem > 2 && fuel_laps > 3.5f && fuel_laps < 8.0f && min_wear >= 0.60f &&
        !want_tire_pit) {
      const u32 car_id = REX_LOAD_U32(car + 0x1680u);
      const u32 h = (car_id * 2654435761u) ^ (static_cast<u32>(cur_lap) * 2246822519u);
      const f32 roll = static_cast<f32>(h & 0xFFFFu) / 65535.0f;
      const f32 aggr = std::clamp(n09::LoadF32(base, ai + 0x20u), 0.0f, 1.0f);
      const f32 stay_prob =
          std::clamp(0.22f + 0.25f * (1.0f - aggr) + (min_wear - 0.60f) * 0.6f, 0.15f, 0.55f);
      if (roll < stay_prob) {
        stay_out_caution = true;
      }
    }
  } else {
    REX_MUSTTAIL return __imp__sub_821DCE00(ctx, base);
  }

  n09::GuestFloatGuard wear_guards[4];
  n09::GuestFloatGuard fuel_guard;

  if (!want_tire_pit && (avg_wear < 0.85f || min_wear < 0.75f)) {
    for (u32 i = 0u; i < 4u; ++i) {
      wear_guards[i].Engage(base, veh + 0x3FE4u + i * 0x118u, 1.0f);
    }
    n09::g_tire_pits_deferred.fetch_add(1, std::memory_order_relaxed);
  }
  if (stay_out_caution) {
    const f32 lpl = std::max(0.01f, n09::LoadF32(base, veh + 0x4AF8u));
    const f32 lift_fuel = std::max(n09::LoadF32(base, veh + 0x3F24u), 9.0f / lpl);
    fuel_guard.Engage(base, veh + 0x3F24u, lift_fuel);
    n09::g_caution_splits_stayed.fetch_add(1, std::memory_order_relaxed);
  }

  __imp__sub_821DCE00(ctx, base);
}

// ============================================================================
// Hook 27 (Phase 5B): sub_821DD098 - Smart Fuel-Needed + 2-Tire/Splash Stops
// ============================================================================
REX_HOOK_RAW(sub_821DD098) {
  if (!n09::AiStrategyActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DD098(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai == 0u) {
    REX_MUSTTAIL return __imp__sub_821DD098(ctx, base);
  }
  const u32 car = REX_LOAD_U32(ai + 0x1BCu);
  if (car == 0u || REX_LOAD_U32(car + 0x16B8u) != 0u) {
    REX_MUSTTAIL return __imp__sub_821DD098(ctx, base);
  }
  {
    PPCContext sub_ctx = ctx;
    sub_ctx.r3.u64 = car;
    sub_8223B0B8(sub_ctx, base);
    if ((sub_ctx.r3.u32 & 0xFFu) != 0u) {
      REX_MUSTTAIL return __imp__sub_821DD098(ctx, base);
    }
  }
  const u32 veh = REX_LOAD_U32(car + 0x10F8u);
  const u32 core_mgr = REX_LOAD_U32(n09::kAddrCoreMgrPtr);
  const u32 rules = core_mgr != 0u ? REX_LOAD_U32(core_mgr + 0x3Cu) : 0u;
  if (veh == 0u || REX_LOAD_U32(veh + 0x3AB4u) != 4u || rules == 0u) {
    REX_MUSTTAIL return __imp__sub_821DD098(ctx, base);
  }

  const f32 cur_fuel = n09::LoadF32(base, veh + 0x3F24u);
  const f32 max_fuel = n09::LoadF32(base, veh + 0x3F28u);
  const f32 lpl = n09::LoadF32(base, veh + 0x4AF8u);
  if (!std::isfinite(lpl) || lpl <= 1e-4f || !std::isfinite(max_fuel) || max_fuel <= 1.0f) {
    REX_MUSTTAIL return __imp__sub_821DD098(ctx, base);
  }

  const f32 w0 = n09::LoadF32(base, veh + 0x3FE4u);
  const f32 w1 = n09::LoadF32(base, veh + 0x40FCu);
  const f32 w2 = n09::LoadF32(base, veh + 0x4214u);
  const f32 w3 = n09::LoadF32(base, veh + 0x432Cu);
  const f32 left_min = std::min(w0, w2);
  const f32 right_min = std::min(w1, w3);

  const i32 total_laps = static_cast<i32>(REX_LOAD_U32(rules + 0x10u));
  const i32 cur_lap = static_cast<i32>(REX_LOAD_U32(car + 0x1110u));
  const i32 laps_rem = std::max(0, total_laps - cur_lap);
  const f32 fuel_laps = cur_fuel * lpl;

  f32 fuel_to_add = 0.0f;
  if (laps_rem > 0 && fuel_laps < static_cast<f32>(laps_rem) + 1.5f) {
    const f32 liters_needed = (static_cast<f32>(laps_rem) + 1.5f) / lpl;
    fuel_to_add = std::clamp(liters_needed - cur_fuel, 0.0f, std::max(0.0f, max_fuel - cur_fuel));
  }

  u32 tier = 0u;
  if (fuel_to_add > 0.0f) {
    if (fuel_to_add < 9.46353f) tier = 1u;
    else if (fuel_to_add < 20.81977f) tier = 2u;
    else if (fuel_to_add < 41.63953f) tier = 3u;
    else if (fuel_to_add < 62.45930f) tier = 4u;
    else tier = 5u;
  }

  const f32 aggr = std::clamp(n09::LoadF32(base, ai + 0x20u), 0.0f, 1.0f);
  const f32 right_thresh = (laps_rem > 12) ? 0.90f : (0.86f - aggr * 0.04f);
  const f32 left_thresh = (laps_rem > 12) ? 0.84f : (0.78f - aggr * 0.04f);
  bool chg_right = (right_min < right_thresh) || (tier >= 4u);
  bool chg_left = (left_min < left_thresh) || (tier == 5u);
  if (tier == 3u && !chg_left && !chg_right) {
    if (right_min <= left_min) chg_right = true;
    else chg_left = true;
  }

  if (tier > 0u) {
    PPCContext sub_ctx = ctx;
    sub_ctx.r3.u64 = veh + 0x3AB8u;
    sub_ctx.r4.u64 = tier;
    sub_82336350(sub_ctx, base);
  }
  const u32 mask = (chg_left && chg_right) ? 3u : (chg_left ? 1u : (chg_right ? 2u : 0u));
  {
    PPCContext sub_ctx = ctx;
    sub_ctx.r3.u64 = veh + 0x3AB8u;
    sub_ctx.r4.u64 = mask;
    sub_82336358(sub_ctx, base);
  }
  n09::g_smart_pit_services.fetch_add(1, std::memory_order_relaxed);
}

// ============================================================================
// Hook 28 (Phase 5B): sub_821DA458 - Fix 0x8A64 vs 0x8784 Pit-Window Stagger
// ============================================================================
REX_HOOK_RAW(sub_821DA458) {
  if (!n09::AiStrategyActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DA458(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  __imp__sub_821DA458(ctx, base);

  if (ai != 0u) {
    i32 fuel_stint = static_cast<i32>(REX_LOAD_U32(ai + 0x160u));
    if (fuel_stint <= 0) {
      fuel_stint = 25;
    }
    const i32 max_by_stint = std::max(2, static_cast<i32>(static_cast<f32>(fuel_stint) * 0.45f) - 2);
    const i32 spread = std::clamp(std::min(fuel_stint / 5, max_by_stint), 3, 7);
    const i32 stagger = static_cast<i32>(n09::NextLocalRand() % static_cast<u32>(spread));
    REX_STORE_U32(ai + 0xF5Cu, static_cast<u32>(stagger));
    n09::g_pit_staggers_fixed.fetch_add(1, std::memory_order_relaxed);
  }
}

// ============================================================================
// Hooks 29 & 30 (Phase 5B): sub_821D84B0 & sub_821CFC90 -
//   Null-Roster ai+0x20 Guard & Live On-Track Qualifying Rating (ai+0x34)
// ============================================================================
REX_HOOK_RAW(sub_821D84B0) {
  if (!n09::AiStrategyActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D84B0(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const i32 sess = n09::GetSessionType(base);
  {
    n09::BoolScopeGuard qual_guard(&n09::g_d84b0_qual_init, (sess == 5 || sess == 6));
    __imp__sub_821D84B0(ctx, base);
  }

  if (ai != 0u) {
    const f32 aggr = n09::LoadF32(base, ai + 0x20u);
    if (!std::isfinite(aggr) || aggr > 1.5f) {
      const f32 fixed_aggr = std::isfinite(aggr) ? std::clamp(aggr * 0.01f, 0.5f, 0.95f) : 0.75f;
      n09::StoreF32(base, ai + 0x20u, fixed_aggr);
      n09::StoreF32(base, ai + 0x08u, std::clamp(8.0f - fixed_aggr, 6.5f, 8.0f));
    }
  }
}

REX_HOOK_RAW(sub_821CFC90) {
  if (!n09::g_d84b0_qual_init || !n09::AiStrategyActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821CFC90(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  __imp__sub_821CFC90(ctx, base);

  if (ai != 0u) {
    const f32 qual = std::clamp(n09::LoadF32(base, ai + 0x34u), 0.0f, 1.0f);
    ctx.f1.f64 = std::clamp(ctx.f1.f64 + static_cast<f64>((qual - 0.75f) * 0.10f), 0.0, 1.0);
    n09::g_qual_ratings_wired.fetch_add(1, std::memory_order_relaxed);
  }
}

// ============================================================================
// Hook 31 (Phase 5B): sub_821D0808 - Revive Consistency Loose-Car Mistakes &
//                                    Fix Inverted +20% RR Grip Boost Bug
// ============================================================================
REX_HOOK_RAW(sub_821D0808) {
  if (!n09::AiStrategyActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D0808(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai == 0u || static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) != 3 || !n09::IsGreenFlag(base)) {
    return;
  }
  const u32 car = REX_LOAD_U32(ai + 0x1BCu);
  if (car == 0u || REX_LOAD_U32(car + 0x16B8u) != 0u || REX_LOAD_U32(car + 0x1198u) == 1u) {
    return;
  }
  {
    PPCContext sub_ctx = ctx;
    sub_ctx.r3.u64 = car;
    sub_8223B0B8(sub_ctx, base);
    if ((sub_ctx.r3.u32 & 0xFFu) != 0u) {
      return;
    }
  }
  const u32 core_mgr = REX_LOAD_U32(n09::kAddrCoreMgrPtr);
  const u32 ai_db = core_mgr != 0u ? REX_LOAD_U32(core_mgr + 0x60u) : 0u;
  if (ai_db == 0u) {
    return;
  }

  f32 lap_len = n09::LoadF32(base, ai_db + 0x1B8u);
  if (!std::isfinite(lap_len) || lap_len <= 100.0f) {
    lap_len = 2000.0f;
  }
  const f32 cons = std::clamp(n09::LoadF32(base, ai + 0x3Cu), 0.0f, 1.0f);
  const f32 fit = std::clamp(n09::LoadF32(base, ai + 0x40u), 0.0f, 1.0f);
  const f32 race_prog = n09::GetRaceProgress(base, ai);
  const bool sim = n09::IsAiSimulationPreset();
  const f32 mult = sim ? 0.011f : 0.008f;
  const f32 fatigue = 1.0f + (1.0f - fit) * race_prog * 0.5f;
  const f32 prob = std::clamp(lap_len * 0.0002438894f * (1.0f - cons) * mult * fatigue, 0.0f, 0.04f);

  const f32 r = static_cast<f32>(n09::NextLocalRand() & 0xFFFFFFu) / 16777216.0f;
  if (r < prob) {
    const f32 delay = static_cast<f32>(n09::NextLocalRand() % 30u);
    n09::StoreF32(base, ai + 0xF74u, n09::LoadF32(base, ai + 0x2A0u) + delay);
    const f32 u = static_cast<f32>(n09::NextLocalRand() & 0xFFFFu) / 65535.0f;
    const f32 grip_mult = sim ? (0.78f + u * 0.15f) : (0.84f + u * 0.11f);
    n09::StoreF32(base, ai + 0xF84u, grip_mult);
    n09::g_mistakes_triggered.fetch_add(1, std::memory_order_relaxed);
  }
}

// ============================================================================
// Hook 32 (Phase 5C): sub_821DEE38 - Sync Clear Flags, High-Line Guard/Stagger
//                                    & Lapped-Car Yield Fix
// ============================================================================
REX_HOOK_RAW(sub_821DEE38) {
  const bool bugfixes = n09::AiBugfixesActive();
  const bool racecraft = n09::AiRacecraftActive();
  if (!bugfixes && !racecraft) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DEE38(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai == 0u || static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) != 3 ||
      REX_LOAD_U32(ai + 0x11Cu) != 0u || !n09::IsGreenFlag(base)) {
    REX_MUSTTAIL return __imp__sub_821DEE38(ctx, base);
  }

  if (bugfixes) {
    n09::SyncClearFlags(base, ai);

    // Bound premature 109.5m lapped-car blue-flag trigger (ai+0x19C) to 45m,
    // while keeping pit-branch yields intact.
    if (REX_LOAD_U8(ai + 0x19Cu) != 0u) {
      const u32 self_car = REX_LOAD_U32(ai + 0x1BCu);
      const i32 self_lap = self_car != 0u ? static_cast<i32>(REX_LOAD_U32(self_car + 0x1110u)) : 0;
      const u32 self_branch = REX_LOAD_U32(ai + 0x118u);
      bool keep_yield = false;
      for (u32 s = 0u; s < 10u; ++s) {
        const u32 slot_base = ai + s * 0x80u;
        const u32 opp = REX_LOAD_U32(slot_base + 0x330u);
        if (opp == 0u) continue;
        if (REX_LOAD_U32(opp + 0x118u) != self_branch) {
          keep_yield = true;
          break;
        }
        const i32 opp_lap = static_cast<i32>(REX_LOAD_U32(opp + 0x1110u));
        const f32 rel_z = n09::LoadF32(base, slot_base + 0x360u);
        const f32 d2 = n09::LoadF32(base, slot_base + 0x388u);
        if (opp_lap > self_lap && rel_z < 0.0f && rel_z > -45.0f && d2 < 2025.0f) {
          keep_yield = true;
          break;
        }
      }
      if (!keep_yield) {
        REX_STORE_U8(ai + 0x19Cu, 0u);
      }
    }
  }

  const bool want_lapped_yield =
      bugfixes && REX_LOAD_U8(ai + 0x19Cu) != 0u && REX_LOAD_U32(ai + 0x280u) != 0u &&
      static_cast<i32>(REX_LOAD_U32(ai + 0xA4u)) == -1 &&
      n09::LoadF32(base, ai + 0xF18u) <= 0.0f;
  const i32 pre_line = static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu));

  {
    n09::GuestFloatGuard highline_guard;
    if (racecraft) {
      const u32 tt = REX_LOAD_U32(n09::kAddrTrackType);
      const bool suppress_highline =
          (tt == 1u || tt == 3u || static_cast<i32>(REX_LOAD_U32(ai + 0x138u)) != -1 ||
           n09::LoadF32(base, ai + 0x2A0u) < n09::LoadF32(base, ai + 0xF08u) ||
           REX_LOAD_U32(ai + 0x27Cu) == 0u || REX_LOAD_U32(ai + 0x280u) == 0u);
      if (suppress_highline) {
        highline_guard.Engage(base, ai + 0x04u, 0.0f);
      } else {
        const u32 self_car = REX_LOAD_U32(ai + 0x1BCu);
        const u32 cid = self_car != 0u ? REX_LOAD_U32(self_car + 0x1680u) : 0u;
        const f32 jitter = static_cast<f32>((cid * 37u) % 15u) / 14.0f;
        const f32 lo = !n09::AiFairPhysicsActive() ? 0.75f
                       : (n09::IsAiSimulationPreset() ? 0.52f : 0.58f);
        const f32 hi = !n09::AiFairPhysicsActive() ? 0.83f
                       : (n09::IsAiSimulationPreset() ? 0.66f : 0.72f);
        highline_guard.Engage(base, ai + 0x04u, lo + jitter * (hi - lo));
      }
      n09::g_highline_guarded.fetch_add(1, std::memory_order_relaxed);
    }

    __imp__sub_821DEE38(ctx, base);
  }

  // Prevent LC_L_TO_F / LC_P_TO_F from clobbering lapped-car yield to RIGHT_LINE (8).
  if (want_lapped_yield && (pre_line == 7 || pre_line == 10) &&
      static_cast<i32>(REX_LOAD_U32(ai + 0x7Cu)) == 11) {
    REX_STORE_U32(ai + 0xF68u, 8u);
    PPCContext sub_ctx = ctx;
    sub_ctx.r3.u64 = ai;
    sub_ctx.r4.s64 = 8;
    sub_ctx.r6.s64 = 0;
    sub_ctx.f1.f64 = 0.011;
    sub_821DA550(sub_ctx, base);
    if ((sub_ctx.r3.u32 & 0xFFu) != 0u) {
      n09::g_lapped_yields_fixed.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

// ============================================================================
// Hook 33 (Phase 5C): sub_821DA800 - Fix Side-Rub Stale Grip & Per-Wheel Bump
// ============================================================================
REX_HOOK_RAW(sub_821DA800) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DA800(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const u32 contact = ctx.r4.u32;
  if (ai == 0u || contact == 0u) {
    REX_MUSTTAIL return __imp__sub_821DA800(ctx, base);
  }
  if (n09::LoadF32(base, ai + 0xF3Cu) >= 0.0f) {
    return;
  }

  const f32 cz = n09::LoadF32(base, contact + 8u);
  // Fix A: side-to-side door rub must NOT arm ai+0xF3C=1.0f with stale ai+0xF40.
  if (cz <= 0.1f && cz >= -0.1f) {
    n09::g_bump_grips_fixed.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  const u32 car = REX_LOAD_U32(ai + 0x1BCu);
  const u32 veh = car != 0u ? REX_LOAD_U32(car + 0x10F8u) : 0u;
  f32 saved[4]{};
  if (veh != 0u) {
    for (u32 w = 0u; w < 4u; ++w) {
      saved[w] = n09::LoadF32(base, veh + 0x3FD0u + w * 0x118u);
    }
  }

  __imp__sub_821DA800(ctx, base);

  // Fix B: apply bump grip loss per-wheel from each wheel's own pre-hit grip.
  if (car != 0u && veh != 0u) {
    const i32 cid = static_cast<i32>(REX_LOAD_U32(car + 0x1680u));
    const u32 mask = REX_LOAD_U32(ai + 0xF44u);
    const f32 mult = (cz < -0.1f) ? 0.95f : 0.925f;
    if (cid >= 0 && cid < static_cast<i32>(n09::kMaxCars) && mask != 0u) {
      n09::g_bump_grip[cid].mask = mask;
      n09::g_bump_grip[cid].active = true;
      for (u32 w = 0u; w < 4u; ++w) {
        n09::g_bump_grip[cid].grip[w] = saved[w];
        if ((mask & (1u << w)) != 0u) {
          n09::StoreF32(base, veh + 0x3FD0u + w * 0x118u, saved[w] * mult);
        }
      }
      n09::g_bump_grips_fixed.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

// ============================================================================
// Hook 34 (Phase 5C): sub_821E0318 - Cap Runaway ai+0xF30 & Revive opp+0x19A
// ============================================================================
REX_HOOK_RAW(sub_821E0318) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821E0318(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai != 0u && static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) == 3 && n09::IsGreenFlag(base)) {
    const f32 min_lat = n09::LoadF32(base, ai + 0xF2Cu);
    const f32 max_lat = n09::LoadF32(base, ai + 0xF30u);
    if (min_lat < max_lat) {
      {
        n09::GuestFloatGuard f30_guard(base, ai + 0xF30u, max_lat);
        __imp__sub_821E0318(ctx, base);
      }

      // Propagate opp+0x19A=1 using Stage 4's already-populated OpponentSlot[0..9]
      // because Stage 8 has not populated ai+0x98..0xAC yet.
      const u32 self_car = REX_LOAD_U32(ai + 0x1BCu);
      const u32 self_veh = self_car != 0u ? REX_LOAD_U32(self_car + 0x10F8u) : 0u;
      const u32 wp0 = REX_LOAD_U32(ai + 0x2D8u);
      if (self_veh != 0u && wp0 != 0u) {
        const f32 evade_lat = n09::LoadF32(base, ai + 0x1F0u) - n09::LoadF32(base, ai + 0x220u);
        f32 fx = n09::LoadF32(base, wp0 + 0x3Cu);
        f32 fz = n09::LoadF32(base, wp0 + 0x44u);
        const f32 flen = std::hypot(fx, fz);
        if (flen > 1e-4f && std::fabs(evade_lat) > 0.25f) {
          fx /= flen;
          fz /= flen;
          const f32 rx = fz;
          const f32 rz = -fx;
          const f32 sx = n09::LoadF32(base, self_veh + 0x3E58u);
          const f32 sz = n09::LoadF32(base, self_veh + 0x3E60u);
          for (u32 s = 0u; s < 10u; ++s) {
            const u32 slot_base = ai + s * 0x80u;
            const u32 opp = REX_LOAD_U32(slot_base + 0x330u);
            if (opp == 0u || static_cast<i32>(REX_LOAD_U32(opp + 0x64u)) != 3) continue;
            const f32 d2 = n09::LoadF32(base, slot_base + 0x388u);
            if (d2 >= 64.0f || d2 <= 0.1f) continue;
            const u32 oveh = REX_LOAD_U32(opp + 0x10F8u);
            if (oveh == 0u) continue;
            const f32 dx = n09::LoadF32(base, oveh + 0x3E58u) - sx;
            const f32 dz = n09::LoadF32(base, oveh + 0x3E60u) - sz;
            const f32 lat = dx * rx + dz * rz;
            const bool on_evaded_side =
                (evade_lat > 0.0f && lat > 0.0f && lat < 4.5f) ||
                (evade_lat < 0.0f && lat < 0.0f && lat > -4.5f);
            if (on_evaded_side) {
              REX_STORE_U8(opp + 0x19Au, 1u);
              n09::g_hazard_squeezes_fixed.fetch_add(1, std::memory_order_relaxed);
            }
          }
        }
      }
      return;
    }
  }

  REX_MUSTTAIL return __imp__sub_821E0318(ctx, base);
}

// ============================================================================
// Hook 35 (Phase 5C): sub_821D3D58 - Fix Right-Corridor Hazard Slew Sign Typo
// ============================================================================
REX_HOOK_RAW(sub_821D3D58) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821D3D58(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  const bool active_haz =
      (ai != 0u && static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) == 3 && n09::IsGreenFlag(base) &&
       n09::LoadF32(base, ai + 0xF2Cu) < n09::LoadF32(base, ai + 0xF30u));
  const f32 prev_1e8 = active_haz ? n09::LoadF32(base, ai + 0x1E8u) : 0.0f;
  const f32 target_1f0 = active_haz ? n09::LoadF32(base, ai + 0x1F0u) : 0.0f;

  __imp__sub_821D3D58(ctx, base);

  if (active_haz && std::fabs(prev_1e8 - target_1f0) <= 0.10f) {
    const f32 post_1e8 = n09::LoadF32(base, ai + 0x1E8u);
    if (post_1e8 < target_1f0 - 0.01f) {
      n09::StoreF32(base, ai + 0x1E8u, target_1f0);
      n09::g_corridor_slew_fixed.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

// ============================================================================
// Hook 36 (Phase 5C): sub_821DDEB8 - Restore Post-Pit Spacing (ai+0x08/0C/14)
// ============================================================================
REX_HOOK_RAW(sub_821DDEB8) {
  if (!n09::AiBugfixesActive()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_821DDEB8(ctx, base);
  }

  const u32 ai = ctx.r3.u32;
  if (ai != 0u && static_cast<i32>(REX_LOAD_U32(ai + 0x64u)) == 3 &&
      n09::LoadF32(base, ai + 0x08u) > 8.01f) {
    const f32 aggr = std::clamp(n09::LoadF32(base, ai + 0x20u), 0.0f, 1.0f);
    n09::StoreF32(base, ai + 0x08u, std::clamp(8.0f - aggr, 6.5f, 8.0f));
    const u32 tt = REX_LOAD_U32(n09::kAddrTrackType);
    const f32 def_0c = (tt == 3u) ? 3.0f : (tt == 2u ? 1.75f : 2.0f);
    const f32 def_14 = (tt == 3u) ? 2.0f : (tt == 2u ? 1.5f : 1.0f);
    n09::StoreF32(base, ai + 0x0Cu, def_0c);
    n09::StoreF32(base, ai + 0x14u, def_14);
    n09::g_postpit_spacing_fixed.fetch_add(1, std::memory_order_relaxed);
  }

  REX_MUSTTAIL return __imp__sub_821DDEB8(ctx, base);
}

// ============================================================================
// Diagnostic Hook (Read-Only): sub_82298660 - Flag State Transitions
// ============================================================================
REX_HOOK_RAW(sub_82298660) {
  const u32 rules = ctx.r3.u32;
  const u32 prev_flag = rules != 0u ? REX_LOAD_U32(rules + 0xF0u) : 0xFFFFFFFFu;
  const i32 next_flag = ctx.r4.s32;
  const i32 trigger_id = ctx.r5.s32;

  __imp__sub_82298660(ctx, base);

  static std::atomic<u32> s_flag_logs{0};
  if (s_flag_logs.fetch_add(1, std::memory_order_relaxed) < 64u) {
    REXLOG_INFO("[AI] FlagState: prev={} -> next={} trigger_car={}",
                prev_flag, next_flag, trigger_id);
  }
}

// ============================================================================
// Diagnostic Hook (Read-Only): sub_822901B8 - Caution Trigger Detection
// ============================================================================
REX_HOOK_RAW(sub_822901B8) {
  const u32 rules = ctx.r3.u32;
  const i32 car_id = ctx.r4.s32;
  const u32 caller_lr = static_cast<u32>(ctx.lr);

  __imp__sub_822901B8(ctx, base);

  if (ctx.r3.s32 != 0 && caller_lr == 0x8229DF38u) {
    static std::atomic<u32> s_detect_logs{0};
    if (s_detect_logs.fetch_add(1, std::memory_order_relaxed) < 32u) {
      const u32 flag_val = rules != 0u ? REX_LOAD_U32(rules + 0xF0u) : 0xFFFFFFFFu;
      i32 car_mode = -1;
      f32 car_spd = -1.0f;
      const u32 mgr = REX_LOAD_U32(n09::kAddrRaceMgrPtr);
      if (mgr != 0u) {
        const u32 race_cnt =
            std::min<u32>(REX_LOAD_U32(mgr + n09::kMgrRaceCountOffset), n09::kMaxCars);
        for (u32 i = 0u; i < race_cnt; ++i) {
          const u32 car = REX_LOAD_U32(mgr + n09::kMgrCarArrayOffset + i * 4u);
          if (car != 0u && static_cast<i32>(REX_LOAD_U32(car + 0x1680u)) == car_id) {
            car_mode = static_cast<i32>(REX_LOAD_U32(car + 0x64u));
            car_spd = n09::GetCarSpeed(base, car);
            break;
          }
        }
      }
      REXLOG_INFO("[AI] CautionDetect: car_id={} reason={} mode={} speed={:.2f} flag={}",
                  car_id, ctx.r3.s32, car_mode, car_spd, flag_val);
    }
  }
}
