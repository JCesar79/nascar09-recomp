# Threading, Frame Pacing & Decoupled High FPS

All threading, timing, synchronization, and decoupled frame-rate hooks live in [`src/threading/threading_hooks.cpp`](../src/threading/threading_hooks.cpp).

---

## 1. Spin-Loop Pauses (`db16cyc` Mid-ASM Hooks)

Toggle: `nascar09.spin_pauses` (default `true`).

Recompiled Xbox 360 `db16cyc` spin loops translate to tight host loops that burn an entire CPU core and starve sibling threads on low-core-count machines. Six verified spin sites inject `_mm_pause()` before the loop instruction via `REX_MIDASM_AT`:

- `0x82749F6C` (`N09SpinPause_82749F6C`)
- `0x8274C7F8` (`N09SpinPause_8274C7F8`)
- `0x827D88CC` (`N09SpinPause_827D88CC`)
- `0x827D8B20` (`N09SpinPause_827D8B20`)
- `0x82659B98` (`N09SpinPause_82659B98`)
- `0x827C5D48` (`N09SpinPause_827C5D48`)

---

## 2. Host Clock, Sleep & Mutex Primitives

Toggle: `nascar09.native_threading` (default `true`, `rex::kLockedInGame`).

- **Monotonic QPC clock (`sub_823C3ED8`):** Uses `QueryPerformanceCounter` with overflow-safe split integer math (`sec * 1e9 + (rem * 1e9) / freq + 1e6`) instead of emulated Xbox timebase reads.
- **Adaptive zero-delay yield (`sub_8254B2B8`):**
  - `0 ms`: calls `SwitchToThread()` for the first 8 consecutive calls within 2 ms, then escalates to a 250 µs high-res waitable timer sleep to break CPU-burning spin streaks.
  - `1–16 ms`: sleeps using a thread-local `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` timer instead of coarse 15.6 ms Windows `Sleep()`.
  - `> 16 ms`: delegates to the guest implementation.
- **`EA::Thread::Mutex` fast path (`sub_8254B3F8` / `sub_8254B480`):**
  - **Infinite-timeout locks (`0xFFFFFFFF`):** Delegate directly to rexkernel's guest-address-backed `__imp__RtlEnterCriticalSection` / `__imp__RtlLeaveCriticalSection`, preserving full interoperability with `Condition::Wait` and direct `RtlLeaveCriticalSection` callers while maintaining the recursion count at `mutex+32`.
  - **Finite-timeout locks:** Delegate to the original guest `sub_8254B3F8` so deadline comparisons stay on the guest tick source (`sub_828C5C28`) instead of mixing with host `GetTickCount()`.
- **`OnLoad` thread priority demotion:** `MaybeDemoteOnLoadThread()` in `src/nascar09_hooks.cpp` checks `GetThreadDescription` once per thread; threads prefixed with `OnLoad` drop to `THREAD_PRIORITY_BELOW_NORMAL` so streaming never starves audio or rendering.

---

## 3. Win32 `WaitOnAddress` Job Manager

Toggle: `nascar09.native_job_sync` (default `true`, `rex::kLockedInGame`).

NASCAR 09's job workers originally polled an empty queue in a busy loop. Four hooks convert the worker pool to zero-CPU event-driven waiting backed by a cache-line-aligned epoch counter (`alignas(64) std::atomic<u32> g_job_epoch`):

- `sub_82659D50` (`WakeWorkers`): increments `g_job_epoch` and calls `WakeByAddressAll(&g_job_epoch)`.
- `sub_8265A350` (`PushJob`): runs original push, then calls `WakeJobWorkers()`.
- `sub_82659E48` (`StopWorker`): wakes workers so exit flags are observed immediately, then delegates.
- `sub_82659E98` (`JobWorker::Run`): loops while `worker+9 == 0`, checks `ctx.stop_requested` (throwing `rex::ThreadStop{}` on shutdown), dispatches `mgr->vtbl[+76](mgr, worker_id)`, and sleeps via `WaitOnAddress(&g_job_epoch, &seen, sizeof(u32), 20)` whenever the queue is empty.

---

## 4. Adaptive D3D GPU-Fence Wait (`sub_827C5D30`)

Toggle: `nascar09.spin_pauses`.

In 43-car Michigan profiles, `sub_827C5D30` accounted for **68%** of `RenderLoop` CPU time by busy-spinning while waiting for the GPU fence to advance. The hook tracks a per-thread stall streak:

- Fence advanced: resets `wait_state+12` timestamp, updates `wait_state+8` fence value, resets streak.
- Streak `1–4`: `_mm_pause()`.
- Streak `5–10`: `SwitchToThread()`.
- Streak `> 10`: 250 µs high-resolution timer sleep (`g_gpu_fence_sleeps`).
- **Hang protection preserved:** once `(now_ms - last_ms) >= 5000`, delegates to the original guest hang-detection path.

---

## 5. Decoupled `RenderLoop` High / Unlocked FPS

Setting: `nascar09.render_fps` (default `60`, range `0..1000`, where `0` = unlocked, `30` = retail, `60+` = high/interpolated FPS).

NASCAR 09 separates simulation and rendering using `SnapshotManager` interpolation across three `FixedTimestepThread` loops registered by constructor hooks:

- `sub_822518C8` (`RenderLoop` ctor) — stores `g_render_loop_va` and calls `ApplyRenderLoopFps`.
- `sub_82252DD8` (`SimulationLoop` ctor) — stores `g_sim_loop_va` (**kept locked at retail 30 Hz**).
- `sub_82252F78` (`UIDelayLoop` ctor) — stores `g_ui_delay_loop_va`.
- `sub_823C3F50` (`FixedTimestepThread::SetTargetFPS`) — re-applies `nascar09.render_fps` if the game attempts to reset `RenderLoop`.

`ApplyRenderLoopFps` updates:
- `obj+68` (`f32` FPS target; `1000.0f` when unlocked), `obj+80` (`i64` `target_ns`), `obj+96` (`max_step_ns = target_ns * 3`), and clears any pending carry at `obj+120` when unlocked.
- D3D9 presentation interval (`sub_827C7D18` + `dev+13596`): `30` → `D3DPRESENT_INTERVAL_TWO (2)`, `1..60` → `D3DPRESENT_INTERVAL_ONE (1)`, `0` or `> 60` → `D3DPRESENT_INTERVAL_IMMEDIATE (0x80000000)`.
- `gpu.vblank_rate` at `SettingLayer::kTitle`: `"1000"` (unlocked), `std::to_string(fps)` (`> 60`), or `"0"` (`<= 60`).

`sub_825ECE00` (`SnapshotManager::BeginRenderSnapshot`) records live render-step FPS (`render_fps_avg`) plus interpolation telemetry:
- `r3 == 2`: interpolated (`snap_interp`)
- `r3 == 1`: clamped (`snap_clamp`)
- `r3 == 0`: miss (`snap_miss`)

> **Why `SimulationLoop` remains locked at 30 Hz:** NASCAR 09's player and AI physics step logic assumes a 30 Hz tick. Raising `SimulationLoop`'s cadence speeds up the entire simulation proportionally rather than running at 1× game speed.

---

## 6. Decoupled 60 Hz EA Apt / HUD UI (`nascar09.ui_60fps`)

Setting: `nascar09.ui_60fps` (default `true`). Active whenever `render_fps == 0` or `render_fps > 30`.

Because `SimulationLoop` and `UIDelayLoop` run at 30 Hz, EA Apt menus and HUD animations normally step only 30 times per second even when rendering at 60+ FPS. Rather than spawning a conflicting UI thread (which would race Apt state), `sub_823C4200` (`FixedTimestepThread::IsReadyToStep`) executes a **same-thread mid-tick** halfway through each 33.3 ms wait cycle:

1. Sleeps via `SleepHighResNs` until `half_target` (16.67 ms) remains.
2. Calls `FireUiMidTick(ctx, base, target_ns)`:
   - Saves and restores all volatile PPC registers (`r0`, `r3..r12`, `f0..f13`, `lr`, `ctr`, `xer`, `cr0..cr7`) via RAII `RestoreGuard`.
   - Advances **EA Apt UI** (`sub_822EE788`) only if active within the last 500 ms, using a fractional millisecond accumulator scaled at **`960.0` Apt ms/sec**.
   - Advances **UI/HUD timers** (`sub_821F71C8`) only if active within the last 500 ms, using a fractional millisecond accumulator scaled at **`1000.0` ms/sec**.
   - Sets `t_apt_mid_done` / `t_hud_mid_done` so the regular end-of-tick update applies the remaining half `dt` instead of double-advancing animations.
3. Resumes waiting for the second half of the frame with the high-resolution waitable timer.
