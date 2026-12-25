# NASCAR 09 (Xbox 360) — Static Recompilation

A clean-slate static recompilation of **NASCAR 09** (Xbox 360, Title ID `45410845`, Media ID `1FD89D56`) built on **[ReXGlue SDK v0.16.0](https://docs.rexglue.com/)**, combining ahead-of-time PowerPC-to-C++ recompilation with profiling-driven native PC C++ subsystem lifting (`REX_HOOK` / `REX_DETOUR`, inspired by [F1_CE_PS3](https://github.com/JCesar79/F1_CE_PS3)).

> **No game data is included.** This repository contains only project configuration, build scripts, hooks, and native C++ replacements. You must supply your own legally dumped Xbox 360 copy of NASCAR 09.

## Status

- **Phase 0:** ReXGlue SDK `v0.16.0` setup, project scaffold, and private repository initialization.
- **Phase 1:** Baseline codegen, Release build, boot check, and graphics parity verification (Garage, Daytime Adaptive HDR, Nighttime).
- **Phase 2 (Planned):** Port verified Tier-1 native C++ lifts (CRT/math, RefPack/EA zlib inflate, EA VP6 video decoder, RenderWare Audio Core codecs).
- **Phase 3 (Planned):** Audio pacing verification and optional native event-driven WASAPI `IAudioDriver`.
- **Phase 4 (Planned):** Tracy-guided Tier-2 native C++ lifting of hot Xenon subsystems (transforms/skinning, culling, physics/AI, UI hot paths).

## Requirements (Windows)

- **Visual Studio 2026** with *Desktop development with C++* and *C++ Clang Compiler for Windows* (**Clang 22+**)
- **CMake 3.25+** and **Ninja**
- **Windows 10/11 SDK** (includes `fxc.exe` / `dxc.exe`)
- **[ReXGlue SDK v0.16.0](https://github.com/rexglue/rexglue-sdk/releases/tag/v0.16.0)** (`rexglue-sdk-0.16.0-win-amd64.zip`)

## Building

1. Extract `rexglue-sdk-0.16.0-win-amd64.zip` and update `scripts/env.ps1` if your SDK or Visual Studio paths differ.
2. Place (or junction) your own extracted NASCAR 09 game files in `assets/` so that `assets/default.xex` exists.
3. From PowerShell:

```powershell
. .\scripts\env.ps1
cmake -S . -B H:\recomp\n09_rexglue\build -G "Ninja Multi-Config" `
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ `
    -DCMAKE_PREFIX_PATH="$env:CMAKE_PREFIX_PATH"
cmake --build H:\recomp\n09_rexglue\build --config Release -j 2
```

*(Adjust `-j` to match your CPU thread count; `-j 2` is tuned for 2C/4T machines with 8 GB RAM.)*

## Legal & Assets Notice

- This project is an independent fan preservation/recompilation effort and is **not** affiliated with, endorsed by, or sponsored by Electronic Arts, EA Sports, NASCAR, or Microsoft.
- Do **not** commit or distribute copyrighted game files (`default.xex`, `*.ast`, `assets/`), generated recompiled C++ (`generated/`), or Xbox 360 SDK files.

## AI Disclosure

This project is developed with extensive assistance from AI coding tools—specifically **Google DeepMind's Antigravity**—under the direction, testing, and review of **JCesar79**. AI assistance has been used across:

- Reverse engineering analysis and function identification notes
- Build system, toolchain, and manifest configuration
- Authoring and refactoring hooks (`REX_HOOK` / `REX_DETOUR`) and native C++ subsystem lifts
- Debugging runtime, audio, and graphics issues against original Xbox 360 hardware captures
- Documentation and repository scaffolding

All commits, design decisions, test runs against real game data, and releases remain directed and verified by the human maintainer.

## License

Original source code, scripts, and documentation in this repository are licensed under the **[MIT License](LICENSE)** (`Copyright (c) 2026 JCesar (JCesar79)`).

Note: **ReXGlue SDK** is a separate external dependency distributed under **GPL-2.0-or-later** (see `rexglue-NOTICE.txt` in the SDK archive). If you distribute compiled binaries linked against the ReXGlue SDK, you must comply with the SDK's license terms.
