---
trigger: glob
description: "Rules for the recompiled PPC output and XD3D shim-map reverse engineering."
globs: "generated/**, docs/xd3d-shim-map.md, scripts/gen_index.py"
---
# Generated Code & XD3D Shim-Map Guidelines

- **Never read `generated/default/*.cpp` directly** (158 files, ~1 MB each). Use `scripts/gen_index.py` instead (`build`, `info`, `callers`, `callees`, `import`, `offset`, `dump --max N`). The cached pickle index lives at `H:\recomp\n09_rexglue\tmp\gen_index.pkl` (~30 s to build once, <0.3 s per query); rebuild only after regenerating `generated/default/`.
- **Avoid PowerShell quoting bugs for batch queries:** for multi-step Python analysis against `gen_index.pkl`, write a scratch `.py` file under `H:\recomp\n09_rexglue\tmp\` and run `python H:\recomp\n09_rexglue\tmp\q.py` rather than passing nested quotes to `python -c`.
- **Dump sparingly:** cap `dump --max` at ~120 lines, and inspect function metadata (`info`: callees, callers, imports, `r3` offsets, dirty masks) before dumping PPC bodies.
- **Check the ReXGlue SDK spec first:** the authoritative `Group::kXD3D` shim list (330 entries, `function_set` rules, `gpr_mask`/`fpr_mask`), `kXD3DRequiredFunctions` (28 entries), `DeviceLayout` XDK build table (`kXD3DDeviceOffsets`), `DeviceConstants`/`DeviceRegisters` layouts, and Xenos register/fetch bitfields live in `H:\recomp\n09_rexglue\rexglue-sdk-dev` (`include/rex/kernel/shim.h`, `include/rex/kernel/xd3d.h`, `src/kernel/shim/function.h`, `src/kernel/shim/xd3d.cpp`, `src/codegen/codegen_writer.cpp`, `include/rex/xenos/{register,fetch}.h`).
- **Known static library bounds in `assets/default.xex` (`D3D9 2.0.6534`):**
  - `xgraphics.lib`: `0x82798000`–`0x8279C9FF` (plus COMDAT-folded inline `XGSurfaceSize` at `0x82561BC8`)
  - `d3d9.lib`: `0x827BC000`–`0x827E27BF` (RenderState/SamplerState handlers: `0x827C6400`–`0x827C8737` + `0x827C9018`)
  - `d3dx9.lib` texture loaders: `0x827E27C0`–`0x827E4FFF`
  - Game D3D wrappers (not shims): `0x82561B00`–`0x8257BFFF`
- **Record findings in `docs/xd3d-shim-map.md`** only, with a confidence tag (H/M/L) and evidence. Do not edit `nascar09_manifest.toml` `[shim]` until ReXGlue v0.17 is on `main` and `rexglue list shim --group xd3d` is available.
- **ReXGlue SDK trees are read-only for this task:** `H:\recomp\n09_rexglue\rexglue-sdk-dev` is the v0.17 `development` worktree, and `rexglue-sdk-src` holds the local HDR patches. Do not modify, rebuild or reset either without explicit approval.
- **Keep the repo tidy:** scratch output, temporary scripts, and indexes go under `H:\recomp\n09_rexglue\tmp`, never into the repo or the conversation folder by relative path.
