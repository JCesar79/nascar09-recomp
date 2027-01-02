---
name: xd3d-shim-map
description: Workflow for locating, verifying, or updating NASCAR 09's Direct3D / XGraphics / D3DX functions in the recompiled PPC output and recording them in docs/xd3d-shim-map.md for the ReXGlue v0.17 XD3D renderer.
---

# XD3D Shim Mapping

Goal: maintain a verified, complete `docs/xd3d-shim-map.md` (and later populate `[shim]` in `nascar09_manifest.toml`) for all `Group::kXD3D` shims. Follow `.agents/rules/04-generated-and-xd3d.md`.

## Steps

1. **Read the SDK spec first** (`H:\recomp\n09_rexglue\rexglue-sdk-dev`, read-only):
   - `include/rex/kernel/shim.h`: complete `Group::kXD3D` registry, `function_set` pairs, `gpr_mask`/`fpr_mask`.
   - `src/kernel/shim/function.h`: `kXD3DRequiredFunctions` (28 required entries).
   - `src/codegen/codegen_writer.cpp`: `kXD3DDeviceOffsets` (check XEX2 `D3D9` build — NASCAR 09 is `6534 >= 5632`, so `constants_offset=0x480`, `registers_offset=0x2880`, `dirty_masks_offset=0x0`, `ring_buffer_offset=0x30` are built-in).
   - `include/rex/kernel/xd3d.h` & `include/rex/xenos/{register,fetch}.h`: exact `DeviceConstants`, `DeviceRegisters`, and `TextureFetch` offsets and bitfields.
2. **Build / load the fast Python index** (rebuild only after regenerating `generated/default/`):
   - `python scripts/gen_index.py build` -> caches `H:\recomp\n09_rexglue\tmp\gen_index.pkl`.
   - Query in <0.3 s: `info <sub>`, `callers <sub>`, `callees <sub>`, `import <regex>`, `offset <int> --lo 0x827BC000 --hi 0x827E4000`, `dump <sub> --max 100`.
3. **Locate & verify by functional strategy:**
   - **Lifecycle & Present:** anchor on `Vd*` imports (`import ^Vd`), walk callers up to `Direct3D_CreateDevice`, `D3D__Initialize*`, `D3D__UninitializeDevice`, `D3DDevice_Swap`, `D3DDevice_Present`.
   - **Resource bindings:** check `D3DDevice_UnsetAll` callees (lists all 8 binding setters at once) and `D3DResource_AddRef` callers (enumerates every `Get*` function present in the binary and proves missing ones are `0`).
   - **RenderStates & SamplerStates:** scan `0x827C6400`–`0x827C8737` (plus `0x827C9018` for `ScissorTestEnable`) and match each function's exact `DeviceRegisters` (`0x2880 + off`) or `TextureFetch` (`0x480 + sampler*24`) offset + `rlwimi`/`rlwinm` bit range (`PPC bit p == C bit 31 - p`).
   - **Draws, Clears, Tiling:** anchor on functions flushing all 5 dirty masks (`0, 8, 16, 24, 32`) and `f1` float-arg users (`Clear`, `ClearF`, `BeginTiling`, `EndTiling`, `Resolve`). Watch out for `Begin/End/RunCommandBuffer` (`0x827D3F38`/`4568`/`4710`), which also flush dirty masks.
   - **XGraphics / D3DX:** check callers of `D3D__SetTextureHeader` (`xgraphics.lib` at `0x82798000`–`0x8279C9FF`) and `D3DTexture_GetSurfaceLevel` (`d3dx9.lib` at `0x827E27C0`–`0x827E4FFF`). Inline XDK helpers like `XGSurfaceSize` may be COMDAT-folded into game code (`0x82561BC8`).
4. **Validate programmatically** against `include/rex/kernel/shim.h` and `gen_index.pkl` (0 missing names, 0 extra names, 0 invalid/duplicate addresses, all 28 required entries present).
5. **Record** in `docs/xd3d-shim-map.md` with confidence (H/M/L) and evidence. Do **not** edit `nascar09_manifest.toml` `[shim]` until v0.17 is on `main`.

## Gotchas

- **1-insn public thunks vs bodies:** `SetRenderTarget` (`0x827C9160` / thunk `0x827C97A0`), `D3DTexture_GetLevelDesc` (`0x827C2EA0` / thunk `0x827C3E68`), `D3DVolumeTexture_GetLevelDesc` (`0x827C2FA0` / thunk `0x827C3FE8`), and `D3D__Lock3DSurface` (`0x827C36B8` / thunk `0x827C40A0`) have internal callers calling the body directly; prefer the body address and note the thunk.
- **Game wrappers near `0x8256xxxx`:** e.g. `sub_82561C38` wraps `sub_827D6508` (`BlockUntilIdle`); always verify a candidate is inside `d3d9.lib`/`xgraphics.lib`/`d3dx9.lib` (unless it is a verified COMDAT-folded inline like `XGSurfaceSize`).
- **Bitfield traps:** verify `register.h` directly — e.g. `PA_SU_VTX_CNTL` (`R+0x140` bit 0) is `HalfPixelOffset`, while `PA_SU_SC_MODE_CNTL` (`R+0xC8` bit 21) is `PrimitiveResetEnable`.
- **XD3D unsupported features in NASCAR 09:** CPU readback of resolve targets (HDR luminance `sub_825BDD50`, Paint Booth `CustomCarBake` `sub_825BD440`, screenshot `sub_82251D70`) and D3D Command Buffers (`sub_827D3F38`/`4568`/`4710`).
