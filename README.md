# NASCAR 09 (Xbox 360) — Static Recompilation

A Windows x86-64 static recompilation of **NASCAR 09** (Xbox 360, Title ID `45410845`, Media ID `1FD89D56`) built on **[ReXGlue SDK v0.16.0](https://docs.rexglue.com/)**. The project combines ahead-of-time PowerPC-to-C++ recompilation with profiling-driven native x86-64 C++ subsystem lifts (`REX_HOOK_RAW` / `REX_MIDASM_HOOK`), inspired by [F1_CE_PS3](https://github.com/mauricristiano95-hub/F1_CE_PS3).

> [!IMPORTANT]
> **No copyrighted game data is included.** This repository contains only project configuration, build scripts, runtime hooks, SDK patches, and native C++ subsystem replacements. You must supply your own legally dumped Xbox 360 copy of *NASCAR 09*.

---

## Project Progress

| Area | Status | Details |
| :--- | :--- | :--- |
| **Core Recompilation & Boot** | Complete | Full static PPC→C++ recompilation of `default.xex`. Boots cleanly to the title screen, main-menu garage, quick race, full 43-car grids, and race-to-menu round-trips. |
| **Native CPU & Media Lifts** | Complete | Native x86-64 CRT/string/math (24 leaf hooks), SSE/FMA 3×4 affine matrix multiply (`sub_82382108`), `tzcnt` dirty-state bitmask flush (`sub_825663E8`), AVX2 `FastLogx8` HDR luminance reduction (`sub_825BDD50`), EA RefPack/QFS & zlib inflate, EA VP6 video decoder (smooth 720p/368p FMVs), and AVX2/FMA RenderWare Audio Core (RWAC) DSP & codec kernels (incl. IMDCT overlap-add `sub_8264D278` and IIR filter `sub_8260DF98`), compiled with `-march=x86-64-v3`. |
| **Threading & Frame Pacing** | Complete | Monotonic QPC clock, high-resolution waitable-timer frame pacing, Win32 `WaitOnAddress` Job Manager workers, adaptive D3D GPU-fence wait, `_mm_pause` in PPC `db16cyc` spin loops, `EA::Thread::Mutex` fast path, `OnLoad` thread priority demotion, decoupled `RenderLoop` high/unlocked FPS (`nascar09.render_fps`) with D3D9 `PresentationInterval` override, and same-thread 60 Hz EA Apt / HUD UI mid-tick pacing (`nascar09.ui_60fps`) while keeping `SimulationLoop` at retail 30 Hz. |
| **Runtime Stability Fixes** | Complete | Writable `cache:` partition mount (fixes track-entry hangs and replay cache writes), `ResourceTable` & Time-of-Day thread-safety guards, atomic RNA refcounting with pinned-shader teardown protection (fixes main-menu return crash on `PIT_CREW_TOOLS`), finite-timeout mutex delegation, and `pmodel_error.txt` open-storm suppression. |
| **Graphics & Adaptive HDR** | Complete | ReXGlue Xenos GPU backend (D3D12 RTV default; Vulkan FBO supported). A targeted `R32_FLOAT` luminance-only resolve readback patch delivers retail-accurate Xbox 360 daytime adaptive HDR, nighttime lighting, and garage rendering without full-frame readback stalls. Dynamic Paint Booth filter suspension (`CustomCarBakeObj`) lets custom liveries bake, save, and render cleanly in Paint Booth, Garage, and on-track with zero racing overhead. Automatic startup shader pre-compilation (`nascar09.shader_precompile`) reconstructs `45410845.xsh` locally from user game files and seeds all four `.xpso` pipeline manifests (D3D12 RTV/ROV + Vulkan FBO/FSI) with D3D12↔Vulkan `.xsh` cache preservation. |
| **Audio & Input** | Working | Stable 48 kHz audio output via SDL3 WASAPI and full Xbox 360 controller, keyboard, and racing wheel input with native driving-pipeline presets and per-axis steering/throttle/brake/vibration tuning (`src/input/input_hooks.cpp`). |
| **AI Overhaul** | Complete (Phases 1–4) | Toggleable 25-hook AI overhaul (`src/ai/ai_hooks.cpp`, `nascar09.ai_preset="stock"` restores exact retail parity): Phase 1 bug fixes & 43-car 2D threat scan (incl. Hook 6 `[+1.0, -1.0]` speed-only caution/RoadCourse sentinel preservation), Phase 2 retail racecraft expansion (revived `FASTEST_LINE` groove blender, driver ratings `Courtesy`/`Reputation`/`Fitness`/`Intimidation`/`Status`, Speedway & SuperSpeedway drafting, recalibrated `OP_BATTLE` & Courtesy-gated bump-and-run, subtle aero tight, and player-matched slipstream parity), Phase 3 controls/caution/spin improvements (no throttle+brake drag, smooth overspeed/soft-cap cliffs preserving retail TC/ABS, pit-exit/caution forward hazard spacing, `>100 m` caution catch-up fix, caution spin detection, and oncoming-traffic rejoin hold), and Phase 4 fairness (`SpeedComp` anti-rubber-banding `off`/`mild`/`stock`, realistic AI tire wear falloff without snap-back, balanced high-difficulty `AIStrength > 100` physics scaling, and Launcher **AI** tab). |
| **PC QoL & Release Polish** | In Progress | Decoupled 60+ / unlocked render FPS, 60 Hz EA Apt UI, Hor+ widescreen/ultrawide/4:3 aspect-ratio & HUD scaling (`nascar09.aspect_ratio`), native EA Apt Main Menu *Quit to Desktop* hook (`nascar09.apt_quit_menu`), validated `2×2` (`1440p`) and `3×3` (`4K`, with `native_2x_msaa = false` on 4 GB GPUs) resolution scaling, complete controller/wheel presets, offline gameplay/mode soak testing, automatic startup shader pre-compilation, and standalone Setup & Settings Launcher (`nascar09_launcher.exe` with NASCAR 09 Direct2D UI, 7 tabs including AI, SDL3 gamepad navigation & adaptive button prompts, live curve preview, and custom driver name/avatar hooks) implemented and verified. Cross-GPU verification and future physics-rate decoupling remain planned. |

### Performance Snapshot

Measured on a **2-core / 4-thread CPU + NVIDIA GeForce GTX 1050 Ti (8 GB RAM)**:

| Build / Configuration | Scene | FPS | CPU | GPU | Notes |
| :--- | :--- | :---: | :---: | :---: | :--- |
| **Baseline (pre-Phase 3 CPU/threading lifts, without full readback)** | 43-car Michigan Day | 30 | 80%+ | 80%+ | Heavy spin-loop and GPU-fence polling overhead |
| **Baseline (unfiltered `readback_resolve = full`)** | 43-car Michigan Day | 22 | ~37–44% | ~56–65% | Retail-accurate adaptive HDR, stalled by full-frame GPU→CPU resolve readbacks |
| **Current (native lifts + targeted HDR readback patch)** | 43-car Michigan Day | **~30** | **~40%** | **~80%** | Retail-accurate adaptive HDR (`320×180` `R32_FLOAT` luminance target only), stable audio; hardware-limited below 60 FPS on 2C/4T + GTX 1050 Ti |
| **Current (`render_fps = 60`, `ui_60fps = true`)** | Garage & Menus | **60 (locked)** | — | — | Decoupled snapshot-interpolated 60 FPS rendering and 60 Hz EA Apt UI with retail 30 Hz simulation; `render_fps = 0` scales unlocked on faster hardware |

---

## Architecture & Native Lifts

| Path | Responsibility |
| :--- | :--- |
| `src/main.cpp` | `TitleApp` entrypoint, title-layer GPU defaults (`render_target_path=rtv`, `readback_resolve=full`, `readback_resolve_format=36`), writable `cache:` partition mount, clean shutdown callback wiring (`RequestCleanQuit`), `ui.aspect_ratio` / `nascar09.aspect_ratio` sync, and startup/shutdown diagnostics. |
| `src/n09_settings.h` | Defines the `nascar09.*` runtime settings and lock-free atomic mirrors for hot-path hooks. |
| `src/nascar09_hooks.cpp` | Leaf CRT/string/math hooks (24 functions), SSE/FMA 3×4 affine matrix multiply (`sub_82382108`), `ResourceTable` & Time-of-Day mutex/bounds guards, atomic big-endian RNA `AddRef`/`Release` (`sub_82560C08`, `sub_82560C18`, `sub_821E69E8`), pinned-shader teardown protection (`sub_821ED2D8`, `sub_8259FFE0`), `SyncResolveRnaShader` `errorMissing` safety fallback (`sub_821E75A8`), `pmodel_error.txt` suppression, and native clean-quit hooks on `LaunchStore` (`sub_822DA588`) and `ShowMarketplaceUI` (`sub_82215118`). |
| `src/io/` | Native EA RefPack/QFS and zlib decompression replacing `rw::core::codec::ZlibInflate` and libpng zlib, plus in-place EA Apt constant-stream relabeling (`"Xbox LIVE Marketplace"` → `"Quit to Desktop"`, `"View Available Content"` → `"Confirm Quit Game"` in `sub_8244A188`) (`native_inflate.cpp`, `native_inflate_hooks.cpp`). |
| `src/video/` | Native EA VP6 video decoder for smooth FMV playback (`native_vp6.cpp`, `vp6_tables.h`, `native_vp6_hooks.cpp`). |
| `src/audio/` | Native AVX2/FMA RenderWare Audio Core (RWAC) DSP and codec kernels, including 72-float IMDCT overlap-add (`sub_8264D278`) and scalar IIR filter (`sub_8260DF98`) (`rwac_codecs_native.cpp`). |
| `src/threading/` | PPC `db16cyc` spin-loop `_mm_pause` mid-ASM hooks (6 sites), QPC monotonic clock, high-resolution waitable-timer frame pacing, `EA::Thread::Mutex` infinite-lock fast path, Win32 `WaitOnAddress` Job Manager workers, adaptive D3D GPU-fence wait, D3D9 `PresentationInterval` override (`sub_827C7D18`), loop registration (`sub_822518C8`, `sub_82252DD8`, `sub_82252F78`), same-thread 60 Hz EA Apt / HUD mid-tick pacing (`sub_822EE788`, `sub_821F71C8`), and snapshot FPS telemetry (`sub_825ECE00`) (`threading_hooks.cpp`). |
| `src/gpu/` | AVX2 `FastLogx8` native HDR luminance reduction/stabilization (`sub_825BDD50`), dynamic physical-address binding for targeted Xenos resolve readback, Paint Booth `CustomCarBakeObj` dynamic readback-filter suspension & telemetry (`sub_825CD948`, `sub_825BD440`, `sub_825BD5D0`), `tzcnt` dirty-state bitmask flush (`sub_825663E8`), Hor+ 3D camera projection scaling (`sub_8259C9B0`), EA Apt HUD aspect-ratio scaling (`sub_823FEB48`), VP6 pixel-aspect override (`sub_82667220`) (`graphics_hooks.cpp`), and automatic startup shader cache reconstruction + `.xpso` manifest merging (`shader_precompile.h`, `shader_precompile.cpp`). |
| `data/shaders/` | Copyright-clean shader offset/XOR recipe (`n09_xsh_recipe.bin`, zero raw microcode) and four deduplicated hash-only `.xpso` pipeline manifests (`rtv`, `rov`, `fbo`, `fsi`). |
| `src/input/` | Native driving-pipeline controller and racing wheel presets: passive raw-stick capture (`sub_828C5E20`), wheel subtype & live `IsWheel` override (`sub_828C5E18`, `sub_8224D0F8`), non-destructive vibration scaling (`sub_828C5E30`), single-stage steering/throttle/brake shaping with internal curve neutralization (`sub_8224EED8`), and analog damper blending (`sub_8224A598`, `sub_8224A5F0`, `sub_8224A648`) (`input_hooks.cpp`). |
| `src/ai/` | Toggleable AI overhaul hooks (Phases 1–4 complete; 25 hooks: 23 AI overhaul hooks + 2 read-only caution diagnostic hooks): Phase 1 bug fixes & 43-car 2D threat scan (`sub_821D5378`, `sub_821DD420`, `sub_821CFDF0`, `sub_821D5798`, `sub_821DC940`, `sub_821D18F8`, `sub_821D41A0`, `sub_821DA550`, `sub_821DF6D0`), Phase 2 retail racecraft expansion (`sub_821DAB08`, `sub_821E3408`, `sub_821E1460`, `sub_821CF5A8`, `sub_82338B18`), Phase 3 controls/caution/spin recovery (`sub_821DC0E8`, `sub_821D3790`, `sub_821D4D10`, `sub_821D27E8`, `sub_821DBDB8`), Phase 4 anti-rubber-banding & fair physics/tire wear (`sub_82231B78`, `sub_8223B740`, `sub_82362220`, `sub_82359F40`), and read-only caution diagnostics (`sub_82298660`, `sub_822901B8`) (`ai_hooks.cpp`). |
| `src/profile/` | Custom driver name & gamerpic avatar hooks (`sub_828C55D0`, `sub_828C8120`, `sub_828C5678`) with WIC center-crop/scale to `64×64` `D3DFMT_LIN_A8R8G8B8` while keeping existing save folders intact (`profile_hooks.cpp`). |
| `src/launcher/` | Standalone Win32 + Direct2D + SDL3 Setup & Settings Launcher (`nascar09_launcher.exe`) with authentic NASCAR 09 menus, 7 tabs (incl. AI Overhaul tab), round-trip `nascar09.toml` editing, dump/shader-cache validator, live curve visualizer, Driver Card preview, and adaptive Xbox/PlayStation/Nintendo button prompts. |
| `src/resources/` | Windows `VS_VERSION_INFO` resource scripts (`nascar09.rc`, `nascar09_launcher.rc`) embedding product, version, and copyright metadata. |
| `patches/rexglue-sdk-v0.16.0-targeted-readback.patch` | Minimal SDK patch adding `gpu.xenos.readback_resolve_address` and `gpu.xenos.readback_resolve_format` filtering to both the D3D12 and Vulkan Xenos command processors. |
| `scripts/build_patched_sdk.ps1` | Reproducibly clones/patches ReXGlue SDK `v0.16.0`, rebuilds `rexgpu-xenos-{d3d12,vulkan}.dll`, verifies targeted HDR symbols, and installs them with `.orig` backups. |
| `scripts/package_release.ps1` | Produces clean, portable Release ZIP packages with patched-DLL, hygiene, clean-room `--check-config`, and SHA-256 verification gates plus `README_TESTERS.txt` and `THIRD_PARTY_LICENSES/`. |
| `scripts/update_shader_manifests.py` | Builds, deduplicates, and self-verifies `data/shaders/` against a user's `qkl_boot.ast`, unpacked `default.xex`, and runtime shader cache. |
| `scripts/profile_live.py` | Live Release sampling profiler with linker `.map` symbolization. |

## Technical Documentation

Detailed technical write-ups covering the recompilation pipeline, reverse-engineered guest internals, and all **142** runtime hooks are maintained in [`docs/`](docs/README.md):

- [Recompilation & Architecture](docs/recompilation-and-architecture.md) — Manifest, toolchain, `Nascar09App` lifecycle, lock-free settings mirrors, and profiling workflow.
- [Native Subsystem Lifts](docs/native-subsystem-lifts.md) — CRT/math, AVX2 3×4 matrix multiply, EA RefPack & zlib inflate, On2 VP6.1 video, and RWAudioCore DSP/codecs.
- [Threading & Frame Pacing](docs/threading-and-frame-pacing.md) — Spin-loop pauses, QPC clock, `WaitOnAddress` jobs, GPU-fence wait, decoupled high/unlocked FPS, and 60 Hz EA Apt / HUD pacing.
- [Graphics, Adaptive HDR & Display](docs/graphics-hdr-and-display.md) — Native HDR luminance reduction, targeted `R32_FLOAT` SDK patch, Paint Booth custom car baking, startup shader pre-compilation, Hor+ aspect-ratio/HUD scaling, resolution scaling, and EA Apt *Quit to Desktop*.
- [Runtime Stability Fixes](docs/runtime-stability-fixes.md) — Root-cause fixes for `cache:` hangs, `OnLoad` races, pinned-shader teardown crashes, timed-mutex ticks, and `pmodel_error.txt` churn.
- [Controller & Racing Wheel Pipeline](docs/controller-and-wheel-pipeline.md) — NASCAR 09's 4-layer input stack and the 8-hook native steering/throttle/brake/vibration pipeline.
- [AI Overhaul & Racecraft](docs/ai-overhaul.md) — Reverse-engineered 13-stage AI pipeline, 18 code-verified retail bugs/pitfalls, Phases 1–4 implementations, and future structural extensions.
- [Setup & Settings Launcher & Profile Hooks](docs/launcher-and-profile.md) — Standalone Direct2D + SDL3 launcher (7 tabs incl. AI), adaptive button prompts, dump validator, and custom driver name/avatar hooks.
- [Release Packaging & Distribution](docs/release-packaging.md) — Patched SDK build script, portable release ZIP packager, verification gates, tester requirements, and licensing breakdown.
- [Hook Registry & Guest Addresses](docs/hook-registry.md) — Complete inventory of all 142 hooks (`136 REX_HOOK_RAW` + `6 REX_MIDASM_AT`) and verified guest global addresses.

---

## Roadmap

What remains before a public release:

- [x] **Gameplay & Mode Soak Testing**
  - End-to-end offline verification complete across Paint Booth (custom car creation, DXT1 baking, Garage, and track), Career / Chase for the Cup, Sprint Driver Challenges, Own the Track, Season, Pit Stops, Day/Night tracks, Replays, and Save/Load flows (excluding Xbox LIVE online mode).
- [x] **Shader Pre-Compilation**
  - Automatic startup shader cache reconstruction from user game files (`n09_xsh_recipe.bin` + `src/gpu/shader_precompile.cpp`) and non-destructive `.xpso` pipeline manifests for D3D12 RTV/ROV and Vulkan FBO/FSI with D3D12↔Vulkan cache preservation.
- [x] **Setup & Settings Launcher**
  - Shipped standalone `nascar09_launcher.exe` (Win32 + Direct2D + SDL3 Gamepad) with NASCAR 09-styled 6-tab UI, round-trip `nascar09.toml` editing, 7-file dump & shader-cache validator, live driving-curve & controller visualizer, adaptive Xbox/PlayStation/Nintendo button prompts, and custom driver name/gamerpic avatar hooks (`src/profile/profile_hooks.cpp`).
- [ ] **PC Quality-of-Life Enhancements**
  - [x] Decoupled 60+ / unlocked render FPS (`nascar09.render_fps`), D3D9 `PresentationInterval` override, snapshot interpolation, and decoupled 60 Hz EA Apt UI (`nascar09.ui_60fps`) with retail 30 Hz simulation.
  - [x] Resolution scaling validation (`2×2` / `1440p` with MSAA; `3×3` / `4K` with `native_2x_msaa = false` on 4 GB GPUs), Hor+ aspect-ratio & EA Apt HUD scaling (`nascar09.aspect_ratio`), native EA Apt *Quit to Desktop* menu hook (`nascar09.apt_quit_menu`), and native steering/throttle/brake/vibration controller & racing wheel presets (`nascar09.input_preset`).
  - [ ] Future: decouple internal player and AI physics rates so simulation tick rates above 30 Hz run at normal 1× game speed.
- [x] **AI Overhaul**
  - [x] Phase 1: Retail bug fixes & 43-car spatial awareness foundation (outside passing, `FASTEST_LINE` drafting, 2D threat scan, >179 mph waypoint fill, wreck avoidance + passed-hazard clearing, quarter-panel awareness, blind-merge guards).
  - [x] Phase 2: Retail racecraft expansion — revived `FASTEST_LINE` multi-groove blender, driver ratings (`Courtesy`/`Reputation`/`Fitness`/`Intimidation`/`Status`), Speedway & SuperSpeedway drafting, recalibrated `OP_BATTLE` & bump-and-run, subtle aero tight, and player-matched slipstream parity.
  - [x] Phase 3: Smooth throttle/brake transitions (preserving retail TC/ABS and steering), pit-road/caution spacing & `>100 m` catch-up, caution spin detection, and oncoming-traffic rejoin hold.
  - [x] Phase 4: Anti-rubber-banding (`off`/`mild`/`stock`), fair AI tire wear & high-difficulty physics scaling, and Launcher AI tab.
- [ ] **Release Packaging & Cross-GPU Testing**
  - [x] Automated patched-SDK build (`scripts/build_patched_sdk.ps1`), portable release packager (`scripts/package_release.ps1` with patched-DLL, hygiene, clean-room, and SHA-256 gates), Windows version resources, and tester guide (`v0.2.0`).
  - [ ] Cross-GPU verification across NVIDIA, AMD, and Intel GPUs on both D3D12 and Vulkan.

---

## Runtime Settings

### `nascar09.*` Hooks & Features

Registered in `src/n09_settings.h`:

| Setting | Default | Locked In-Game | Description |
| :--- | :---: | :---: | :--- |
| `nascar09.native_crt_math` | `true` | No | Use native x86-64 CRT, memory, string, and math hooks (incl. `sub_82382108` and `sub_825663E8`). |
| `nascar09.native_inflate` | `true` | No | Use native EA RefPack/QFS and zlib inflate. |
| `nascar09.native_vp6` | `true` | No | Use native EA VP6 video decoder. |
| `nascar09.native_rwac_dsp` | `true` | No | Use native AVX2/FMA RWAudioCore DSP and codec kernels. |
| `nascar09.spin_pauses` | `true` | No | Emit `_mm_pause` in PPC `db16cyc` spin loops and enable adaptive GPU-fence wait. |
| `nascar09.smart_frame_wait` | `true` | No | Use high-resolution waitable timer in `FixedTimestepThread::IsReadyToStep`. |
| `nascar09.native_threading` | `true` | Yes | Use native `EA::Thread` mutex fast path, adaptive yield, QPC clock, and `OnLoad` priority demotion. |
| `nascar09.native_job_sync` | `true` | Yes | Use Win32 `WaitOnAddress` for Job Manager worker threads. |
| `nascar09.hdr_lum_stabilize` | `true` | No | Stabilize native HDR luminance readback (temporal median + invalid-frame rejection). |
| `nascar09.targeted_hdr_readback` | `true` | No | Dynamically bind `gpu.xenos.readback_resolve_address` to the HDR luminance texture. |
| `nascar09.shader_precompile` | `true` | No | Reconstruct `45410845.xsh` locally from user game files and merge hash-only `.xpso` manifests (RTV, ROV, FBO, FSI) at startup. |
| `nascar09.render_fps` | `60` | No | Target `RenderLoop` FPS (`0` = unlocked, `30` = retail, `60+` = interpolated high FPS; overrides D3D9 `PresentationInterval`). |
| `nascar09.ui_60fps` | `true` | No | Decouple EA Apt / HUD UI updates to 60 Hz via same-thread mid-tick updates when `render_fps > 30` or unlocked. |
| `nascar09.apt_quit_menu` | `true` | No | Relabel Main Menu *Xbox LIVE Marketplace* to *Quit to Desktop* and exit cleanly. |
| `nascar09.aspect_ratio` | `"auto"` | No | 3D Hor+ camera and EA Apt HUD aspect ratio (`auto`, `16:9`, `16:10`, `21:9`, `32:9`, `4:3`, `3:2`, `5:4`, or custom `W:H`). |
| `nascar09.input_preset` | `"default"` | No | Native controller/wheel preset (`default`, `gamepad_precision`, `gamepad_smooth`, `wheel_270`, `wheel_540`, `wheel_900`). |
| `nascar09.force_wheel_mode` | `false` | No | Force `XINPUT_DEVSUBTYPE_WHEEL` (`0x02`) and native wheel mode regardless of `input_preset`. |
| `nascar09.steering_*` | `0` / `-1` | No | Per-axis steering overrides: `steering_linearity` (`0..4.0`), `steering_deadzone` (`-1..0.5`), `steering_saturation` (`0..1.0`), `steering_gain` (`0..5.0`, wheel rotation lock), `steering_sensitivity` (`0..3.0`), `steering_damping` (`-1..1.0`, gamepad speed-damper blend). |
| `nascar09.throttle_*` | `0` / `-1` | No | Per-axis throttle overrides: `throttle_linearity`, `throttle_deadzone`, `throttle_saturation`, `throttle_sensitivity`, `throttle_damping`. |
| `nascar09.brake_*` | `0` / `-1` | No | Per-axis brake overrides: `brake_linearity`, `brake_deadzone`, `brake_saturation`, `brake_sensitivity`, `brake_damping`. |
| `nascar09.vibration_scale` | `-1.0` | No | Controller vibration intensity multiplier (`-1` = preset `1.0`, `0.0` = off, `0.0..2.0`). |
| `nascar09.profile_name` | `""` | No | Custom in-game Xbox Live driver name (max 15 ASCII chars); preserves existing save folders. |
| `nascar09.profile_avatar` | `""` | No | Custom PNG/JPG/BMP gamerpic avatar (center-cropped to `64×64` `D3DFMT_LIN_A8R8G8B8`). |
| `nascar09.ai_preset` | `"enhanced"` | No | AI overhaul master preset (`"stock"` bypasses all AI hooks for retail parity, `"enhanced"`, `"simulation"`). |
| `nascar09.ai_rubber_banding` | `"off"` | No | AI `SpeedComp` rubber-banding mode (`"off"`, `"mild"` `±2.5%`, `"stock"`). |
| `nascar09.ai_bugfixes` | `true` | No | Enable Phase 1 retail AI bug fixes and 43-car threat scanning (`src/ai/ai_hooks.cpp`). |
| `nascar09.ai_racecraft` | `true` | No | Enable Phase 2 retail AI racecraft expansion (groove blender, driver ratings, drafting, aero tight, slipstream parity). |
| `nascar09.ai_controls` | `true` | No | Enable Phase 3 retail AI controls smoothness, caution/pit spacing, and spin recovery. |
| `nascar09.ai_fair_physics` | `true` | No | Enable Phase 4 fair AI tire wear falloff and balanced high-difficulty physics scaling. |

### Title-Layer GPU Defaults (`src/main.cpp`)

Applied at the `kTitle` configuration layer (overridable by user config/CLI):

| Setting | Title Default | Purpose |
| :--- | :---: | :--- |
| `gpu.d3d12.render_target_path` | `"rtv"` | Reliable, high-performance D3D12 render target path. |
| `gpu.xenos.readback_resolve` | `"full"` | Retail-accurate same-frame adaptive HDR luminance readback. |
| `gpu.xenos.readback_resolve_format` | `36` | Filters resolve readback to `ColorFormat::k_32_FLOAT` (HDR luminance target) when using the patched SDK. |

> **Resolution Scaling Notes:** With `gpu.resolution_scale_x` / `gpu.resolution_scale_y`, `2×2` (`2560×1440`) runs cleanly with `gpu.xenos.native_2x_msaa = true`. On 4 GB GPUs (e.g., GTX 1050 Ti), `3×3` (`3840×2160`) requires `gpu.xenos.native_2x_msaa = false`.

---

## Requirements (Windows)

- **Visual Studio 2026** with *Desktop development with C++* and *C++ Clang Compiler for Windows* (**Clang 22+**)
- **CMake 3.25+** and **Ninja**
- **Windows 10/11 SDK** (includes `fxc.exe` / `dxc.exe`)
- **[ReXGlue SDK v0.16.0](https://github.com/rexglue/rexglue-sdk/releases/tag/v0.16.0)** (`rexglue-sdk-0.16.0-win-amd64.zip`)

## Building & Running

1. Extract `rexglue-sdk-0.16.0-win-amd64.zip` and update `scripts/env.ps1` if your SDK, Visual Studio, or Windows SDK paths differ.
2. Place (or junction) your own extracted *NASCAR 09* game files in `assets/` so that `assets/default.xex` exists.
3. Configure and build Release from PowerShell:

```powershell
. .\scripts\env.ps1
cmake -S . -B H:\recomp\n09_rexglue\build -G "Ninja Multi-Config" `
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ `
    -DCMAKE_PREFIX_PATH="$env:CMAKE_PREFIX_PATH"
cmake --build H:\recomp\n09_rexglue\build --config Release -j 2
```

*(Adjust `-j` to match your CPU thread count; `-j 2` is tuned for 2C/4T machines with 8 GB RAM.)*

4. Launch via the Setup & Settings Launcher (recommended):

```powershell
H:\recomp\n09_rexglue\build\Release\nascar09_launcher.exe
```

Or launch `nascar09.exe` directly with your extracted game data root:

```powershell
H:\recomp\n09_rexglue\build\Release\nascar09.exe --game_data_root="<path-to-game-files>"
```

5. *(Optional)* Package a clean, portable Release ZIP (with `README_TESTERS.txt`, licenses, shader manifests, and SHA-256 checksums):

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\package_release.ps1 -Version v0.2.0
```

### Optional (Recommended): Targeted HDR Readback SDK Patch

The repository includes [`patches/rexglue-sdk-v0.16.0-targeted-readback.patch`](patches/rexglue-sdk-v0.16.0-targeted-readback.patch) for **ReXGlue SDK v0.16.0**. Applying it and rebuilding `rexgpu-xenos-d3d12.dll` and `rexgpu-xenos-vulkan.dll` restricts `readback_resolve = full` strictly to the single `R32_FLOAT` HDR luminance texture, maintaining locked 30 FPS with retail-accurate HDR lighting.

Unpatched SDK binaries still run cleanly (the HDR hook logs a one-time warning when setting `gpu.xenos.readback_resolve_address` fails and falls back to unfiltered readback).

---

## Legal & Assets Notice

- This project is an independent fan preservation/recompilation effort and is **not** affiliated with, endorsed by, or sponsored by Electronic Arts, EA Sports, NASCAR, or Microsoft.
- Do **not** commit or distribute copyrighted game files (`default.xex`, `*.ast`, `assets/`), generated recompiled C++ (`generated/`), or Xbox 360 SDK files.

## AI Disclosure

This project is developed with extensive assistance from AI coding tools—specifically **Google DeepMind's Antigravity**—under the direction, testing, and review of **JCesar79**. AI assistance has been used across:

- Reverse engineering analysis and function identification notes
- Build system, toolchain, and manifest configuration
- Authoring and refactoring hooks (`REX_HOOK_RAW` / `REX_MIDASM_HOOK`) and native C++ subsystem lifts
- Debugging runtime, audio, and graphics issues against original Xbox 360 hardware captures
- Documentation and repository scaffolding

All commits, design decisions, test runs against real game data, and releases remain directed and verified by the human maintainer.

## License

Original source code, scripts, and documentation in this repository are licensed under the **[MIT License](LICENSE)** (`Copyright (c) 2026 JCesar (JCesar79)`).

Note: **ReXGlue SDK** runtime DLLs shipped with compiled builds are licensed under **BSD-3-Clause** (along with permissive third-party notices bundled in `THIRD_PARTY_LICENSES/` by `scripts/package_release.ps1`). Only the build-time **`rexglue.exe`** codegen tool is **GPL-2.0-or-later** due to GNU binutils `ppc-dis.c`; per `rexglue-NOTICE.txt`, titles built with the SDK do not link that code and `rexglue.exe` is not distributed with release bundles.
