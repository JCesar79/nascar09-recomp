---
trigger: always_on
description: "Core context-economy guards, subsystem doc map, and log limits for nascar09-recomp."
---
# Project Rules: nascar09-recomp

## 1. Context & Token Economy (Mandatory)
- NEVER read `README.md` in full or scan the entire `docs/` directory.
- NEVER read large source files in full:
  - `src/ai/ai_hooks.cpp` (~113 KB)
  - `src/video/native_vp6.cpp` (~58 KB)
  - `src/launcher/launcher_main.cpp` (~56 KB)
  - `src/audio/rwac_codecs_native.cpp` (~52 KB)
  - `src/launcher/launcher_widgets.cpp` (~51 KB)
  - `src/launcher/launcher_config.cpp` (~38 KB)
  - `src/io/native_inflate.cpp` (~38 KB)
- ALWAYS search by symbol, function name, or string first (e.g., `rg -n` / `Select-String`) to locate exact line numbers, then read only a targeted window (~80 lines around the match).
- NEVER inspect binary shader caches (`data/shaders/*.xpso`, `data/shaders/*.bin`) or `patches/` unless explicitly requested.

## 2. Subsystem Map (Read ONLY the doc for the active task)
- Architecture & Recomp: `docs/recompilation-and-architecture.md`, `nascar09_manifest.toml`
- AI (`src/ai/`): `docs/ai-overhaul.md`
- GPU & Shaders (`src/gpu/`): `docs/graphics-hdr-and-display.md`
- Input & Wheel (`src/input/`): `docs/controller-and-wheel-pipeline.md`
- Launcher & Profile (`src/launcher/`, `src/profile/`): `docs/launcher-and-profile.md`
- Threading & Frame Pacing (`src/threading/`): `docs/threading-and-frame-pacing.md`
- Native Audio/Video/IO (`src/audio/`, `src/video/`, `src/io/`): `docs/native-subsystem-lifts.md`
- Runtime Stability: `docs/runtime-stability-fixes.md`
- General Hooks (`src/nascar09_hooks.cpp`): `docs/hook-registry.md`
- Release & Packaging: `docs/release-packaging.md`
- Build & SDK: `CMakePresets.json`, `scripts/env.ps1`, `scripts/build_patched_sdk.ps1`
- XD3D / ReXGlue v0.17 migration & recompiled code search: `docs/xd3d-shim-map.md`, `scripts/gen_index.py` (see `04-generated-and-xd3d.md`)

## 3. Terminal & Log Limits
- When running builds (CMake/Ninja/MSBuild), NEVER dump full verbose logs into context. Filter or truncate output to the first 30 lines of errors/warnings.
- When running `scripts/profile_live.py`, output only aggregated summaries, never raw frame-by-frame dumps.

## 4. Response & Edit Style
- Be concise and direct. Prefer minimal, targeted diffs over rewriting whole files.
- Do not modify files outside the requested subsystem.
