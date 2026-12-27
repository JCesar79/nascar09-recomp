// nascar09 - Phase 2 & 3 runtime settings and shared native-lift controls.

#pragma once

#include <atomic>
#include <vector>

#include <rex/setting.h>
#include <rex/utility.h>

namespace n09 {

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
inline std::atomic<i32> g_render_fps{60};
inline std::atomic<bool> g_ui_60fps{true};

// Shutdown/unload diagnostics implemented by each subsystem hook TU.
void LogIoStats();
void LogVideoStats();
void LogAudioDspStats();
void LogThreadingStats();
void LogGraphicsStats();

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
  REX_SETTING(i32, render_fps, 60,
              "Target RenderLoop FPS (0 = unlocked, 30 = retail, 60+ = interpolated high FPS)",
              rex::Range{0, 1000});
  REX_SETTING(bool, ui_60fps, true,
              "Decouple EA Apt UI updates to 60 Hz via mid-tick updates when render_fps > 30 or unlocked");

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
    guards.push_back(render_fps.Bind([](const i32& v) {
      g_render_fps.store(v, std::memory_order_relaxed);
    }));
    guards.push_back(ui_60fps.Bind([](const bool& v) {
      g_ui_60fps.store(v, std::memory_order_relaxed);
    }));
  }
};

}  // namespace n09
