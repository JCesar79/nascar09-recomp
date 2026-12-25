// nascar09 - Phase 2 runtime settings and shared native-lift controls.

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

// Shutdown/unload diagnostics implemented by each subsystem hook TU.
void LogIoStats();
void LogVideoStats();
void LogAudioDspStats();

class N09Settings : public rex::SettingOwner {
 public:
  N09Settings() : rex::SettingOwner("nascar09") {}

  REX_SETTING(bool, native_crt_math, true, "Use native x86-64 CRT, string, and math hooks");
  REX_SETTING(bool, native_inflate, true, "Use native EA RefPack and zlib inflate");
  REX_SETTING(bool, native_vp6, true, "Use native EA VP6 video decoder");
  REX_SETTING(bool, native_rwac_dsp, true,
              "Use native AVX2/FMA RWAudioCore DSP and codec kernels");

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
  }
};

}  // namespace n09
