---
name: build-check
description: Compiles nascar09-recomp on Windows AMD64 using scripts/env.ps1 and the exact win-amd64 CMakePresets.json presets with minimal terminal output.
---
# Skill: Build Check (nascar09-recomp)

## Goal
Verify that `nascar09-recomp` compiles cleanly without reading `CMakeLists.txt` or `CMakePresets.json` and without dumping verbose build logs into context.

## Known Build Configuration (Do NOT re-scan build files)
- **Environment script:** `. .\scripts\env.ps1` (loads VS 2026 + Clang + Ninja + ReXGlue SDK v0.16.0)
- **Configure preset:** `win-amd64` (output dir: `out/build/win-amd64`)
- **Build presets:**
  - `win-amd64-release` (default for gameplay/perf checks)
  - `win-amd64-relwithdebinfo` (use when profiling or debugging crashes)
  - `win-amd64-debug` (use only when explicitly requested)
- **Targets:**
  - `nascar09` (main game + `nascar09_common` hooks)
  - `nascar09_launcher` (standalone Win32/D2D/SDL3 launcher)

## Steps
1. Source the toolchain in PowerShell:
   ```powershell
   . .\scripts\env.ps1
   ```
2. **Configure ONLY if `out/build/win-amd64/build.ninja` does not exist** (or if `CMakeLists.txt` was modified):
   ```powershell
   cmake --preset win-amd64
   ```
3. **Build only the affected target** to save time and output:
   - Game / hooks / native lifts (`src/` outside `src/launcher/`):
     ```powershell
     cmake --build --preset win-amd64-release --target nascar09
     ```
   - Launcher UI / config (`src/launcher/`):
     ```powershell
     cmake --build --preset win-amd64-release --target nascar09_launcher
     ```
   - Full build (only if both changed or requested):
     ```powershell
     cmake --build --preset win-amd64-release
     ```
   *(Swap `win-amd64-release` for `win-amd64-relwithdebinfo` or `win-amd64-debug` if requested.)*
4. **Do NOT read `CMakeLists.txt`** unless diagnosing a specific linker, include-path, or missing target error.
5. **Output Limit (Mandatory):**
   - On success: report `BUILD PASSED`, preset + target used, and any newly introduced warnings (max 10 lines).
   - On failure: report `BUILD FAILED` and show ONLY the first 25-30 lines of the primary compiler/linker error.
