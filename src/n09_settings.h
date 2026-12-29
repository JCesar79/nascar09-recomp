// nascar09 - Phase 2 & 3 runtime settings and shared native-lift controls.

#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/setting.h>
#include <rex/utility.h>

namespace n09 {

enum class InputPreset : i32 {
  kDefault = 0,
  kGamepadPrecision = 1,
  kGamepadSmooth = 2,
  kWheel270 = 3,
  kWheel540 = 4,
  kWheel900 = 5,
};

inline bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

inline f32 ParseFixedAspectRatio(std::string_view text) noexcept {
  if (EqualsIgnoreCase(text, "4:3")) return 4.0f / 3.0f;
  if (EqualsIgnoreCase(text, "5:4")) return 5.0f / 4.0f;
  if (EqualsIgnoreCase(text, "3:2")) return 3.0f / 2.0f;
  if (EqualsIgnoreCase(text, "16:10")) return 16.0f / 10.0f;
  if (EqualsIgnoreCase(text, "16:9")) return 16.0f / 9.0f;
  if (EqualsIgnoreCase(text, "21:9")) return 21.0f / 9.0f;
  if (EqualsIgnoreCase(text, "32:9")) return 32.0f / 9.0f;
  const size_t colon = text.find(':');
  if (colon != std::string_view::npos) {
    try {
      const double w = std::stod(std::string(text.substr(0, colon)));
      const double h = std::stod(std::string(text.substr(colon + 1)));
      if (std::isfinite(w) && std::isfinite(h) && w > 0.0 && h > 0.0) {
        return std::clamp(static_cast<f32>(w / h), 1.0f, 4.0f);
      }
    } catch (...) {
    }
    return 0.0f;
  }
  try {
    const double val = std::stod(std::string(text));
    if (std::isfinite(val) && val >= 1.0 && val <= 4.0) {
      return static_cast<f32>(val);
    }
  } catch (...) {
  }
  return 0.0f;
}

inline f32 ParseAspectRatioSetting(std::string_view text, bool* is_auto_out = nullptr) noexcept {
  if (text.empty() || EqualsIgnoreCase(text, "auto")) {
    if (is_auto_out) *is_auto_out = true;
    return 0.0f;
  }
  if (is_auto_out) *is_auto_out = false;
  if (EqualsIgnoreCase(text, "stretch")) {
    return 0.0f;
  }
  return ParseFixedAspectRatio(text);
}

inline InputPreset ParseInputPreset(std::string_view text) noexcept {
  if (EqualsIgnoreCase(text, "gamepad_precision")) return InputPreset::kGamepadPrecision;
  if (EqualsIgnoreCase(text, "gamepad_smooth")) return InputPreset::kGamepadSmooth;
  if (EqualsIgnoreCase(text, "wheel_270")) return InputPreset::kWheel270;
  if (EqualsIgnoreCase(text, "wheel_540")) return InputPreset::kWheel540;
  if (EqualsIgnoreCase(text, "wheel_900")) return InputPreset::kWheel900;
  return InputPreset::kDefault;
}

inline const char* InputPresetName(InputPreset p) noexcept {
  switch (p) {
    case InputPreset::kGamepadPrecision: return "gamepad_precision";
    case InputPreset::kGamepadSmooth: return "gamepad_smooth";
    case InputPreset::kWheel270: return "wheel_270";
    case InputPreset::kWheel540: return "wheel_540";
    case InputPreset::kWheel900: return "wheel_900";
    default: return "default";
  }
}

enum class AiPreset : i32 {
  kStock = 0,
  kEnhanced = 1,
  kSimulation = 2,
};

enum class AiRubberBandingMode : i32 {
  kOff = 0,
  kMild = 1,
  kStock = 2,
};

inline AiPreset ParseAiPreset(std::string_view text) noexcept {
  if (EqualsIgnoreCase(text, "stock")) return AiPreset::kStock;
  if (EqualsIgnoreCase(text, "simulation")) return AiPreset::kSimulation;
  return AiPreset::kEnhanced;
}

inline AiRubberBandingMode ParseAiRubberBanding(std::string_view text) noexcept {
  if (EqualsIgnoreCase(text, "mild")) return AiRubberBandingMode::kMild;
  if (EqualsIgnoreCase(text, "stock")) return AiRubberBandingMode::kStock;
  return AiRubberBandingMode::kOff;
}

inline const char* AiPresetName(AiPreset p) noexcept {
  switch (p) {
    case AiPreset::kStock: return "stock";
    case AiPreset::kSimulation: return "simulation";
    default: return "enhanced";
  }
}

inline const char* AiRubberBandingName(AiRubberBandingMode m) noexcept {
  switch (m) {
    case AiRubberBandingMode::kMild: return "mild";
    case AiRubberBandingMode::kStock: return "stock";
    default: return "off";
  }
}

// Hot-path lock-free mirrors synced via N09Settings::BindAtomics().
inline std::atomic<bool> g_native_crt_math{true};
inline std::atomic<bool> g_native_inflate{true};
inline std::atomic<bool> g_native_vp6{true};
inline std::atomic<bool> g_native_rwac_dsp{true};
inline std::atomic<bool> g_spin_pauses{true};
inline std::atomic<bool> g_smart_frame_wait{true};
inline std::atomic<bool> g_native_threading{true};
inline std::atomic<bool> g_native_job_sync{true};
inline std::atomic<bool> g_hdr_lum_stabilize{true};
inline std::atomic<bool> g_targeted_hdr_readback{true};
inline std::atomic<bool> g_shader_precompile{true};
inline std::atomic<i32> g_render_fps{60};
inline std::atomic<bool> g_ui_60fps{true};
inline std::atomic<bool> g_apt_quit_menu{true};
inline std::atomic<bool> g_aspect_ratio_auto{true};
inline std::atomic<f32> g_aspect_ratio_override{0.0f};
inline std::atomic<i32> g_input_preset{static_cast<i32>(InputPreset::kDefault)};
inline std::atomic<f32> g_steering_linearity{0.0f};
inline std::atomic<f32> g_steering_deadzone{-1.0f};
inline std::atomic<f32> g_steering_gain{0.0f};
inline std::atomic<f32> g_steering_damping{-1.0f};
inline std::atomic<f32> g_steering_saturation{0.0f};
inline std::atomic<f32> g_steering_sensitivity{0.0f};
inline std::atomic<f32> g_throttle_linearity{0.0f};
inline std::atomic<f32> g_throttle_deadzone{-1.0f};
inline std::atomic<f32> g_throttle_saturation{0.0f};
inline std::atomic<f32> g_throttle_sensitivity{0.0f};
inline std::atomic<f32> g_throttle_damping{-1.0f};
inline std::atomic<f32> g_brake_linearity{0.0f};
inline std::atomic<f32> g_brake_deadzone{-1.0f};
inline std::atomic<f32> g_brake_saturation{0.0f};
inline std::atomic<f32> g_brake_sensitivity{0.0f};
inline std::atomic<f32> g_brake_damping{-1.0f};
inline std::atomic<f32> g_vibration_scale{-1.0f};
inline std::atomic<bool> g_force_wheel_mode{false};
inline std::atomic<i32> g_ai_preset{static_cast<i32>(AiPreset::kEnhanced)};
inline std::atomic<i32> g_ai_rubber_banding{static_cast<i32>(AiRubberBandingMode::kOff)};
inline std::atomic<bool> g_ai_bugfixes{true};
inline std::atomic<bool> g_ai_racecraft{true};
inline std::atomic<bool> g_ai_controls{true};
inline std::atomic<bool> g_ai_fair_physics{true};
inline std::atomic<bool> g_ai_strategy{true};

// Profile name & custom avatar accessors (thread-safe; avoids changing internal save folder).
void SetProfileName(std::string name);
std::string GetProfileName();
void SetProfileAvatar(std::string path);
std::string GetProfileAvatar();

// Clean host shutdown hook wired from Nascar09App::OnTitleLaunch.
void SetQuitCallback(std::function<void()> cb);
void RequestCleanQuit();

// Shutdown/unload diagnostics implemented by each subsystem hook TU.
void LogIoStats();
void LogVideoStats();
void LogAudioDspStats();
void LogThreadingStats();
void LogGraphicsStats();
void LogInputStats();
void LogProfileStats();
void LogAiStats();

class N09Settings : public rex::SettingOwner {
 public:
  N09Settings() : rex::SettingOwner("nascar09") {}

  REX_SETTING(bool, native_crt_math, true, "Use native x86-64 CRT, string, and math hooks");
  REX_SETTING(bool, native_inflate, true, "Use native EA RefPack and zlib inflate");
  REX_SETTING(bool, native_vp6, true, "Use native EA VP6 video decoder");
  REX_SETTING(bool, native_rwac_dsp, true,
              "Use native AVX2/FMA RWAudioCore DSP and codec kernels");
  REX_SETTING(bool, spin_pauses, true, "Emit _mm_pause in PPC db16cyc spin loops");
  REX_SETTING(bool, smart_frame_wait, true,
              "Use high-res waitable timer in FixedTimestepThread::IsReadyToStep");
  REX_SETTING(bool, native_threading, true,
              "Use native EA::Thread mutex, yield, QPC clock, and OnLoad priority",
              rex::kLockedInGame);
  REX_SETTING(bool, native_job_sync, true,
              "Use Win32 WaitOnAddress for Job Manager worker threads", rex::kLockedInGame);
  REX_SETTING(bool, hdr_lum_stabilize, true,
              "Stabilize native HDR luminance readback (fixes readback_resolve=fast flicker)");
  REX_SETTING(bool, targeted_hdr_readback, true,
              "Restrict Xenos resolve readback to the HDR luminance texture only (targeted luminance-only)");
  REX_SETTING(bool, shader_precompile, true,
              "Reconstruct shareable Xenos shader cache from game files and seed pipeline manifests at startup");
  REX_SETTING(i32, render_fps, 60,
              "Target RenderLoop FPS (0 = unlocked, 30 = retail, 60+ = interpolated high FPS)",
              rex::Range{0, 1000});
  REX_SETTING(bool, ui_60fps, true,
              "Decouple EA Apt UI updates to 60 Hz via mid-tick updates when render_fps > 30 or unlocked");
  REX_SETTING(bool, apt_quit_menu, true,
              "Relabel Main Menu Xbox LIVE Marketplace to Quit to Desktop and exit cleanly");
  REX_SETTING(std::string, aspect_ratio, "auto",
              "3D/HUD aspect ratio override (auto, 16:9, 16:10, 21:9, 32:9, 4:3, 3:2, 5:4, or W:H)");
  REX_SETTING(std::string, input_preset, "default",
              "Controller/wheel preset (default, gamepad_precision, gamepad_smooth, wheel_270, wheel_540, wheel_900)");
  REX_SETTING(f64, steering_linearity, 0.0,
              "Steering response curve exponent (0 = preset default, 1.0 = linear, >1.0 = softer center)",
              rex::Range{0.0, 4.0});
  REX_SETTING(f64, steering_deadzone, -1.0,
              "Inner steering deadzone fraction (-1 = preset default, 0.0..0.5)",
              rex::Range{-1.0, 0.5});
  REX_SETTING(f64, steering_gain, 0.0,
              "Steering sensitivity gain multiplier (0 = preset default, e.g. 3.33 for 900 deg wheel)",
              rex::Range{0.0, 5.0});
  REX_SETTING(f64, steering_damping, -1.0,
              "Gamepad speed-sensitive steering damper blend (-1 = preset default, 0.0 = direct unfiltered, 1.0 = full retail damper)",
              rex::Range{-1.0, 1.0});
  REX_SETTING(f64, steering_saturation, 0.0,
              "Outer steering saturation fraction (0 = preset default 1.0, 0.1..1.0; e.g. 0.85 hits full lock at 85% deflection)",
              rex::Range{0.0, 1.0});
  REX_SETTING(f64, steering_sensitivity, 0.0,
              "Overall steering sensitivity / turn-in multiplier (0 = preset default, 0.1..3.0)",
              rex::Range{0.0, 3.0});
  REX_SETTING(f64, throttle_linearity, 0.0,
              "Throttle response curve exponent (0 = preset default, 1.0 = linear, >1.0 = smoother modulation)",
              rex::Range{0.0, 4.0});
  REX_SETTING(f64, throttle_deadzone, -1.0,
              "Inner throttle deadzone fraction (-1 = preset default, 0.0..0.5)",
              rex::Range{-1.0, 0.5});
  REX_SETTING(f64, throttle_saturation, 0.0,
              "Outer throttle saturation fraction (0 = preset default, 0.1..1.0; reaches 100% throttle early)",
              rex::Range{0.0, 1.0});
  REX_SETTING(f64, throttle_sensitivity, 0.0,
              "Throttle sensitivity multiplier (0 = preset default, 0.1..3.0)",
              rex::Range{0.0, 3.0});
  REX_SETTING(f64, throttle_damping, -1.0,
              "Gamepad throttle damper blend (-1 = preset default, 0.0 = direct instant, 1.0 = full retail damper)",
              rex::Range{-1.0, 1.0});
  REX_SETTING(f64, brake_linearity, 0.0,
              "Brake response curve exponent (0 = preset default, 1.0 = linear, >1.0 = finer trail-braking)",
              rex::Range{0.0, 4.0});
  REX_SETTING(f64, brake_deadzone, -1.0,
              "Inner brake deadzone fraction (-1 = preset default, 0.0..0.5)",
              rex::Range{-1.0, 0.5});
  REX_SETTING(f64, brake_saturation, 0.0,
              "Outer brake saturation fraction (0 = preset default, 0.1..1.0; useful for stiff pedals)",
              rex::Range{0.0, 1.0});
  REX_SETTING(f64, brake_sensitivity, 0.0,
              "Brake sensitivity multiplier (0 = preset default, 0.1..3.0)",
              rex::Range{0.0, 3.0});
  REX_SETTING(f64, brake_damping, -1.0,
              "Gamepad brake damper blend (-1 = preset default, 0.0 = direct instant, 1.0 = full retail damper)",
              rex::Range{-1.0, 1.0});
  REX_SETTING(f64, vibration_scale, -1.0,
              "Controller vibration intensity multiplier (-1 = preset default 1.0, 0.0 = off, 0.0..2.0)",
              rex::Range{-1.0, 2.0});
  REX_SETTING(bool, force_wheel_mode, false,
              "Force XINPUT_DEVSUBTYPE_WHEEL (0x02) regardless of input_preset");
  REX_SETTING(std::string, profile_name, "",
              "Custom in-game driver / Xbox Live gamertag (max 15 ASCII chars; empty = default 'User')");
  REX_SETTING(std::string, profile_avatar, "",
              "Path to custom PNG/JPG/BMP gamerpic avatar image (center-cropped to 64x64; empty = default)");
  REX_SETTING(std::string, ai_preset, "enhanced",
              "AI overhaul preset (stock, enhanced, simulation)");
  REX_SETTING(std::string, ai_rubber_banding, "off",
              "AI rubber-banding mode (off, mild, stock)");
  REX_SETTING(bool, ai_bugfixes, true,
              "Enable Phase 1 retail AI bug fixes and 43-car threat scanning");
  REX_SETTING(bool, ai_racecraft, true,
              "Enable Phase 2 retail AI racecraft expansion (groove blender, drafting, dormant OP_* states)");
  REX_SETTING(bool, ai_controls, true,
              "Enable Phase 3 retail AI controls, caution/pit awareness, and spin recovery");
  REX_SETTING(bool, ai_fair_physics, true,
              "Enable Phase 4 fair AI tire wear falloff and balanced high-difficulty physics");
  REX_SETTING(bool, ai_strategy, true,
              "Enable Phase 5 pit strategy, 2-tire/splash stops, staggered pit cycles, split cautions, live qualifying rating & driver mistakes");

  void BindAtomics(std::vector<rex::ScopeGuard>& guards) {
    guards.push_back(native_crt_math.Bind([](const bool& v) {
      g_native_crt_math.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(native_inflate.Bind([](const bool& v) {
      g_native_inflate.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(native_vp6.Bind([](const bool& v) {
      g_native_vp6.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(native_rwac_dsp.Bind([](const bool& v) {
      g_native_rwac_dsp.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(spin_pauses.Bind([](const bool& v) {
      g_spin_pauses.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(smart_frame_wait.Bind([](const bool& v) {
      g_smart_frame_wait.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(native_threading.Bind([](const bool& v) {
      g_native_threading.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(native_job_sync.Bind([](const bool& v) {
      g_native_job_sync.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(hdr_lum_stabilize.Bind([](const bool& v) {
      g_hdr_lum_stabilize.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(targeted_hdr_readback.Bind([](const bool& v) {
      g_targeted_hdr_readback.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(shader_precompile.Bind([](const bool& v) {
      g_shader_precompile.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(render_fps.Bind([](const i32& v) {
      g_render_fps.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(ui_60fps.Bind([](const bool& v) {
      g_ui_60fps.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(apt_quit_menu.Bind([](const bool& v) {
      g_apt_quit_menu.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(aspect_ratio.Bind([](const std::string& v) {
      bool is_auto = false;
      const f32 ratio = ParseAspectRatioSetting(v, &is_auto);
      g_aspect_ratio_auto.store(is_auto, std::memory_order_relaxed);
      if (!is_auto) {
        g_aspect_ratio_override.store(ratio, std::memory_order_relaxed);
      }
    }));
    guards.push_back(input_preset.Bind([](const std::string& v) {
      g_input_preset.store(static_cast<i32>(ParseInputPreset(v)), std::memory_order_relaxed);
    }));
    guards.push_back(steering_linearity.Bind([](const f64& v) {
      g_steering_linearity.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(steering_deadzone.Bind([](const f64& v) {
      g_steering_deadzone.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(steering_gain.Bind([](const f64& v) {
      g_steering_gain.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(steering_damping.Bind([](const f64& v) {
      g_steering_damping.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(steering_saturation.Bind([](const f64& v) {
      g_steering_saturation.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(steering_sensitivity.Bind([](const f64& v) {
      g_steering_sensitivity.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(throttle_linearity.Bind([](const f64& v) {
      g_throttle_linearity.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(throttle_deadzone.Bind([](const f64& v) {
      g_throttle_deadzone.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(throttle_saturation.Bind([](const f64& v) {
      g_throttle_saturation.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(throttle_sensitivity.Bind([](const f64& v) {
      g_throttle_sensitivity.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(throttle_damping.Bind([](const f64& v) {
      g_throttle_damping.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(brake_linearity.Bind([](const f64& v) {
      g_brake_linearity.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(brake_deadzone.Bind([](const f64& v) {
      g_brake_deadzone.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(brake_saturation.Bind([](const f64& v) {
      g_brake_saturation.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(brake_sensitivity.Bind([](const f64& v) {
      g_brake_sensitivity.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(brake_damping.Bind([](const f64& v) {
      g_brake_damping.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(vibration_scale.Bind([](const f64& v) {
      g_vibration_scale.store(static_cast<f32>(v), std::memory_order_relaxed);
    }));
    guards.push_back(force_wheel_mode.Bind([](const bool& v) {
      g_force_wheel_mode.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(profile_name.Bind([](const std::string& v) {
      SetProfileName(v);
    }));
    guards.push_back(profile_avatar.Bind([](const std::string& v) {
      SetProfileAvatar(v);
    }));
    guards.push_back(ai_preset.Bind([](const std::string& v) {
      g_ai_preset.store(static_cast<i32>(ParseAiPreset(v)), std::memory_order_relaxed);
    }));
    guards.push_back(ai_rubber_banding.Bind([](const std::string& v) {
      g_ai_rubber_banding.store(static_cast<i32>(ParseAiRubberBanding(v)),
                                std::memory_order_relaxed);
    }));
    guards.push_back(ai_bugfixes.Bind([](const bool& v) {
      g_ai_bugfixes.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(ai_racecraft.Bind([](const bool& v) {
      g_ai_racecraft.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(ai_controls.Bind([](const bool& v) {
      g_ai_controls.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(ai_fair_physics.Bind([](const bool& v) {
      g_ai_fair_physics.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(ai_strategy.Bind([](const bool& v) {
      g_ai_strategy.store(v, std::memory_order_relaxed);
    }));
  }
};

}  // namespace n09
