---
name: build-check
description: Compiles nascar09-recomp using the repository environment and CMake presets while keeping terminal output minimal to save context tokens.
---
# Skill: Build Check

## Goal
Verify that `nascar09-recomp` compiles cleanly without wasting tokens scanning `CMakeLists.txt` or dumping full build logs.

## Steps
1. Source the environment via `scripts/env.ps1` if required by the current shell.
2. Check `CMakePresets.json` ONLY if the user has not specified a preset name; otherwise use the requested preset directly.
3. Do NOT read `CMakeLists.txt` unless diagnosing a specific linker, include-path, or target error.
4. Run the CMake configure/build command with quiet/non-verbose flags.
5. **Output Limit:**
   - On success: report `BUILD PASSED`, the preset used, and any newly introduced warnings (max 10 lines).
   - On failure: report `BUILD FAILED` and include ONLY the first 25-30 lines of the primary compiler/linker error.
