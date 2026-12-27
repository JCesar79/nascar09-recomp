// nascar09 - PC QoL: Complete Controller & Racing Wheel Preset Pipeline
//
// Hooks directly into NASCAR 09's native driving input pipeline so steering,
// throttle, brake, and vibration settings operate without fighting the game's
// hardcoded deadzones, Linearity/exponent curves, or speed-sensitive dampers.
//
// Hook points:
//   - sub_828C5E18 (XamInputGetCapabilities): force XINPUT_DEVSUBTYPE_WHEEL (0x02)
//   - sub_8224D0F8 (IsWheel): live hot-switch & Controls UI / physics branch
//   - sub_828C5E20 (XamInputGetState): passively capture raw sThumbLX (menus untouched)
//   - sub_828C5E30 (XInputSetState): scale controller vibration intensity non-destructively
//   - sub_8224EED8 (HandleDrivingAction): shape throttle (0), brake (1), and steering (10)
//                  and temporarily neutralize internal curves (0x82AD3ED0..DC, settings+4160)
//   - sub_8224A598 (SetThrottle): blend direct shaped throttle with retail damper (analog only)
//   - sub_8224A5F0 (SetBrake): blend direct shaped brake with retail damper (analog only)
//   - sub_8224A648 (SetSteering): blend direct shaped steering with retail damper

#include "generated/default/nascar09_funcs.h"
#include "n09_settings.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>

#include <rex/logging/log_category.h>

namespace n09 {
namespace {

constexpr u32 kActionThrottle = 0u;
constexpr u32 kActionBrake = 1u;
constexpr u32 kActionSteer = 10u;

constexpr u32 kAddrGamepadExpScale = 0x82AD3ED0u;   // lis -32083 + 16080
constexpr u32 kAddrWheelExpScale = 0x82AD3ED4u;     // lis -32083 + 16084
constexpr u32 kAddrThrottleExp = 0x82AD3ED8u;       // lis -32083 + 16088
constexpr u32 kAddrBrakeExp = 0x82AD3EDCu;          // lis -32083 + 16092
constexpr u32 kAddrSettingsMgrPtr = 0x82C2C8CCu;    // lis -32061 + -14132
constexpr u32 kSettingsMgrSubOffset = 56u;
constexpr u32 kInGameLinearityOffset = 4160u;
constexpr u32 kAddrPlayerInputBase = 0x82C2C090u;   // lis -32061 + -16240
constexpr u32 kPlayerInputStride = 80u;
constexpr u32 kPlayerConfigPtrOffset = 56u;
constexpr u32 kConfigThrottleAnalogOffset = 16u;
constexpr u32 kConfigBrakeAnalogOffset = 40u;

struct AxisTuning {
  f32 linearity = 1.0f;
  f32 deadzone = 0.0f;
  f32 saturation = 1.0f;
  f32 gain = 1.0f;         // pre-curve gain (wheel rotation lock for steering; 1.0 for pedals)
  f32 sensitivity = 1.0f;  // post-curve output sensitivity multiplier
  f32 damping = 1.0f;      // 0.0 = direct unfiltered, 1.0 = full retail damper
  bool active = false;
};

struct ControllerProfile {
  AxisTuning steer{};
  AxisTuning throttle{};
  AxisTuning brake{};
  f32 vibration_scale = 1.0f;
  bool force_wheel = false;
};

struct ActiveAxisBridge {
  bool active = false;
  u32 user = 0;
  f32 target = 0.0f;
  f32 damping = 1.0f;
  bool force_wheel = false;
};

struct GuestFloatGuard {
  u8* base = nullptr;
  u32 addr = 0;
  u32 saved_bits = 0;
  bool valid = false;

  GuestFloatGuard(u8* b, u32 a, f32 temp_value) noexcept : base(b), addr(a) {
    if (base != nullptr && addr != 0u) {
      saved_bits = REX_LOAD_U32(addr);
      REX_STORE_U32(addr, std::bit_cast<u32>(temp_value));
      valid = true;
    }
  }

  ~GuestFloatGuard() noexcept {
    if (valid) {
      REX_STORE_U32(addr, saved_bits);
    }
  }

  GuestFloatGuard(const GuestFloatGuard&) = delete;
  GuestFloatGuard& operator=(const GuestFloatGuard&) = delete;
};

struct BridgeGuard {
  ActiveAxisBridge& slot;
  ActiveAxisBridge prev;

  BridgeGuard(ActiveAxisBridge& s, const ActiveAxisBridge& next) noexcept : slot(s), prev(s) {
    slot = next;
  }

  ~BridgeGuard() noexcept { slot = prev; }

  BridgeGuard(const BridgeGuard&) = delete;
  BridgeGuard& operator=(const BridgeGuard&) = delete;
};

std::atomic<i16> g_raw_lx[4]{0, 0, 0, 0};
std::atomic<u64> g_wheel_caps_forced{0};
std::atomic<u64> g_states_captured{0};
std::atomic<u64> g_vibration_scaled{0};
std::atomic<u64> g_steer_actions{0};
std::atomic<u64> g_steer_applied{0};
std::atomic<u64> g_throttle_actions{0};
std::atomic<u64> g_throttle_applied{0};
std::atomic<u64> g_brake_actions{0};
std::atomic<u64> g_brake_applied{0};
std::atomic<f32> g_last_ingame_linearity{-1.0f};

thread_local ActiveAxisBridge t_steer_bridge{};
thread_local ActiveAxisBridge t_throttle_bridge{};
thread_local ActiveAxisBridge t_brake_bridge{};

ControllerProfile GetEffectiveProfile() noexcept {
  const auto preset = static_cast<InputPreset>(g_input_preset.load(std::memory_order_relaxed));
  ControllerProfile p{};
  switch (preset) {
    case InputPreset::kGamepadPrecision:
      p.steer    = {1.35f, 0.05f, 1.00f, 1.05f, 1.00f, 0.25f, true};
      p.throttle = {1.15f, 0.02f, 0.96f, 1.00f, 1.00f, 0.20f, true};
      p.brake    = {1.25f, 0.02f, 0.96f, 1.00f, 1.00f, 0.20f, true};
      p.vibration_scale = 1.0f;
      p.force_wheel = false;
      break;
    case InputPreset::kGamepadSmooth:
      p.steer    = {2.00f, 0.06f, 1.00f, 1.00f, 0.95f, 0.60f, true};
      p.throttle = {1.40f, 0.03f, 0.98f, 1.00f, 1.00f, 0.50f, true};
      p.brake    = {1.50f, 0.03f, 0.98f, 1.00f, 1.00f, 0.50f, true};
      p.vibration_scale = 1.0f;
      p.force_wheel = false;
      break;
    case InputPreset::kWheel270:
      p.steer    = {1.00f, 0.01f, 1.00f, 1.000f, 1.00f, 1.00f, true};
      p.throttle = {1.00f, 0.01f, 0.98f, 1.000f, 1.00f, 1.00f, true};
      p.brake    = {1.10f, 0.02f, 0.95f, 1.000f, 1.00f, 1.00f, true};
      p.vibration_scale = 1.0f;
      p.force_wheel = true;
      break;
    case InputPreset::kWheel540:
      p.steer    = {1.00f, 0.01f, 1.00f, 2.000f, 1.00f, 1.00f, true};
      p.throttle = {1.00f, 0.01f, 0.98f, 1.000f, 1.00f, 1.00f, true};
      p.brake    = {1.10f, 0.02f, 0.95f, 1.000f, 1.00f, 1.00f, true};
      p.vibration_scale = 1.0f;
      p.force_wheel = true;
      break;
    case InputPreset::kWheel900:
      p.steer    = {1.00f, 0.01f, 1.00f, 3.333f, 1.00f, 1.00f, true};
      p.throttle = {1.00f, 0.01f, 0.98f, 1.000f, 1.00f, 1.00f, true};
      p.brake    = {1.10f, 0.02f, 0.95f, 1.000f, 1.00f, 1.00f, true};
      p.vibration_scale = 1.0f;
      p.force_wheel = true;
      break;
    case InputPreset::kDefault:
    default:
      break;
  }

  // Per-channel overrides (each sets only that channel active on default preset).
  const f32 s_lin = g_steering_linearity.load(std::memory_order_relaxed);
  if (s_lin > 0.0f) {
    p.steer.linearity = s_lin;
    p.steer.active = true;
  }
  const f32 s_dz = g_steering_deadzone.load(std::memory_order_relaxed);
  if (s_dz >= 0.0f) {
    p.steer.deadzone = std::clamp(s_dz, 0.0f, 0.5f);
    p.steer.active = true;
  }
  const f32 s_sat = g_steering_saturation.load(std::memory_order_relaxed);
  if (s_sat > 0.0f) {
    p.steer.saturation = std::clamp(s_sat, 0.1f, 1.0f);
    p.steer.active = true;
  }
  const f32 s_gain = g_steering_gain.load(std::memory_order_relaxed);
  if (s_gain > 0.0f) {
    p.steer.gain = s_gain;
    p.steer.active = true;
  }
  const f32 s_sens = g_steering_sensitivity.load(std::memory_order_relaxed);
  if (s_sens > 0.0f) {
    p.steer.sensitivity = s_sens;
    p.steer.active = true;
  }
  const f32 s_damp = g_steering_damping.load(std::memory_order_relaxed);
  if (s_damp >= 0.0f) {
    p.steer.damping = std::clamp(s_damp, 0.0f, 1.0f);
    p.steer.active = true;
  }

  const f32 t_lin = g_throttle_linearity.load(std::memory_order_relaxed);
  if (t_lin > 0.0f) {
    p.throttle.linearity = t_lin;
    p.throttle.active = true;
  }
  const f32 t_dz = g_throttle_deadzone.load(std::memory_order_relaxed);
  if (t_dz >= 0.0f) {
    p.throttle.deadzone = std::clamp(t_dz, 0.0f, 0.5f);
    p.throttle.active = true;
  }
  const f32 t_sat = g_throttle_saturation.load(std::memory_order_relaxed);
  if (t_sat > 0.0f) {
    p.throttle.saturation = std::clamp(t_sat, 0.1f, 1.0f);
    p.throttle.active = true;
  }
  const f32 t_sens = g_throttle_sensitivity.load(std::memory_order_relaxed);
  if (t_sens > 0.0f) {
    p.throttle.sensitivity = t_sens;
    p.throttle.active = true;
  }
  const f32 t_damp = g_throttle_damping.load(std::memory_order_relaxed);
  if (t_damp >= 0.0f) {
    p.throttle.damping = std::clamp(t_damp, 0.0f, 1.0f);
    p.throttle.active = true;
  }

  const f32 b_lin = g_brake_linearity.load(std::memory_order_relaxed);
  if (b_lin > 0.0f) {
    p.brake.linearity = b_lin;
    p.brake.active = true;
  }
  const f32 b_dz = g_brake_deadzone.load(std::memory_order_relaxed);
  if (b_dz >= 0.0f) {
    p.brake.deadzone = std::clamp(b_dz, 0.0f, 0.5f);
    p.brake.active = true;
  }
  const f32 b_sat = g_brake_saturation.load(std::memory_order_relaxed);
  if (b_sat > 0.0f) {
    p.brake.saturation = std::clamp(b_sat, 0.1f, 1.0f);
    p.brake.active = true;
  }
  const f32 b_sens = g_brake_sensitivity.load(std::memory_order_relaxed);
  if (b_sens > 0.0f) {
    p.brake.sensitivity = b_sens;
    p.brake.active = true;
  }
  const f32 b_damp = g_brake_damping.load(std::memory_order_relaxed);
  if (b_damp >= 0.0f) {
    p.brake.damping = std::clamp(b_damp, 0.0f, 1.0f);
    p.brake.active = true;
  }

  const f32 vib = g_vibration_scale.load(std::memory_order_relaxed);
  if (vib >= 0.0f) {
    p.vibration_scale = std::clamp(vib, 0.0f, 2.0f);
  }
  if (g_force_wheel_mode.load(std::memory_order_relaxed)) {
    p.force_wheel = true;
  }
  return p;
}

f32 ShapeSignedAxis(f32 raw_x, const AxisTuning& t) noexcept {
  float x = std::clamp(raw_x, -1.0f, 1.0f);
  const float dz = std::clamp(t.deadzone, 0.0f, 0.5f);
  const float sat = std::clamp(t.saturation, dz + 0.05f, 1.0f);
  const float ax = std::fabs(x);
  if (ax <= dz) {
    x = 0.0f;
  } else {
    x = std::copysign(std::clamp((ax - dz) / (sat - dz), 0.0f, 1.0f), x);
  }
  x = std::clamp(x * t.gain, -1.0f, 1.0f);
  if (t.linearity != 1.0f && x != 0.0f) {
    x = std::copysign(std::pow(std::fabs(x), t.linearity), x);
  }
  return std::clamp(x * t.sensitivity, -1.0f, 1.0f);
}

f32 ShapeUnsignedAxis(f32 raw_v, const AxisTuning& t) noexcept {
  float v = std::clamp(raw_v, 0.0f, 1.0f);
  const float dz = std::clamp(t.deadzone, 0.0f, 0.5f);
  const float sat = std::clamp(t.saturation, dz + 0.05f, 1.0f);
  if (v <= dz) {
    v = 0.0f;
  } else {
    v = std::clamp((v - dz) / (sat - dz), 0.0f, 1.0f);
  }
  if (t.linearity != 1.0f && v > 0.0f) {
    v = std::pow(v, t.linearity);
  }
  return std::clamp(v * t.sensitivity, 0.0f, 1.0f);
}

bool IsAxisAnalog(u8* base, u32 user, u32 flag_offset) noexcept {
  const u32 cfg_ptr =
      REX_LOAD_U32(kAddrPlayerInputBase + user * kPlayerInputStride + kPlayerConfigPtrOffset);
  return (cfg_ptr != 0u) && (REX_LOAD_U32(cfg_ptr + flag_offset) != 0u);
}

}  // namespace

void LogInputStats() {
  const auto preset = static_cast<InputPreset>(g_input_preset.load(std::memory_order_relaxed));
  const ControllerProfile eff = GetEffectiveProfile();
  REXLOG_INFO(
      "[INP] Stats: input_preset={} force_wheel={} vib_scale={:.2f} wheel_caps_forced={} "
      "states_captured={} vib_scaled={} ingame_lin={:.3f}",
      InputPresetName(preset), eff.force_wheel ? 1 : 0, eff.vibration_scale,
      g_wheel_caps_forced.load(std::memory_order_relaxed),
      g_states_captured.load(std::memory_order_relaxed),
      g_vibration_scaled.load(std::memory_order_relaxed),
      g_last_ingame_linearity.load(std::memory_order_relaxed));
  REXLOG_INFO(
      "[INP] Axes: steer(on={} lin={:.2f} dz={:.2f} sat={:.2f} gain={:.3f} sens={:.2f} damp={:.2f} "
      "act={} app={}) throttle(on={} lin={:.2f} dz={:.2f} sat={:.2f} sens={:.2f} damp={:.2f} "
      "act={} app={}) brake(on={} lin={:.2f} dz={:.2f} sat={:.2f} sens={:.2f} damp={:.2f} "
      "act={} app={})",
      eff.steer.active ? 1 : 0, eff.steer.linearity, eff.steer.deadzone, eff.steer.saturation,
      eff.steer.gain, eff.steer.sensitivity, eff.steer.damping,
      g_steer_actions.load(std::memory_order_relaxed),
      g_steer_applied.load(std::memory_order_relaxed),
      eff.throttle.active ? 1 : 0, eff.throttle.linearity, eff.throttle.deadzone,
      eff.throttle.saturation, eff.throttle.sensitivity, eff.throttle.damping,
      g_throttle_actions.load(std::memory_order_relaxed),
      g_throttle_applied.load(std::memory_order_relaxed),
      eff.brake.active ? 1 : 0, eff.brake.linearity, eff.brake.deadzone, eff.brake.saturation,
      eff.brake.sensitivity, eff.brake.damping,
      g_brake_actions.load(std::memory_order_relaxed),
      g_brake_applied.load(std::memory_order_relaxed));
}

}  // namespace n09

REX_HOOK_RAW(sub_828C5E18) {  // XamInputGetCapabilities(user, flags, caps_out)
  const u32 caps_va = ctx.r5.u32;
  __imp__sub_828C5E18(ctx, base);
  if (ctx.r3.u32 == 0u && caps_va != 0u) {
    if (n09::GetEffectiveProfile().force_wheel) {
      REX_STORE_U8(caps_va + 1u, 2u);  // XINPUT_DEVSUBTYPE_WHEEL (leave Flags untouched)
      n09::g_wheel_caps_forced.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

REX_HOOK_RAW(sub_8224D0F8) {  // IsWheel(user)
  if (n09::GetEffectiveProfile().force_wheel) {
    ctx.r3.u64 = 1u;
    return;
  }
  __imp__sub_8224D0F8(ctx, base);
}

REX_HOOK_RAW(sub_828C5E20) {  // XamInputGetState(user, state_out)
  const u32 user = ctx.r3.u32;
  const u32 state_va = ctx.r4.u32;
  __imp__sub_828C5E20(ctx, base);
  if (user < 4u) {
    if (ctx.r3.u32 == 0u && state_va != 0u) {
      // Passive capture only — keep menu navigation on the stock 24% deadzone.
      const i16 raw_lx = static_cast<i16>(REX_LOAD_U16(state_va + 8u));
      n09::g_raw_lx[user].store(raw_lx, std::memory_order_relaxed);
      n09::g_states_captured.fetch_add(1, std::memory_order_relaxed);
    } else {
      n09::g_raw_lx[user].store(0, std::memory_order_relaxed);
    }
  }
}

REX_HOOK_RAW(sub_828C5E30) {  // XInputSetState(user=r3, vib_ptr=r4)
  const u32 vib_va = ctx.r4.u32;
  const f32 scale = n09::GetEffectiveProfile().vibration_scale;
  if (vib_va != 0u && std::fabs(scale - 1.0f) > 0.001f) {
    const u16 orig_left = REX_LOAD_U16(vib_va + 0u);
    const u16 orig_right = REX_LOAD_U16(vib_va + 2u);
    const u16 scaled_left =
        static_cast<u16>(std::clamp(static_cast<i32>(std::lround(orig_left * scale)), 0, 65535));
    const u16 scaled_right =
        static_cast<u16>(std::clamp(static_cast<i32>(std::lround(orig_right * scale)), 0, 65535));
    REX_STORE_U16(vib_va + 0u, scaled_left);
    REX_STORE_U16(vib_va + 2u, scaled_right);
    __imp__sub_828C5E30(ctx, base);
    REX_STORE_U16(vib_va + 0u, orig_left);
    REX_STORE_U16(vib_va + 2u, orig_right);
    n09::g_vibration_scaled.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  __imp__sub_828C5E30(ctx, base);
}

REX_HOOK_RAW(sub_8224EED8) {  // HandleDrivingAction(action_id=r3, user=r4, value=f1)
  const u32 action_id = ctx.r3.u32;
  const u32 user = ctx.r4.u32;
  if (user >= 4u) {
    __imp__sub_8224EED8(ctx, base);
    return;
  }

  if (action_id == n09::kActionSteer) {
    const n09::ControllerProfile eff = n09::GetEffectiveProfile();
    if (!eff.steer.active) {
      __imp__sub_8224EED8(ctx, base);
      return;
    }

    float raw_x = std::clamp(
        static_cast<float>(n09::g_raw_lx[user].load(std::memory_order_relaxed)) / 32767.0f,
        -1.0f, 1.0f);
    // Fallback for non-LX bindings (keyboard, D-pad, or remapped axes).
    if (std::fabs(raw_x) <= eff.steer.deadzone && std::fabs(ctx.f1.f64) > 0.001) {
      raw_x = std::clamp(static_cast<float>(ctx.f1.f64), -1.0f, 1.0f);
    }

    const f32 target_steer = n09::ShapeSignedAxis(raw_x, eff.steer);
    ctx.f1.f64 = static_cast<double>(target_steer);

    // Temporarily neutralize NASCAR 09's internal Linearity * exp_scale curve.
    n09::GuestFloatGuard pad_exp_guard(base, n09::kAddrGamepadExpScale, 1.0f);
    n09::GuestFloatGuard wheel_exp_guard(base, n09::kAddrWheelExpScale, 1.0f);

    const u32 mgr_ptr = REX_LOAD_U32(n09::kAddrSettingsMgrPtr);
    const u32 settings_ptr =
        (mgr_ptr != 0u) ? REX_LOAD_U32(mgr_ptr + n09::kSettingsMgrSubOffset) : 0u;
    const u32 lin_addr =
        (settings_ptr != 0u) ? (settings_ptr + n09::kInGameLinearityOffset) : 0u;
    if (lin_addr != 0u) {
      n09::g_last_ingame_linearity.store(
          std::bit_cast<f32>(REX_LOAD_U32(lin_addr)), std::memory_order_relaxed);
    }
    n09::GuestFloatGuard ingame_lin_guard(base, lin_addr, 1.0f);

    const n09::ActiveAxisBridge next_bridge{
        true, user, target_steer, eff.steer.damping, eff.force_wheel};
    n09::BridgeGuard bridge_guard(n09::t_steer_bridge, next_bridge);

    n09::g_steer_actions.fetch_add(1, std::memory_order_relaxed);
    __imp__sub_8224EED8(ctx, base);
    return;
  }

  if (action_id == n09::kActionThrottle) {
    const n09::ControllerProfile eff = n09::GetEffectiveProfile();
    if (!eff.throttle.active) {
      __imp__sub_8224EED8(ctx, base);
      return;
    }

    const f32 target_t =
        n09::ShapeUnsignedAxis(static_cast<f32>(ctx.f1.f64), eff.throttle);
    ctx.f1.f64 = static_cast<double>(target_t);

    n09::GuestFloatGuard throttle_exp_guard(base, n09::kAddrThrottleExp, 1.0f);
    const bool is_analog = n09::IsAxisAnalog(base, user, n09::kConfigThrottleAnalogOffset);
    const n09::ActiveAxisBridge next_bridge{
        is_analog, user, target_t, eff.throttle.damping, eff.force_wheel};
    n09::BridgeGuard bridge_guard(n09::t_throttle_bridge, next_bridge);

    n09::g_throttle_actions.fetch_add(1, std::memory_order_relaxed);
    __imp__sub_8224EED8(ctx, base);
    return;
  }

  if (action_id == n09::kActionBrake) {
    const n09::ControllerProfile eff = n09::GetEffectiveProfile();
    if (!eff.brake.active) {
      __imp__sub_8224EED8(ctx, base);
      return;
    }

    const f32 target_b = n09::ShapeUnsignedAxis(static_cast<f32>(ctx.f1.f64), eff.brake);
    ctx.f1.f64 = static_cast<double>(target_b);

    n09::GuestFloatGuard brake_exp_guard(base, n09::kAddrBrakeExp, 1.0f);
    const bool is_analog = n09::IsAxisAnalog(base, user, n09::kConfigBrakeAnalogOffset);
    const n09::ActiveAxisBridge next_bridge{
        is_analog, user, target_b, eff.brake.damping, eff.force_wheel};
    n09::BridgeGuard bridge_guard(n09::t_brake_bridge, next_bridge);

    n09::g_brake_actions.fetch_add(1, std::memory_order_relaxed);
    __imp__sub_8224EED8(ctx, base);
    return;
  }

  __imp__sub_8224EED8(ctx, base);
}

REX_HOOK_RAW(sub_8224A598) {  // SetThrottle(user=r3, value=f1)
  if (n09::t_throttle_bridge.active && ctx.r3.u32 == n09::t_throttle_bridge.user) {
    if (!n09::t_throttle_bridge.force_wheel && n09::t_throttle_bridge.damping < 1.0f) {
      const float damped = std::clamp(static_cast<float>(ctx.f1.f64), 0.0f, 1.0f);
      const float d = std::clamp(n09::t_throttle_bridge.damping, 0.0f, 1.0f);
      const float blended = std::clamp(
          n09::t_throttle_bridge.target * (1.0f - d) + damped * d, 0.0f, 1.0f);
      ctx.f1.f64 = static_cast<double>(blended);
    }
    n09::g_throttle_applied.fetch_add(1, std::memory_order_relaxed);
  }
  __imp__sub_8224A598(ctx, base);
}

REX_HOOK_RAW(sub_8224A5F0) {  // SetBrake(user=r3, value=f1)
  if (n09::t_brake_bridge.active && ctx.r3.u32 == n09::t_brake_bridge.user) {
    if (!n09::t_brake_bridge.force_wheel && n09::t_brake_bridge.damping < 1.0f) {
      const float damped = std::clamp(static_cast<float>(ctx.f1.f64), 0.0f, 1.0f);
      const float d = std::clamp(n09::t_brake_bridge.damping, 0.0f, 1.0f);
      const float blended = std::clamp(
          n09::t_brake_bridge.target * (1.0f - d) + damped * d, 0.0f, 1.0f);
      ctx.f1.f64 = static_cast<double>(blended);
    }
    n09::g_brake_applied.fetch_add(1, std::memory_order_relaxed);
  }
  __imp__sub_8224A5F0(ctx, base);
}

REX_HOOK_RAW(sub_8224A648) {  // SetSteering(user=r3, value=f1)
  if (n09::t_steer_bridge.active && ctx.r3.u32 == n09::t_steer_bridge.user) {
    if (!n09::t_steer_bridge.force_wheel && n09::t_steer_bridge.damping < 1.0f) {
      const float damped = std::clamp(static_cast<float>(ctx.f1.f64), -1.0f, 1.0f);
      const float d = std::clamp(n09::t_steer_bridge.damping, 0.0f, 1.0f);
      const float blended = std::clamp(
          n09::t_steer_bridge.target * (1.0f - d) + damped * d, -1.0f, 1.0f);
      ctx.f1.f64 = static_cast<double>(blended);
    }
    n09::g_steer_applied.fetch_add(1, std::memory_order_relaxed);
  }
  __imp__sub_8224A648(ctx, base);
}
