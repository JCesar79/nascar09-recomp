# Recompilation & Architecture

This guide covers how **NASCAR 09** (Xbox 360, Title ID `45410845`, Media ID `1FD89D56`) is statically recompiled and hosted using **ReXGlue SDK v0.16.0**.

---

## 1. Recompilation Manifest & Codegen

Code generation is driven by [`nascar09_manifest.toml`](../nascar09_manifest.toml):

```toml
[project]
name = "nascar09"
sdk_version = "0.16.0"
game_root = "assets"
hook_sources = ["src"]

[entrypoint]
file_path = "assets/default.xex"
out_directory_path = "generated/default"
includes = []
```

- `assets/default.xex` is the user-supplied Xbox 360 executable (never committed).
- `rexglue_project(nascar09 OUTPUT_DIR generated/default)` regenerates the translated PowerPC-to-C++ sources only when inputs change.
- `hook_sources = ["src"]` instructs ReXGlue codegen to scan `src/` for `REX_HOOK_RAW` and `REX_MIDASM_AT` registrations and wire them directly into the generated dispatch table.

---

## 2. Build System & Toolchain (`CMakeLists.txt`)

- **Toolchain:** Visual Studio 2026 + **Clang 22** (`clang` / `clang++`), **CMake 3.25+**, **Ninja Multi-Config**, Windows 10/11 SDK.
- **Language standard:** C++23 (`CMAKE_CXX_STANDARD 23`).
- **ISA & floating-point flags:** Both `nascar09_common` and `nascar09_recompiled` compile with:
  ```cmake
  target_compile_options(... PRIVATE -march=x86-64-v3 -fno-math-errno)
  ```
  - `-march=x86-64-v3` enables AVX2, FMA, BMI1/BMI2 (`tzcnt`/`countr_zero`), and SSE4.2/SSSE3 (`pshufb` byte swaps).
  - `-fno-math-errno` removes `errno` bookkeeping overhead on math leaf calls.
- **Linker map:** Windows builds pass `-Wl,/MAP` so `scripts/profile_live.py` can symbolize live Release samples back to exact host and recompiled PPC functions.
- **Windows sync library:** Links `Synchronization` for Win32 `WaitOnAddress` / `WakeByAddressAll` used by the native Job Manager.
- **Shader manifest deployment:** A `POST_BUILD` step copies `data/shaders/` into `$<TARGET_FILE_DIR:nascar09>/shaders` so the startup pre-compiler can locate `n09_xsh_recipe.bin` and the four `.xpso` manifests beside `nascar09.exe`.

### Why `nascar09_common` Is an `OBJECT` Library

```cmake
# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(nascar09_common OBJECT ${NASCAR09_HOST_SOURCES})
```

`REX_HOOK_RAW` and `REX_MIDASM_HOOK` rely on exported / self-registering symbols. Putting host hook translation units inside a `STATIC` archive lets the linker discard unreferenced object files, silently dropping hooks. Using an `OBJECT` library guarantees every hook TU is linked directly into `nascar09.exe`.

---

## 3. Application Lifecycle (`src/main.cpp`)

`Nascar09App` subclasses `rex::app::TitleApp` and overrides three lifecycle hooks:

### `OnConfigure(rex::SettingsRegistry&)`
1. Calls `TitleApp::OnConfigure(settings)`.
2. Registers `n09::N09Settings` (`nascar09.*` namespace).
3. Applies three **title-layer** (`SettingLayer::kTitle`) GPU defaults — still overridable by user TOML config or CLI flags:
   - `gpu.d3d12.render_target_path = "rtv"`
   - `gpu.xenos.readback_resolve = "full"`
   - `gpu.xenos.readback_resolve_format = "36"` (`ColorFormat::k_32_FLOAT`)

### `OnTitleLaunch(rex::kernel::TitleRuntime&)`
1. Creates `<user_root>/cache_partition` and mounts it as writable `\Device\Cache`, linked to `cache:` (prevents track-entry hangs and replay cache failures).
2. Wires `n09::SetQuitCallback([this]() { this->RequestShutdown(); })` so the native EA Apt *Quit to Desktop* menu triggers a clean host exit.
3. Calls `n09::PrepareShaderPrecompileCache(title)` — running after `title.Load()` has mapped `default.xex` into guest memory and before `title.Launch()` attaches the GPU and opens shader storage — to reconstruct missing `.xsh` entries locally, keep `.xsh` header versions aligned across D3D12/Vulkan, and merge the four `.xpso` pipeline manifests.
4. Resolves `nascar09.aspect_ratio = "auto"` by reading `ui.aspect_ratio` (ignoring `"stretch"` and `"16:9"`, which keep native projection math untouched).
5. Logs active Phase 2 lifts, threading/FPS settings, PC QoL settings, and all `gpu.*` settings (flagging non-default overrides).

### `OnTitleUnload(rex::kernel::TitleRuntime&)`
Clears the quit callback and dumps end-of-session telemetry from every subsystem:
- `n09::LogIoStats()`
- `n09::LogVideoStats()`
- `n09::LogAudioDspStats()`
- `n09::LogThreadingStats()`
- `n09::LogGraphicsStats()`
- `n09::LogInputStats()`

---

## 4. Lock-Free Settings Mirrors (`src/n09_settings.h`)

Calling into `rex::SettingsRegistry` or reading string settings on hot paths (audio DSP, CRT leaves, per-frame input, or GPU resolve hooks) adds unnecessary overhead. `N09Settings` registers user-facing `REX_SETTING` entries and binds every entry via `BindAtomics(std::vector<rex::ScopeGuard>&)` to a plain `inline std::atomic<T>` mirror read with `std::memory_order_relaxed`:

- Runtime toggles (`native_crt_math`, `native_inflate`, `native_vp6`, `native_rwac_dsp`, `spin_pauses`, `smart_frame_wait`, `hdr_lum_stabilize`, `targeted_hdr_readback`, `shader_precompile`, `render_fps`, `ui_60fps`, `apt_quit_menu`, `aspect_ratio`, all `input_preset`/`steering_*`/`throttle_*`/`brake_*`/`vibration_scale`/`force_wheel_mode` settings) take effect immediately without restart.
- `native_threading` and `native_job_sync` carry `rex::kLockedInGame` because they alter thread synchronization primitives created at boot.

---

## 5. Profiling-Driven Lifting Workflow

Every native replacement was chosen from measured hotspots rather than guesswork:

1. Build Release with `-Wl,/MAP`.
2. Run a heavy 43-car race (e.g., Michigan Day).
3. Attach [`scripts/profile_live.py`](../scripts/profile_live.py) to sample thread instruction pointers and resolve them against the linker `.map` file.
4. Lift the hottest leaf/kernel functions in clean C++23 / AVX2 / FMA, preserving exact guest memory layout, endianness, aliasing, and behavioral quirks.
5. Verify against retail Xbox 360 output and re-profile.

### Measured Performance Progression

Hardware: **2-core / 4-thread CPU + NVIDIA GeForce GTX 1050 Ti (8 GB RAM)**.

| Build / Configuration | Scene | FPS | CPU | GPU | Notes |
| :--- | :--- | :---: | :---: | :---: | :--- |
| Pre-Phase 3 CPU/threading lifts (no full readback) | 43-car Michigan Day | 30 | 80%+ | 80%+ | Spin-loop and GPU-fence polling dominated CPU time |
| Unfiltered `readback_resolve = full` | 43-car Michigan Day | 22 | ~37–44% | ~56–65% | Accurate HDR stalled by full-frame resolve readbacks |
| Native lifts + targeted HDR readback patch | 43-car Michigan Day | **~30** | **~40%** | **~80%** | Retail HDR (`320×180` `R32_FLOAT` only), stable audio |
| `render_fps = 60`, `ui_60fps = true` | Garage & Menus | **60 (locked)** | — | — | Snapshot-interpolated 60 FPS render & 60 Hz UI, retail 30 Hz sim |
