// nascar09 - Phase 3B: Spin-Loop Pauses, High-Res Frame Wait, Native EA::Thread Sync,
// and Win32 WaitOnAddress Job Manager.

#include "generated/default/nascar09_funcs.h"
#include "n09_settings.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <immintrin.h>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <rex/logging/log_category.h>
#include <rex/ppc/midasm.h>
#include <rex/settings_registry.h>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace n09 {
namespace {

std::atomic<u64> g_smart_waits{0};
std::atomic<u64> g_adaptive_yields{0};
std::atomic<u64> g_mutex_locks{0};
std::atomic<u64> g_jobs_executed{0};
std::atomic<u64> g_gpu_fence_sleeps{0};
std::atomic<u32> g_d3d_device_va{0};
std::atomic<u32> g_render_loop_va{0};
std::atomic<i32> g_applied_render_fps{-1};
std::atomic<u32> g_sim_loop_va{0};
std::atomic<u32> g_ui_delay_loop_va{0};
std::atomic<u64> g_render_steps{0};
std::atomic<u64> g_render_first_ns{0};
std::atomic<u64> g_render_last_ns{0};
std::atomic<u64> g_ui_mid_ticks{0};
std::atomic<u64> g_snap_interp{0};
std::atomic<u64> g_snap_clamp{0};
std::atomic<u64> g_snap_miss{0};

thread_local bool t_mid_fired_this_cycle = false;
thread_local bool t_apt_mid_done = false;
thread_local bool t_hud_mid_done = false;
thread_local bool t_in_ui_mid_tick = false;
thread_local double t_apt_ms_accum = 0.0;
thread_local double t_hud_ms_accum = 0.0;
thread_local u64 t_last_apt_ns = 0;
thread_local u64 t_last_hud_ns = 0;

constexpr u32 DesiredPresentInterval(i32 render_fps) noexcept {
  if (render_fps == 30) {
    return 2u;  // D3DPRESENT_INTERVAL_TWO (30 Hz)
  }
  if (render_fps >= 1 && render_fps <= 60) {
    return 1u;  // D3DPRESENT_INTERVAL_ONE (60 Hz)
  }
  return 0x80000000u;  // D3DPRESENT_INTERVAL_IMMEDIATE (unlocked / >60)
}

void ApplyRenderLoopFps(u8* base, u32 obj, i32 fps) noexcept {
  fps = std::clamp(fps, 0, 1000);
  const f32 fps_f = (fps <= 0) ? 1000.0f : static_cast<f32>(fps);
  const i64 target_ns =
      (fps <= 0) ? 0LL : static_cast<i64>(1'000'000'000.0 / static_cast<double>(fps) + 0.5);
  const i64 max_step_ns = target_ns * 3LL;
  REX_STORE_U32(obj + 68u, std::bit_cast<u32>(fps_f));
  REX_STORE_U64(obj + 80u, static_cast<u64>(target_ns));
  REX_STORE_U64(obj + 96u, static_cast<u64>(max_step_ns));
  if (target_ns == 0 && static_cast<i64>(REX_LOAD_U64(obj + 120u)) > 0) {
    REX_STORE_U64(obj + 120u, 0ull);
  }
  g_applied_render_fps.store(fps, std::memory_order_relaxed);
  const u32 interval = DesiredPresentInterval(fps);
  const u32 dev = g_d3d_device_va.load(std::memory_order_acquire);
  if (dev != 0u) {
    REX_STORE_U32(dev + 13596u, interval);
  }
  const std::string vblank_str =
      (fps <= 0) ? "1000" : ((fps > 60) ? std::to_string(fps) : "0");
  auto res = REX_SETTINGS().SetText(rex::SettingLayer::kTitle, "gpu.vblank_rate", vblank_str);
  if (!res) {
    REXLOG_WARN("[FPS] Failed to set gpu.vblank_rate={}: {}", vblank_str,
                res.error().GetDescription());
  }
  REXLOG_INFO(
      "[FPS] RenderLoop (0x{:08X}) target_fps={} target_ns={} vblank_rate={} "
      "present_interval=0x{:X}",
      obj, fps, target_ns, vblank_str, interval);
}

inline bool ShouldUseUiMidTick(u32 obj) noexcept {
  if (!g_ui_60fps.load(std::memory_order_relaxed)) {
    return false;
  }
  const i32 rfps = g_render_fps.load(std::memory_order_relaxed);
  if (rfps > 0 && rfps <= 30) {
    return false;
  }
  if (obj == g_sim_loop_va.load(std::memory_order_acquire) ||
      obj == g_ui_delay_loop_va.load(std::memory_order_acquire)) {
    return true;
  }
  return false;
}

inline void InvokeAptUiUpdate(PPCContext& ctx, u8* base) {
  double dt = ctx.f1.f64;
  if (!t_in_ui_mid_tick && t_apt_mid_done) {
    dt *= 0.5;
    t_apt_mid_done = false;
  }
  const bool high_rate = t_in_ui_mid_tick || dt < 0.025;
  if (high_rate) {
    t_apt_ms_accum = std::clamp(t_apt_ms_accum + dt * 960.0, 0.0, 64.0);
    const int ms = std::clamp(static_cast<int>(std::floor(t_apt_ms_accum)), 0, 32);
    t_apt_ms_accum -= static_cast<double>(ms);
    ctx.f1.f64 = (static_cast<double>(ms) + 0.01) * 0.001;
  } else {
    t_apt_ms_accum = 0.0;
    ctx.f1.f64 = dt;
  }
  __imp__sub_822EE788(ctx, base);
}

inline void InvokeHudUiUpdate(PPCContext& ctx, u8* base) {
  double dt = ctx.f1.f64;
  if (!t_in_ui_mid_tick && t_hud_mid_done) {
    dt *= 0.5;
    t_hud_mid_done = false;
  }
  if (t_in_ui_mid_tick || dt < 0.025) {
    t_hud_ms_accum = std::clamp(t_hud_ms_accum + dt * 1000.0, 0.0, 200.0);
    const int ms = std::clamp(static_cast<int>(std::floor(t_hud_ms_accum)), 0, 100);
    t_hud_ms_accum -= static_cast<double>(ms);
    ctx.f1.f64 = (static_cast<double>(ms) + 0.01) * 0.001;
  } else {
    t_hud_ms_accum = 0.0;
    ctx.f1.f64 = dt;
  }
  __imp__sub_821F71C8(ctx, base);
}

alignas(64) std::atomic<u32> g_job_epoch{0};

inline void WakeJobWorkers() noexcept {
  g_job_epoch.fetch_add(1, std::memory_order_release);
  WakeByAddressAll(&g_job_epoch);
}

struct QpcState {
  i64 freq = 0;
  i64 start = 0;

  QpcState() noexcept {
    LARGE_INTEGER f{};
    LARGE_INTEGER s{};
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&s);
    freq = (f.QuadPart > 0) ? f.QuadPart : 1;
    start = s.QuadPart;
  }
};

const QpcState& GetQpcState() noexcept {
  static const QpcState kState;
  return kState;
}

inline u64 QueryHostMonotonicNs() noexcept {
  const auto& st = GetQpcState();
  LARGE_INTEGER now{};
  QueryPerformanceCounter(&now);
  const i64 delta = now.QuadPart - st.start;
  if (delta <= 0) {
    return 1'000'000ull;
  }
  const u64 udelta = static_cast<u64>(delta);
  const u64 ufreq = static_cast<u64>(st.freq);
  const u64 sec = udelta / ufreq;
  const u64 rem = udelta % ufreq;
  return sec * 1'000'000'000ull + (rem * 1'000'000'000ull) / ufreq + 1'000'000ull;
}

inline void SleepHighResNs(i64 ns) noexcept {
  if (ns <= 0) {
    return;
  }
  struct TimerGuard {
    HANDLE h = nullptr;
    TimerGuard() noexcept {
      h = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                 TIMER_ALL_ACCESS);
      if (!h) {
        h = CreateWaitableTimerW(nullptr, FALSE, nullptr);
      }
    }
    ~TimerGuard() {
      if (h) {
        CloseHandle(h);
      }
    }
  };
  thread_local TimerGuard t_timer;
  if (t_timer.h) {
    LARGE_INTEGER due{};
    const i64 ticks_100ns = std::max<i64>(1, ns / 100);
    due.QuadPart = -ticks_100ns;
    if (SetWaitableTimer(t_timer.h, &due, 0, nullptr, nullptr, FALSE)) {
      WaitForSingleObject(t_timer.h, INFINITE);
      return;
    }
  }
  const DWORD ms = static_cast<DWORD>(std::max<i64>(1, ns / 1'000'000));
  Sleep(ms);
}

void FireUiMidTick(PPCContext& ctx, u8* base, i64 target_ns) {
  const u64 now_ns = QueryHostMonotonicNs();
  const bool do_apt = (t_last_apt_ns != 0) && (now_ns - t_last_apt_ns < 500'000'000ull);
  const bool do_hud = (t_last_hud_ns != 0) && (now_ns - t_last_hud_ns < 500'000'000ull);
  if (!do_apt && !do_hud) {
    return;
  }

  struct SavedVolatile {
    PPCRegister r0, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12;
    PPCRegister f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13;
    u64 lr;
    PPCRegister ctr;
    PPCXERRegister xer;
    PPCCRRegister cr0, cr1, cr2, cr3, cr4, cr5, cr6, cr7;
  };
  const SavedVolatile saved{
      ctx.r0,  ctx.r3,  ctx.r4,  ctx.r5,  ctx.r6,  ctx.r7,  ctx.r8,  ctx.r9,  ctx.r10, ctx.r11,
      ctx.r12, ctx.f0,  ctx.f1,  ctx.f2,  ctx.f3,  ctx.f4,  ctx.f5,  ctx.f6,  ctx.f7,  ctx.f8,
      ctx.f9,  ctx.f10, ctx.f11, ctx.f12, ctx.f13, ctx.lr,  ctx.ctr, ctx.xer, ctx.cr0, ctx.cr1,
      ctx.cr2, ctx.cr3, ctx.cr4, ctx.cr5, ctx.cr6, ctx.cr7,
  };
  struct RestoreGuard {
    PPCContext& c;
    const SavedVolatile& s;
    ~RestoreGuard() {
      c.r0 = s.r0;   c.r3 = s.r3;   c.r4 = s.r4;   c.r5 = s.r5;   c.r6 = s.r6;
      c.r7 = s.r7;   c.r8 = s.r8;   c.r9 = s.r9;   c.r10 = s.r10; c.r11 = s.r11;
      c.r12 = s.r12; c.f0 = s.f0;   c.f1 = s.f1;   c.f2 = s.f2;   c.f3 = s.f3;
      c.f4 = s.f4;   c.f5 = s.f5;   c.f6 = s.f6;   c.f7 = s.f7;   c.f8 = s.f8;
      c.f9 = s.f9;   c.f10 = s.f10; c.f11 = s.f11; c.f12 = s.f12; c.f13 = s.f13;
      c.lr = s.lr;   c.ctr = s.ctr; c.xer = s.xer; c.cr0 = s.cr0; c.cr1 = s.cr1;
      c.cr2 = s.cr2; c.cr3 = s.cr3; c.cr4 = s.cr4; c.cr5 = s.cr5; c.cr6 = s.cr6;
      c.cr7 = s.cr7;
      t_in_ui_mid_tick = false;
    }
  } guard{ctx, saved};

  const double half_dt_s = (static_cast<double>(target_ns) * 0.5) * 1e-9;
  t_in_ui_mid_tick = true;
  if (do_apt) {
    ctx.f1.f64 = half_dt_s;
    InvokeAptUiUpdate(ctx, base);
    t_apt_mid_done = true;
  }
  if (do_hud) {
    ctx.r3.u64 = 1;
    ctx.f1.f64 = half_dt_s;
    InvokeHudUiUpdate(ctx, base);
    t_hud_mid_done = true;
  }
  t_mid_fired_this_cycle = true;
  g_ui_mid_ticks.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace

void LogThreadingStats() {
  const u64 steps = g_render_steps.load(std::memory_order_relaxed);
  const u64 first_ns = g_render_first_ns.load(std::memory_order_relaxed);
  const u64 last_ns = g_render_last_ns.load(std::memory_order_relaxed);
  double render_fps_avg = 0.0;
  if (steps > 1 && last_ns > first_ns) {
    render_fps_avg =
        static_cast<double>(steps - 1) * 1'000'000'000.0 / static_cast<double>(last_ns - first_ns);
  }
  REXLOG_INFO(
      "[THR] Stats: spin_pauses={} smart_frame_wait={} native_threading={} native_job_sync={} "
      "smart_waits={} adaptive_yields={} mutex_locks={} jobs_executed={} gpu_fence_sleeps={} "
      "render_fps={} render_steps={} render_fps_avg={:.2f} ui_60fps={} ui_mid_ticks={} "
      "snap_interp={} snap_clamp={} snap_miss={}",
      g_spin_pauses.load(std::memory_order_relaxed) ? 1 : 0,
      g_smart_frame_wait.load(std::memory_order_relaxed) ? 1 : 0,
      g_native_threading.load(std::memory_order_relaxed) ? 1 : 0,
      g_native_job_sync.load(std::memory_order_relaxed) ? 1 : 0,
      g_smart_waits.load(std::memory_order_relaxed),
      g_adaptive_yields.load(std::memory_order_relaxed),
      g_mutex_locks.load(std::memory_order_relaxed),
      g_jobs_executed.load(std::memory_order_relaxed),
      g_gpu_fence_sleeps.load(std::memory_order_relaxed),
      g_render_fps.load(std::memory_order_relaxed),
      steps,
      render_fps_avg,
      g_ui_60fps.load(std::memory_order_relaxed) ? 1 : 0,
      g_ui_mid_ticks.load(std::memory_order_relaxed),
      g_snap_interp.load(std::memory_order_relaxed),
      g_snap_clamp.load(std::memory_order_relaxed),
      g_snap_miss.load(std::memory_order_relaxed));
}

}  // namespace n09

// ============================================================================
// 1. Verified PPC db16cyc Spin-Loop Pause Mid-ASM Hooks (6 sites)
// ============================================================================

REX_MIDASM_HOOK(N09SpinPause_82749F6C, ()) {
  if (n09::g_spin_pauses.load(std::memory_order_relaxed)) {
    _mm_pause();
  }
}
REX_MIDASM_AT(N09SpinPause_82749F6C, 0x82749F6C, before);

REX_MIDASM_HOOK(N09SpinPause_8274C7F8, ()) {
  if (n09::g_spin_pauses.load(std::memory_order_relaxed)) {
    _mm_pause();
  }
}
REX_MIDASM_AT(N09SpinPause_8274C7F8, 0x8274C7F8, before);

REX_MIDASM_HOOK(N09SpinPause_827D88CC, ()) {
  if (n09::g_spin_pauses.load(std::memory_order_relaxed)) {
    _mm_pause();
  }
}
REX_MIDASM_AT(N09SpinPause_827D88CC, 0x827D88CC, before);

REX_MIDASM_HOOK(N09SpinPause_827D8B20, ()) {
  if (n09::g_spin_pauses.load(std::memory_order_relaxed)) {
    _mm_pause();
  }
}
REX_MIDASM_AT(N09SpinPause_827D8B20, 0x827D8B20, before);

REX_MIDASM_HOOK(N09SpinPause_82659B98, ()) {
  if (n09::g_spin_pauses.load(std::memory_order_relaxed)) {
    _mm_pause();
  }
}
REX_MIDASM_AT(N09SpinPause_82659B98, 0x82659B98, before);

REX_MIDASM_HOOK(N09SpinPause_827C5D48, ()) {
  if (n09::g_spin_pauses.load(std::memory_order_relaxed)) {
    _mm_pause();
  }
}
REX_MIDASM_AT(N09SpinPause_827C5D48, 0x827C5D48, before);

// ============================================================================
// 2. High-Resolution Monotonic QPC Clock (sub_823C3ED8)
// ============================================================================

REX_HOOK_RAW(sub_823C3ED8) {
  if (!n09::g_native_threading.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_823C3ED8(ctx, base);
  }
  ctx.r3.u64 = n09::QueryHostMonotonicNs();
}

// ============================================================================
// 3. Smart High-Res Fixed-Timestep Frame Wait (sub_823C4200)
// ============================================================================

REX_HOOK_RAW(sub_827C7D18) {  // D3DDevice::SetPresentationInterval
  const u32 dev = ctx.r3.u32;
  const u32 requested = ctx.r4.u32;
  const u32 applied = n09::DesiredPresentInterval(n09::g_render_fps.load(std::memory_order_relaxed));
  if (dev != 0u) {
    n09::g_d3d_device_va.store(dev, std::memory_order_release);
  }
  ctx.r4.u64 = applied;
  __imp__sub_827C7D18(ctx, base);
  REXLOG_INFO("[FPS] D3D PresentInterval (0x{:08X}) requested=0x{:X} applied=0x{:X}", dev,
              requested, applied);
}

REX_HOOK_RAW(sub_822518C8) {  // RenderLoop ctor
  const u32 obj = ctx.r3.u32;
  __imp__sub_822518C8(ctx, base);
  if (obj != 0u) {
    n09::g_render_loop_va.store(obj, std::memory_order_release);
    n09::g_applied_render_fps.store(-1, std::memory_order_relaxed);
    n09::ApplyRenderLoopFps(base, obj, n09::g_render_fps.load(std::memory_order_relaxed));
  }
}

REX_HOOK_RAW(sub_82252DD8) {  // SimulationLoop ctor
  const u32 obj = ctx.r3.u32;
  __imp__sub_82252DD8(ctx, base);
  if (obj != 0u) {
    n09::g_sim_loop_va.store(obj, std::memory_order_release);
    REXLOG_INFO("[FPS] SimulationLoop (0x{:08X}) registered (retail 30 Hz)", obj);
  }
}

REX_HOOK_RAW(sub_82252F78) {  // UIDelayLoop ctor
  const u32 obj = ctx.r3.u32;
  __imp__sub_82252F78(ctx, base);
  if (obj != 0u) {
    n09::g_ui_delay_loop_va.store(obj, std::memory_order_release);
    REXLOG_INFO("[FPS] UIDelayLoop (0x{:08X}) registered", obj);
  }
}

REX_HOOK_RAW(sub_823C3F50) {  // FixedTimestepThread::SetTargetFPS
  const u32 obj = ctx.r3.u32;
  __imp__sub_823C3F50(ctx, base);
  if (obj != 0u && obj == n09::g_render_loop_va.load(std::memory_order_acquire)) {
    n09::ApplyRenderLoopFps(base, obj, n09::g_render_fps.load(std::memory_order_relaxed));
  }
}

REX_HOOK_RAW(sub_822EE788) {  // EA Apt UI advance (960 Apt ms/sec)
  n09::t_last_apt_ns = n09::QueryHostMonotonicNs();
  n09::InvokeAptUiUpdate(ctx, base);
}

REX_HOOK_RAW(sub_821F71C8) {  // UI/HUD timer advance (1000 ms/sec)
  n09::t_last_hud_ns = n09::QueryHostMonotonicNs();
  n09::InvokeHudUiUpdate(ctx, base);
}

REX_HOOK_RAW(sub_825ECE00) {  // SnapshotManager::BeginRenderSnapshot
  __imp__sub_825ECE00(ctx, base);
  const u64 now_ns = n09::QueryHostMonotonicNs();
  u64 expected = 0;
  n09::g_render_first_ns.compare_exchange_strong(expected, now_ns, std::memory_order_relaxed);
  n09::g_render_last_ns.store(now_ns, std::memory_order_relaxed);
  n09::g_render_steps.fetch_add(1, std::memory_order_relaxed);
  if (ctx.r3.u32 == 2u) {
    n09::g_snap_interp.fetch_add(1, std::memory_order_relaxed);
  } else if (ctx.r3.u32 == 1u) {
    n09::g_snap_clamp.fetch_add(1, std::memory_order_relaxed);
  } else {
    n09::g_snap_miss.fetch_add(1, std::memory_order_relaxed);
  }
}

REX_HOOK_RAW(sub_823C4200) {
  const u32 obj = ctx.r3.u32;
  const u32 render_va = n09::g_render_loop_va.load(std::memory_order_acquire);
  const u32 sim_va = n09::g_sim_loop_va.load(std::memory_order_acquire);
  if (obj != 0u && obj == render_va) {
    const i32 desired = n09::g_render_fps.load(std::memory_order_relaxed);
    if (desired != n09::g_applied_render_fps.load(std::memory_order_relaxed)) {
      n09::ApplyRenderLoopFps(base, obj, desired);
    }
  }
  __imp__sub_823C4200(ctx, base);
  if (ctx.r3.u32 == 0u && obj != 0u && REX_LOAD_U8(obj + 74u) == 0u) {
    const i64 target = static_cast<i64>(REX_LOAD_U64(obj + 80u));
    const i64 accum = static_cast<i64>(REX_LOAD_U64(obj + 112u));
    const i64 carry = static_cast<i64>(REX_LOAD_U64(obj + 120u));
    const i64 rem_ns = target - (accum + carry);

    if (target > 0 && n09::ShouldUseUiMidTick(obj) && !n09::t_mid_fired_this_cycle) {
      const i64 half_target = target / 2LL;
      if (rem_ns > half_target + 1'500'000LL) {
        const i64 sleep_to_mid = std::min<i64>(rem_ns - half_target - 500'000LL, 15'000'000LL);
        n09::SleepHighResNs(sleep_to_mid);
        n09::g_smart_waits.fetch_add(1, std::memory_order_relaxed);
        ctx.r3.u64 = obj;
        __imp__sub_823C4200(ctx, base);
        if (ctx.r3.u32 == 0u) {
          const i64 accum2 = static_cast<i64>(REX_LOAD_U64(obj + 112u));
          const i64 carry2 = static_cast<i64>(REX_LOAD_U64(obj + 120u));
          const i64 rem2_ns = target - (accum2 + carry2);
          if (rem2_ns <= half_target + 1'000'000LL && rem2_ns > 1'000'000LL) {
            n09::FireUiMidTick(ctx, base, target);
            ctx.r3.u64 = obj;
            __imp__sub_823C4200(ctx, base);
          }
        }
      } else if (rem_ns > 1'000'000LL) {
        n09::FireUiMidTick(ctx, base, target);
        ctx.r3.u64 = obj;
        __imp__sub_823C4200(ctx, base);
      }
    }

    if (ctx.r3.u32 == 0u && n09::g_smart_frame_wait.load(std::memory_order_relaxed)) {
      const i64 accum_after = static_cast<i64>(REX_LOAD_U64(obj + 112u));
      const i64 carry_after = static_cast<i64>(REX_LOAD_U64(obj + 120u));
      const i64 rem_after = target - (accum_after + carry_after);
      if (target > 0 && rem_after > 1'500'000LL) {
        i64 sleep_ns = std::min<i64>(rem_after - 1'000'000LL, 15'000'000LL);
        if (n09::ShouldUseUiMidTick(obj) && !n09::t_mid_fired_this_cycle) {
          const i64 half_target = target / 2LL;
          if (rem_after > half_target) {
            sleep_ns = std::min<i64>(sleep_ns, rem_after - half_target);
          }
        }
        if (sleep_ns > 500'000LL) {
          n09::SleepHighResNs(sleep_ns);
          n09::g_smart_waits.fetch_add(1, std::memory_order_relaxed);
          ctx.r3.u64 = obj;
          __imp__sub_823C4200(ctx, base);
        }
      }
    }
  }

  if (ctx.r3.u32 != 0u && obj != 0u) {
    if (obj == sim_va || obj == n09::g_ui_delay_loop_va.load(std::memory_order_acquire)) {
      n09::t_mid_fired_this_cycle = false;
    }
  }
}

// ============================================================================
// 4. Adaptive Zero-Delay Yield & Short High-Res Sleep (sub_8254B2B8)
// ============================================================================

REX_HOOK_RAW(sub_8254B2B8) {
  if (!n09::g_native_threading.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8254B2B8(ctx, base);
  }
  const u32 ms = ctx.r3.u32 ? REX_LOAD_U32(ctx.r3.u32) : 0u;
  if (ms == 0u) {
    thread_local u32 t_spin_streak = 0;
    thread_local u64 t_last_ns = 0;
    const u64 now_ns = n09::QueryHostMonotonicNs();
    if (now_ns - t_last_ns < 2'000'000ull) {
      ++t_spin_streak;
    } else {
      t_spin_streak = 0;
    }
    t_last_ns = now_ns;
    if (t_spin_streak < 8u) {
      SwitchToThread();
    } else {
      n09::SleepHighResNs(250'000);
      n09::g_adaptive_yields.fetch_add(1, std::memory_order_relaxed);
    }
    return;
  }
  if (ms <= 16u) {
    n09::SleepHighResNs(static_cast<i64>(ms) * 1'000'000LL);
    return;
  }
  REX_MUSTTAIL return __imp__sub_8254B2B8(ctx, base);
}

// ============================================================================
// 5. Native EA::Thread::Mutex Fast Path (sub_8254B3F8 / sub_8254B480)
// Delegates infinite-timeout locks directly to rexkernel's guest-address-backed
// Rtl*CriticalSection so mutex ownership stays 100% consistent with Condition::Wait
// and direct RtlLeaveCriticalSection callers. Finite-timeout locks delegate to the
// original guest implementation so deadlines compare against guest ticks (sub_828C5C28)
// rather than host GetTickCount().
// ============================================================================

REX_HOOK_RAW(sub_8254B3F8) {
  if (!n09::g_native_threading.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8254B3F8(ctx, base);
  }
  const u32 mutex_va = ctx.r3.u32;
  if (!mutex_va) {
    ctx.r3.s64 = -1;
    return;
  }
  const u32 timeout = ctx.r4.u32 ? REX_LOAD_U32(ctx.r4.u32) : 0xFFFFFFFFu;
  if (timeout == 0xFFFFFFFFu) {
    ctx.r3.u64 = mutex_va;
    __imp__RtlEnterCriticalSection(ctx, base);
    const u32 cnt = REX_LOAD_U32(mutex_va + 32u) + 1u;
    REX_STORE_U32(mutex_va + 32u, cnt);
    n09::g_mutex_locks.fetch_add(1, std::memory_order_relaxed);
    ctx.r3.u64 = cnt;
    return;
  }
  REX_MUSTTAIL return __imp__sub_8254B3F8(ctx, base);
}

REX_HOOK_RAW(sub_8254B480) {
  if (!n09::g_native_threading.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8254B480(ctx, base);
  }
  const u32 mutex_va = ctx.r3.u32;
  if (!mutex_va) {
    ctx.r3.u64 = 0;
    return;
  }
  const u32 cnt = REX_LOAD_U32(mutex_va + 32u) - 1u;
  REX_STORE_U32(mutex_va + 32u, cnt);
  ctx.r3.u64 = mutex_va;
  __imp__RtlLeaveCriticalSection(ctx, base);
  ctx.r3.u64 = cnt;
}

// ============================================================================
// 6. Native Job Manager Sync via Win32 WaitOnAddress
// ============================================================================

REX_HOOK_RAW(sub_82659D50) {  // WakeWorkers
  if (!n09::g_native_job_sync.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82659D50(ctx, base);
  }
  n09::WakeJobWorkers();
}

REX_HOOK_RAW(sub_8265A350) {  // PushJob
  __imp__sub_8265A350(ctx, base);
  if (n09::g_native_job_sync.load(std::memory_order_relaxed)) {
    n09::WakeJobWorkers();
  }
}

REX_HOOK_RAW(sub_82659E48) {  // StopWorker
  if (n09::g_native_job_sync.load(std::memory_order_relaxed)) {
    n09::WakeJobWorkers();
  }
  REX_MUSTTAIL return __imp__sub_82659E48(ctx, base);
}

REX_HOOK_RAW(sub_82659E98) {  // JobWorker::Run
  if (!n09::g_native_job_sync.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82659E98(ctx, base);
  }
  const u32 worker = ctx.r3.u32;
  while (worker != 0u && REX_LOAD_U8(worker + 9u) == 0u) {
    if (ctx.stop_requested && ctx.stop_requested->load(std::memory_order_acquire)) {
      throw rex::ThreadStop{};
    }
    u32 seen = n09::g_job_epoch.load(std::memory_order_acquire);
    const u32 mgr = REX_LOAD_U32(worker + 4u);
    const u32 wid = REX_LOAD_U32(worker + 32u);
    if (mgr != 0u) {
      const u32 vtbl = REX_LOAD_U32(mgr + 0u);
      const u32 fn_va = REX_LOAD_U32(vtbl + 76u);
      ctx.r3.u64 = mgr;
      ctx.r4.u64 = wid;
      REX_CALL_INDIRECT_FUNC(fn_va);
      if ((ctx.r3.u32 & 0xFFu) != 0u) {
        n09::g_jobs_executed.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
    }
    WaitOnAddress(&n09::g_job_epoch, &seen, sizeof(u32), 20);
  }
  ctx.r3.u64 = 0;
}

// ============================================================================
// 7. Adaptive D3D GPU-Fence Wait (sub_827C5D30)
// Eliminates RenderLoop busy-spinning during GPU fence waits (68% of RenderLoop
// in 43-car Michigan profile) while preserving the exact 5000 ms hang check.
// ============================================================================

REX_HOOK_RAW(sub_827C5D30) {
  if (!n09::g_spin_pauses.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_827C5D30(ctx, base);
  }
  if (ctx.stop_requested && ctx.stop_requested->load(std::memory_order_acquire)) {
    ctx.r3.s64 = 0;
    return;
  }
  const u32 wait_state = ctx.r3.u32;
  if (!wait_state) {
    REX_MUSTTAIL return __imp__sub_827C5D30(ctx, base);
  }
  const u32 dev = REX_LOAD_U32(wait_state + 0u);
  if (!dev) {
    REX_MUSTTAIL return __imp__sub_827C5D30(ctx, base);
  }
  if ((REX_LOAD_U8(dev + 10941u) & 0x2u) != 0u) {
    ctx.r3.s64 = 0;
    return;
  }

  const u32 fence_ptr = REX_LOAD_U32(dev + 10896u);
  const u32 cur_fence = fence_ptr ? REX_LOAD_U32(fence_ptr) : 0u;
  const u32 last_fence = REX_LOAD_U32(wait_state + 8u);
  const u32 r13_256 = REX_LOAD_U32(ctx.r13.u32 + 256u);
  const u32 now_ms = r13_256 ? REX_LOAD_U32(r13_256 + 88u) : GetTickCount();

  thread_local u32 t_fence_streak = 0;
  if (cur_fence != last_fence) {
    REX_STORE_U32(wait_state + 12u, now_ms);
    REX_STORE_U32(wait_state + 8u, cur_fence);
    t_fence_streak = 0;
  } else {
    ++t_fence_streak;
    if (t_fence_streak <= 4u) {
      _mm_pause();
    } else if (t_fence_streak <= 10u) {
      SwitchToThread();
    } else {
      n09::SleepHighResNs(250'000);
      n09::g_gpu_fence_sleeps.fetch_add(1, std::memory_order_relaxed);
    }
  }

  const u32 last_ms = REX_LOAD_U32(wait_state + 12u);
  if ((now_ms - last_ms) < 5000u) {
    ctx.r3.s64 = 1;
    return;
  }
  REX_MUSTTAIL return __imp__sub_827C5D30(ctx, base);
}
