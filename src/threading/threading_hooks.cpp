// nascar09 - Phase 3B: Spin-Loop Pauses, High-Res Frame Wait, Native EA::Thread Sync,
// and Win32 WaitOnAddress Job Manager.

#include "generated/default/nascar09_funcs.h"
#include "gpu/native/native_driver.h"
#include "n09_settings.h"

#include <algorithm>
#include <atomic>
#include <immintrin.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <rex/logging/log_category.h>
#include <rex/ppc/midasm.h>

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

}  // namespace

void LogThreadingStats() {
  REXLOG_INFO(
      "[THR] Stats: spin_pauses={} smart_frame_wait={} native_threading={} native_job_sync={} "
      "smart_waits={} adaptive_yields={} mutex_locks={} jobs_executed={} gpu_fence_sleeps={}",
      g_spin_pauses.load(std::memory_order_relaxed) ? 1 : 0,
      g_smart_frame_wait.load(std::memory_order_relaxed) ? 1 : 0,
      g_native_threading.load(std::memory_order_relaxed) ? 1 : 0,
      g_native_job_sync.load(std::memory_order_relaxed) ? 1 : 0,
      g_smart_waits.load(std::memory_order_relaxed),
      g_adaptive_yields.load(std::memory_order_relaxed),
      g_mutex_locks.load(std::memory_order_relaxed),
      g_jobs_executed.load(std::memory_order_relaxed),
      g_gpu_fence_sleeps.load(std::memory_order_relaxed));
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

REX_HOOK_RAW(sub_823C4200) {
  const u32 obj = ctx.r3.u32;
  __imp__sub_823C4200(ctx, base);
  if (ctx.r3.u32 == 0u && obj != 0u &&
      n09::g_smart_frame_wait.load(std::memory_order_relaxed) &&
      REX_LOAD_U8(obj + 74u) == 0u) {
    const i64 target = static_cast<i64>(REX_LOAD_U64(obj + 80u));
    const i64 accum = static_cast<i64>(REX_LOAD_U64(obj + 112u));
    const i64 carry = static_cast<i64>(REX_LOAD_U64(obj + 120u));
    const i64 rem_ns = target - (accum + carry);
    if (rem_ns > 1'500'000LL) {
      const i64 sleep_ns = std::min<i64>(rem_ns - 1'000'000LL, 15'000'000LL);
      n09::SleepHighResNs(sleep_ns);
      n09::g_smart_waits.fetch_add(1, std::memory_order_relaxed);
      ctx.r3.u64 = obj;
      __imp__sub_823C4200(ctx, base);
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
// Delegates directly to rexkernel's guest-address-backed Rtl*CriticalSection
// so mutex ownership stays 100% consistent with Condition::Wait and direct
// RtlLeaveCriticalSection callers, while avoiding busy-polling on timed locks.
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
  for (;;) {
    ctx.r3.u64 = mutex_va;
    __imp__RtlTryEnterCriticalSection(ctx, base);
    if (ctx.r3.u32 != 0u) {
      const u32 cnt = REX_LOAD_U32(mutex_va + 32u) + 1u;
      REX_STORE_U32(mutex_va + 32u, cnt);
      n09::g_mutex_locks.fetch_add(1, std::memory_order_relaxed);
      ctx.r3.u64 = cnt;
      return;
    }
    if (ctx.stop_requested && ctx.stop_requested->load(std::memory_order_acquire)) {
      throw rex::ThreadStop{};
    }
    if (timeout == 0u || (GetTickCount() + 10000u) >= timeout) {
      ctx.r3.s64 = -2;
      return;
    }
    n09::SleepHighResNs(500'000);
  }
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
  if (n09::gpu::IsNativeRendererActive()) {
    const u32 wait_ctx = ctx.r3.u32;
    if (wait_ctx >= 0x10000u) {
      const u32 dev = REX_LOAD_U32(wait_ctx + 0u);
      if (dev >= 0x10000u) {
        const u32 wb = REX_LOAD_U32(dev + 10896u);
        if (wb >= 0x10000u) {
          REX_STORE_U32(wb + 0u, REX_LOAD_U32(dev + 10908u));
        }
      }
    }
    ctx.r3.u64 = 0;  // 0 = stop spinning
    return;
  }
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
