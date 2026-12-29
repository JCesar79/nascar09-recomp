# NASCAR 09 Recompilation — Technical Documentation

This directory documents the engineering, reverse-engineering findings, runtime architecture, native C++ subsystem lifts, stability fixes, and PC quality-of-life hooks powering the Windows x86-64 static recompilation of **NASCAR 09 (Xbox 360, Title ID `45410845`, Media ID `1FD89D56`)** on **[ReXGlue SDK v0.16.0](https://docs.rexglue.com/)**.

---

## Documentation Index

| Guide | Description |
| :--- | :--- |
| [recompilation-and-architecture.md](recompilation-and-architecture.md) | ReXGlue project layout, CMake/Clang toolchain, `OBJECT` library requirement, `Nascar09App` lifecycle, lock-free `N09Settings` mirrors, and live profiling workflow. |
| [native-subsystem-lifts.md](native-subsystem-lifts.md) | Profiling-driven native x86-64/AVX2/FMA replacements for CRT/math, 3×4 matrix multiply, EA RefPack & zlib inflate, On2 VP6.1 video, and RWAudioCore DSP/codecs. |
| [threading-and-frame-pacing.md](threading-and-frame-pacing.md) | Spin-loop `_mm_pause` hooks, QPC clock, waitable-timer pacing, `WaitOnAddress` jobs, GPU-fence wait, decoupled high/unlocked `RenderLoop` FPS, and 60 Hz EA Apt / HUD pacing. |
| [graphics-hdr-and-display.md](graphics-hdr-and-display.md) | Xenos GPU backend configuration, native HDR luminance reduction, targeted `R32_FLOAT` SDK readback patch, Paint Booth custom car baking, startup shader pre-compilation, Hor+ aspect-ratio/HUD scaling, resolution scaling, and EA Apt *Quit to Desktop*. |
| [runtime-stability-fixes.md](runtime-stability-fixes.md) | Root-cause analysis and fixes for track-entry `cache:` hangs, `OnLoad` races, pinned-shader teardown crashes (`PIT_CREW_TOOLS`), timed-mutex ticks, and `pmodel_error.txt` churn. |
| [controller-and-wheel-pipeline.md](controller-and-wheel-pipeline.md) | Disassembly of NASCAR 09's 4-layer input stack and how the 8-hook native pipeline delivers responsive steering, throttle, brake, vibration, and racing wheel presets. |
| [ai-overhaul.md](ai-overhaul.md) | Reverse-engineered 13-stage AI pipeline, 18 code-verified retail bugs/pitfalls, Phases 1–4 implementations, and future structural extensions. |
| [launcher-and-profile.md](launcher-and-profile.md) | Standalone Direct2D + SDL3 Setup & Settings Launcher (`nascar09_launcher.exe`, 7 tabs incl. AI), adaptive controller button prompts, and the 3 custom driver name & gamerpic avatar hooks. |
| [release-packaging.md](release-packaging.md) | Reproducible patched-SDK build script, portable release ZIP packager, verification gates, Windows version resources, tester requirements, and licensing breakdown. |
| [hook-registry.md](hook-registry.md) | Mechanically verified registry of all **142** hooks (`136 REX_HOOK_RAW` + `6 REX_MIDASM_AT`) grouped by source file, plus key guest addresses and struct offsets. |
| [assets/README.md](assets/README.md) | Comprehensive, empirically verified technical reference of all **47,543** NASCAR 09 assets split across 8 in-game subsystem guides (`BGFA`, vehicles, textures, `.RSF` models, tracks, audio/video, EA Apt UI, configs). |
| [content-manager-plan.md](content-manager-plan.md) | Master architectural blueprint for the zero-headache **NASCAR 09 Content Manager** (`nascar09_content_manager.exe`), zero-repack VFS overlay deployment, and native format converter suite. |

---

## At a Glance

- **Recompilation toolkit:** ReXGlue SDK `v0.16.0` (AOT PowerPC → C++23 with Clang 22, `-march=x86-64-v3 -fno-math-errno`).
- **Total runtime hooks:** **142** (`136` function-level `REX_HOOK_RAW` + `6` mid-function `REX_MIDASM_AT`).
  - `src/nascar09_hooks.cpp`: **42**
  - `src/ai/ai_hooks.cpp`: **25**
  - `src/threading/threading_hooks.cpp`: **24** (`18 REX_HOOK_RAW` + `6 REX_MIDASM_AT`)
  - `src/audio/rwac_codecs_native.cpp`: **20**
  - `src/io/native_inflate_hooks.cpp`: **8**
  - `src/input/input_hooks.cpp`: **8**
  - `src/gpu/graphics_hooks.cpp`: **8**
  - `src/video/native_vp6_hooks.cpp`: **4**
  - `src/profile/profile_hooks.cpp`: **3**
- **Optional SDK patch:** [`patches/rexglue-sdk-v0.16.0-targeted-readback.patch`](../patches/rexglue-sdk-v0.16.0-targeted-readback.patch) (3 files, adding `gpu.xenos.readback_resolve_address` and `gpu.xenos.readback_resolve_format` filtering to D3D12 and Vulkan Xenos command processors).

---

## Maintenance Convention

This `docs/` suite is maintained alongside the root [`README.md`](../README.md). Whenever a change lands:

1. Add or update the corresponding row in [`hook-registry.md`](hook-registry.md) if any `REX_HOOK_RAW` or `REX_MIDASM_AT` hook or guest address changes.
2. Document the design rationale, guest memory layouts, and edge cases in the matching subsystem guide in `docs/`.
3. Keep the summary tables, roadmap checkboxes, and runtime setting list in root [`README.md`](../README.md) in sync.
4. Keep all documentation public-ready (no copyrighted assets, generated PPC dumps, or speculative claims).
