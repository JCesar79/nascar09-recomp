# XD3D Shim Map (NASCAR 09, `assets/default.xex`)

Status: **complete static mapping (330 / 330 `Group::kXD3D` entries; 309 present, 21 absent/`0`; 28 / 28 required functions mapped)** — prepared ahead of ReXGlue v0.17 (`origin/development` @ `be739684`).
Purpose: populate `[shim]` in `nascar09_manifest.toml` once ReXGlue v0.17 (XD3D) lands on `main`. Do **not** edit `nascar09_manifest.toml` until v0.17 is released and runtime-verified.

## 1. XEX Library Versions & `[xd3d]` Device Layout

Parsed from the XEX2 static-library header of `assets/default.xex`:

- **`D3D9`**: `2.0.6534.16385` (XDK **6534**)
- **`D3DX9`**: `2.0.6534.16385`
- **`XGRAPHC`**: `2.0.6534.16385`

ReXGlue v0.17's built-in `kXD3DDeviceOffsets` table (`src/codegen/codegen_writer.cpp`) selects `{first_build = 5632}` for build `6534`. All four offsets were independently verified against `default.xex`'s recompiled PPC code, so `[xd3d]` manual overrides are **not** needed:

| `[xd3d]` key | Value | Verified PPC evidence |
|---|---|---|
| `dirty_masks_offset` | `0x0` (`0`) | 5× `u64` dirty masks at `+0, +8, +16, +24, +32` (plus `+40` HiZ/tiling) checked by all draws |
| `ring_buffer_offset` | `0x30` (`48`) | Write ptr `+48`, limit `+52`, guarantee `+56` checked before every `KickOff` (`sub_827D6288`) |
| `constants_offset` | `0x480` (`1152`) | `texture_fetch[26][6]` at `+1152`, `vertex_fetch[18][2]` at `+1776`, `vertex_floats` at `+1920`, `pixel_floats` at `+6016`, bools/loops at `+10112..+10271` |
| `registers_offset` | `0x2880` (`10368`) | `DeviceRegisters` (`0x1F0` B): `surface_info` `+0x0`, `color_mask` `+0x5C`, `depth_control` `+0xB4`, `mode_control` `+0xC8`, `copy_control` `+0x198` (`+10776`) |

## 2. Static Library Boundaries in `default.xex`

- **`xgraphics.lib` (`XGRAPHC`)**: `0x82798000`–`0x8279C9FF` (plus COMDAT-folded inline `XGSurfaceSize` at `0x82561BC8`).
- **`d3d9.lib` (`D3D9`)**: `0x827BC000`–`0x827E27BF` (RenderState/SamplerState handlers occupy `0x827C6400`–`0x827C8737` + `0x827C9018`; shader compiler/linker occupies `0x827CA500`–`0x827CB247` and `0x827CBD90`–`0x827D0924` excluding `CreatePixelShader`/`CreateVertexShader`).
- **`d3dx9.lib` (`D3DX9` texture loaders)**: `0x827E27C0`–`0x827E4FFF`.
- **Game D3D wrappers** (not shims): `0x82561B00`–`0x8257BFFF` (e.g., `sub_82561C38` is a 2-insn wrapper calling `sub_827D6508` `D3DDevice_BlockUntilIdle`; `sub_82561CC8` wraps Resolve+Swap; `sub_82562B38` unbinds 16 samplers via `sub_827C4410` `D3DDevice_SetTexture`).

**Confidence key:** **H** = verified by exact PPC signature (`gpr_mask`/`fpr_mask`), struct offsets/bitfields, kernel imports, or unique call-graph relationship; **M** = strong call-graph/signature match needing runtime confirmation on v0.17.

## 3. Core `Group::kXD3D` Shims (108 Direct Entries)

Asterisk (**\***) marks the 28 entries in `kXD3DRequiredFunctions` (`src/kernel/shim/function.h`).
For four entries with a 1-instruction public thunk (`b body`), the body address is listed so both direct game callers (via thunk) and internal D3D callers hit the shim; the thunk address is noted in the evidence column.

### Device Lifecycle, Threading, Sync & Ring Buffer

| Shim name | Address | Conf. | Evidence |
|---|---|---|---|
| `Direct3D_CreateDevice` | `0x827C6048` | H | Allocates `22400` B device; calls `DC360`, `DC5D8` (cmdbuf) or `DC3D0` (hw) |
| `D3D__InitializeHardwareDevice` | `0x827DC3D0` | H | Called by `CreateDevice`; calls `VdIsHSIOTrainingSucceeded`, `DC2E0`, `D65D8`, `D74E8`, `DBF00`, `DBC98` |
| `D3D__UninitializeDevice` | `0x827DC6A0` | H | Called by `D3DDevice_Release` at refcount 0; calls `BlockUntilIdle`, `SetRingBufferParameters`, `VdShutdownEngines` |
| `D3D__XenonGpu_Initialize` | `0x827D74E8` | H | Seeds default GPU registers and dirty masks; called by `DC3D0` & `DC5D8` |
| `D3D__InitializePresentationParameters` | `0x827DBF00` | H | Called by `DC3D0`; calls `VdQueryVideoMode`, `CreateTexture`, `CreateSurface`, `SetRenderTarget`, `SetDepthStencilSurface`, gamma |
| `D3D__InitializeApiState` | `0x827DBC98` | H | `gpr_mask 0x01`; initializes API state table; called by `DC3D0` & `DC5D8` |
| `D3DDevice_Reset` | `0` | H | Absent (only `Swap`/`Init`/`Uninit` call `VdSetDisplayMode`/`SetRingBufferParameters`) |
| `D3DDevice_AcquireThreadOwnership` | `0x827C5E60` | H | Stores current thread ID (`sub_828CBA58`) at `device+10888` |
| `D3DDevice_ReleaseThreadOwnership` | `0x827C5EA0` | H | `eieio; stw 0, 10888(r3); blr` |
| `D3DDevice_BlockUntilIdle` | `0x827D6508` | H | Emits `WAIT_FOR_IDLE` (`1480`/`0x20000`) and calls `D3D__CDevice__BlockOnFence`; wrapped by `sub_82561C38` |
| `D3DDevice_InsertFence` | `0x827D6388` | H | Reads `device+10908`, writes `+10928`, calls `KickOff`, returns fence |
| `D3DDevice_BlockOnFence` | `0x827D5CE8` | H | `gpr_mask 0x01` (fence only); loads global device (`0x820008F0`), tail-calls `D3D__CDevice__BlockOnFence` |
| `D3DDevice_IsFencePending` | `0x827D63C0` | H | `gpr_mask 0x01`; loads global device (`0x820008F0`), compares fence against `+10908` and `*+10896` |
| `D3DDevice_SetRingBufferParameters` | `0x827D65D8` | H | `gpr_mask 0x03`; calls `VdInitializeRingBuffer`, `VdEnableRingBufferRPtrWriteBack`, `VdSetSystemCommandBufferGpuIdentifierAddress` |
| `D3D__RingBufferDeviceAllocate` | `0` | M | Ring allocation goes through game `XMemAlloc` (`sub_8237DF38`) directly inside `sub_827D65D8` |
| `D3D__CDevice__KickOff` | `0x827D6288` | H | 55 internal callers; flushes ring buffer `+48/+56` |
| `D3D__CDevice__AddCallsToPrimaryBuffer` | `0x827D5560` | M | `gpr_mask 0x07`; writes `INDIRECT_BUFFER` packets to primary ring; called by `D59F0`/`D6000` |
| `D3D__CDevice__BlockOnFence` | `0x827D5AC8` | H | `gpr_mask 0x1F`; spins via `CBlocker` (`C5B80`/`C5BB0`/`C5D30`) |
| `D3D__CDevice__BlockOnSecondaryPosition` | `0x827D4DA0` | H | `gpr_mask 0x07`; waits on secondary read ptr `*(*+10896 + 4)` via `CBlocker` |
| `D3D__CBlocker__Check` | `0x827C5D30` | H | `gpr_mask 0x01`; `db16cyc` spin loop checking GPU hang bit `+10941` |
| `D3DDevice_AddRef` | `0x827C5C70` | H | Increments `device+60` |
| `D3DDevice_Release` | `0x827C5E08` | H | Decrements `device+60`; calls `D3D__UninitializeDevice` (`DC6A0`) and frees `*(device-4)` at 0 |

### Resource Base

| Shim name | Address | Conf. | Evidence |
|---|---|---|---|
| `D3DResource_AddRef` | `0x827BF520` | H | Atomic `lwarx/stwcx.` `+1` on `resource+4` (`reference_count`) |
| `D3DResource_Release` | `0x827BF598` | H | Atomic `lwarx/stwcx.` `-1` on `resource+4`; calls `D3D__DestroyResource` at 0 |
| `D3DResource_Destroy` | `0` | H | Linked out (`D3DResource_Release` calls `D3D__DestroyResource` directly) |
| `D3D__DestroyResource` | `0x827BEFF0` | H | Switches on `resource->common & 0xF` (types 1..9); only caller is `D3DResource_Release` |
| `D3DResource_Unlock` | `0x827BF410` | H | `gpr_mask 0x07`; atomically subtracts `0x100` lock count on `resource+0`; called by VB/IB/Tex/Surf unlocks |
| `D3DResource_GetType` | `0x827BEF60` | H | Maps `common & 0xF` (and texture `dimension` bits) to `D3DRESOURCETYPE` |

### State & Resource Binding

| Shim name | Address | Conf. | Evidence |
|---|---|---|---|
| `D3D__ResetAllState` | `0` | H | Linked out with `D3DDevice_Reset` |
| `D3D__SetSurfaceInfo` | `0x827C90C8` | H | Writes `surface_info` (`+10368`), `multisample_config` (`+10684`), updates viewport; called by `SetRenderTarget`/`SetDepthStencilSurface` |
| `D3DDevice_SetViewport` \* | `0x827C9028` | H | Converts `Viewport {x,y,w,h,min_z,max_z}` (`r4`) to float via `fcfid`; calls `C8DB0` |
| `D3DDevice_GetViewport` | `0x827C8860` | H | Reads floats `+12648..+12668`, converts to `Viewport` via `fctidz` |
| `D3DDevice_SetScissorRect` | `0x827C8738` | H | Clamps `Rect` (`r4`) to viewport `+12648..+12660`, stores `window_scissor_*` (`R+0x44/+0x48`) |
| `D3DDevice_GetScissorRect` | `0x827C8838` | H | Copies 16 B from `device+12676` to `r4` |
| `D3DDevice_SetClipPlane` | `0` | H | Absent from `d3d9.lib` |
| `D3DDevice_GetClipPlane` | `0` | H | Absent from `d3d9.lib` |
| `D3DDevice_SetRenderTarget` \* | `0x827C9160` | H | Stores RT `0..3` at `12440+i*4` and `color0..3_info`; 1-insn public thunk at `0x827C97A0` |
| `D3DDevice_GetRenderTarget` | `0` | H | Absent (`D3DResource_AddRef` callers prove no `GetRenderTarget`/`GetDepthStencilSurface`) |
| `D3DDevice_SetDepthStencilSurface` \* | `0x827C94C8` | H | Stores DS at `+12456`, writes `depth_info` (`R+0x08`) and `hi_z_control` (`R+0xC0`) |
| `D3DDevice_GetDepthStencilSurface` | `0` | H | Absent |
| `D3DDevice_SetVertexShader` \* | `0x827CB8C8` | H | Stores VS at `+12696`; touches dirty mask `0` (VS floats) and `+16` bit `0x80000` |
| `D3DDevice_GetVertexShader` | `0x827CBA98` | H | Reads `+12696`, calls `D3DResource_AddRef`, stores to `*r4` |
| `D3DDevice_SetPixelShader` \* | `0x827CB5C8` | H | Stores PS at `+12692`; touches dirty mask `8` (PS floats) |
| `D3DDevice_GetPixelShader` | `0x827CB788` | H | Reads `+12692`, calls `D3DResource_AddRef`, stores to `*r4` |
| `D3DDevice_SetVertexDeclaration` \* | `0x827CBAE0` | H | Stores decl at `+11820`, sets dirty mask `+16` bit `0x80000` |
| `D3DDevice_GetVertexDeclaration` | `0x827CBAF8` | H | Reads `+11820`, calls `D3DResource_AddRef`, returns in `r3` |
| `D3DDevice_SetIndices` \* | `0x827C8A58` | H | Stores IB at `+12436`, updates fence `8(old_ib)` |
| `D3DDevice_GetIndices` | `0x827C8AE8` | H | Reads `+12436`, calls `D3DResource_AddRef`, returns in `r3` |
| `D3DDevice_SetTexture` \* | `0x827C4410` | H | Stores tex at `12544+slot*4` and fetch header at `1152+slot*24`; sets dirty masks `0, 24` |
| `D3DDevice_GetTexture` | `0x827C4590` | H | Reads `12544+slot*4`, calls `D3DResource_AddRef`, returns in `r3` |
| `D3DDevice_SetStreamSource` \* | `0x827C88B0` | H | Writes `vertex_fetch[17 - stream]` (`subfic r11, r29, 17`) and `12460+stream*4`; dirty `0, 16, 24` |
| `D3DDevice_GetStreamSource` | `0x827C89D0` | H | Reads `12460+stream*4` & `vertex_fetch[17 - stream]`, calls `D3DResource_AddRef` |
| `D3DDevice_UnsetAll` | `0x827C5F38` | H | Calls all 8 binding setters (`SetRenderTarget`, `SetDepthStencilSurface`, `SetTexture`, `SetStreamSource`, `SetIndices`, `SetVertexShader`, `SetPixelShader`, `SetVertexDeclaration`) with `0` |

### Clear, Draw, Streamed Vertices, Tiling & Z-Pass

| Shim name | Address | Conf. | Evidence |
|---|---|---|---|
| `D3DDevice_Clear` \* | `0x827D2A38` | H | Unpacks ARGB `r7` via `vupkd3d128`/`vmaddfp` to float4, forwards `f1` (Z) to `ClearF` (`D2910`) |
| `D3DDevice_ClearF` | `0x827D2910` | H | Takes `(device, Flags, pRect, pColorF4, Z[f1], Stencil)`; called by `Clear` and `BeginTiling` |
| `D3DDevice_DrawVertices` \* | `0x827D0F60` | H | `gpr_mask 0x0F`; flushes dirty masks `0..32`, emits `DRAW_INDX` |
| `D3DDevice_DrawIndexedVertices` \* | `0x827D1348` | H | `gpr_mask 0x1F`; flushes dirty masks `0..32`, emits `DRAW_INDX` |
| `D3DDevice_DrawVerticesUP` | `0x827D0F18` | H | Calls `BeginVertices` (`D0A68`), `memcpy`s `VertexCount*Stride`, advances `device+48 = +13444` |
| `D3DDevice_DrawIndexedVerticesUP` | `0` | H | Absent |
| `D3DDevice_BeginVertices` | `0x827D0A68` | H | `gpr_mask 0x0F`; flushes state, reserves `count*stride` in ring buffer, saves end ptr `+13444` |
| `D3DDevice_EndVertices` | `0x827D0F08` | H | 3 insns: commits `device+13444` to `device+48`; exact same callers as `BeginVertices` |
| `D3DDevice_BeginIndexedVertices` | `0` | H | Absent |
| `D3DDevice_EndIndexedVertices` | `0` | H | Absent |
| `D3DDevice_BeginTiling` | `0x827D6B90` | H | `f1=1`, dirty `[16,40]`; calls `SetScissorRect`, `SetViewport`, `ClearF` |
| `D3DDevice_EndTiling` | `0x827D7028` | H | `f1=1`; calls `Resolve` (`C4CA8`), `HiZWriteEnable`, `SetViewport` |
| `D3DDevice_BeginZPass` | `0` | H | Absent |
| `D3DDevice_EndZPass` | `0` | H | Absent |

### Textures, Surfaces, Resolve & D3DX

| Shim name | Address | Conf. | Evidence |
|---|---|---|---|
| `D3DDevice_CreateTexture` \* | `0x827C40A8` | H | `gpr_mask 0xFF`; allocates `52` B (`TextureHeader`), calls `D3D__SetTextureHeader` (`C3760`) |
| `D3D__SetTextureHeader` | `0x827C3760` | H | `gpr_mask 0xFF`; called by `CreateTexture` and `XGSet*TextureHeader` (`799CD8`) |
| `D3DDevice_CreateSurface` \* | `0x827C41C8` | H | `gpr_mask 0x1F`; allocates `48` B (`SurfaceHeader`), calls `C3A70` -> `XGSurfaceSize` |
| `XGSurfaceSize` | `0x82561BC8` | H | `gpr_mask 0x0F`; `(w+79)/80 * (h+15)/16` EDRAM tile math; COMDAT-folded inline header func |
| `D3DSurface_LockRect` | `0x827C4388` | H | Extracts tex (`+24`), level (`+28>>28`), slice (`+28>>22&0x3F`), tail-calls `C3628` |
| `D3DTexture_LockRect` | `0x827C3E50` | H | Sets `slice = 0`, tail-calls `C3628` |
| `D3DLineTexture_LockRect` | `0` | H | Absent (only 3 callers of `C3628`: `C3E50` Tex2D, `C3FE0` Cube/Array, `C4388` Surface) |
| `D3D__Lock3DSurface` | `0x827C36B8` | H | 3D volume lock body; 1-insn thunk `0x827C40A0` (`D3DVolumeTexture_LockBox`) + `C43F0` (`D3DVolume_LockBox`) |
| `D3DTexture_GetSurfaceLevel` | `0x827C3D98` | H | `gpr_mask 0x03`; `slice = 0`, allocates 48 B surface, calls `D3DResource_AddRef` (`BF520`) |
| `D3DSurface_GetDesc` | `0x827C42F0` | H | Checks texture-backed bit; forwards to `D3DTexture_GetLevelDesc` (`C2EA0`) |
| `D3DTexture_GetLevelDesc` | `0x827C2EA0` | H | Body called by `D3DSurface_GetDesc` and 1-insn public thunk `0x827C3E68` |
| `D3DVolumeTexture_GetLevelDesc` | `0x827C2FA0` | H | Body called by `D3DVolume_GetDesc` (`C43A8`) and 1-insn public thunk `0x827C3FE8` |
| `D3DDevice_Resolve` \* | `0x827C4CA8` | H | `f1=1`; writes `RB_COPY_*` (`8984..8988`) and shadows `R+0x198..0x1A4` (`+10776..+10788`) |
| `D3DXCreateTextureFromFileInMemoryEx` | `0x827E4A10` | H | Sets `D3DRTYPE_TEXTURE` (`3`), forwards all `Ex` args to `sub_827E41E8` |
| `D3DXCreateCubeTextureFromFileInMemoryEx` | `0x827E4B08` | H | Sets `D3DRTYPE_CUBETEXTURE` (`17`), forwards all `Ex` args to `sub_827E41E8` |
| `D3DXFillTexture` | `0` | H | Absent |

### Buffers, Shaders, Queries & Present

| Shim name | Address | Conf. | Evidence |
|---|---|---|---|
| `D3DDevice_CreateVertexBuffer` \* | `0x827BF668` | H | `gpr_mask 0x07`; allocates `32` B (`BufferHeader`), `common = 0x100001` (VB) |
| `D3DDevice_CreateIndexBuffer` \* | `0x827BF790` | H | `gpr_mask 0x0F`; allocates `32` B (`BufferHeader`), packs `Format` bits |
| `D3DVertexBuffer_Lock` | `0x827BF730` | H | Calls `sub_827BF1D8` with VB lock type `10` |
| `D3DIndexBuffer_Lock` | `0x827BF840` | H | Calls `sub_827BF1D8` with IB lock type `12` |
| `D3DVertexBuffer_Unlock` | `0x827BF780` | H | 4 insns; masks `+24` and tail-calls `D3DResource_Unlock` (`BF410`) |
| `D3DIndexBuffer_Unlock` | `0x827BF888` | H | 3 insns; loads `+24` and tail-calls `D3DResource_Unlock` (`BF410`) |
| `XGOffsetResourceAddress` | `0x8279A210` | H | `gpr_mask 0x03`; switches `D3DResource_GetType` (VB/IB/Tex/Shader), calls `XGOffsetBaseTextureAddress` (`79A1A8`) |
| `D3DDevice_CreateVertexShader` \* | `0x827CD418` | H | Calls `sub_827CB7D0`, which zeroes 872 B and sets `common = 6` (`D3DRTYPE_VERTEXSHADER`) |
| `D3DDevice_CreatePixelShader` \* | `0x827CD308` | H | Sets `common = 0x100007` (`D3DRTYPE_PIXELSHADER`) |
| `XGRegisterVertexShader` | `0` | H | Absent (`CB7D0` only called internally by `CD418`) |
| `XGRegisterPixelShader` | `0` | H | Absent |
| `D3DDevice_CreateVertexDeclaration` \* | `0x827CBC28` | H | Walks 12 B `VertexElement` array until `stream == 0xFF`, allocates `count*12 + 56` B |
| `D3DDevice_SetShaderGPRAllocation` | `0x827CBCB0` | H | Defaults `VS=64, PS=64` when `r5==0 && r6==0`; updates `device+10920` |
| `D3DQuery_Issue` | `0x827BFE38` | H | `gpr_mask 0x03`; checks `D3DISSUE_BEGIN` (`flags & 2`), reads device `*(r3+0)` |
| `D3DQuery_GetData` | `0x827C00C0` | H | `gpr_mask 0x0F`; handles `D3DQUERYTYPE_OCCLUSION` (`9`), reads GPU fence `device+10896` |
| `D3DOcclusionQueryBatch_Issue` | `0` | H | Absent |
| `D3DOcclusionQueryBatch_Lock` | `0` | H | Absent |
| `D3DDevice_SetScreenExtentQueryMode` | `0` | H | Absent |
| `D3DDevice_Swap` \* | `0x827D32A8` | H | Calls `VdGetSystemCommandBuffer`, `VdPersistDisplay`, `VdSwap`; increments frame counter `+16560` |
| `D3DDevice_Present` | `0x827D3840` | H | `gpr_mask 0x01`; copies 28 B scaler `+12648`, calls `SetRenderTarget`, `SynchronizeToPresentationInterval`, `Resolve`, `Swap` |
| `D3DDevice_SynchronizeToPresentationInterval` | `0x827D32A0` | H | 2 insns: `li r4, 0; b sub_827D2E00` |
| `D3DDevice_SetVerticalBlankCallback` | `0` | H | Absent |
| `D3DDevice_InsertCallback` | `0x827D6580` | H | `gpr_mask 0x0F`; checks ring buffer `+48/+56`, calls `sub_827D5B90` |
| `D3DDevice_SetGammaRamp` | `0x827C8B28` | H | Calls `sub_827DCB20` (256-entry LUT via `VdGetCurrentDisplayGamma`), stores `+15004` |
| `D3DDevice_SetPWLGamma` | `0x827C8BF0` | H | Calls `sub_827DCBB8` (128-entry PWL via `VdGetCurrentDisplayGamma`), stores `+15004` |

## 4. Render State Shims (91 / 91 Pairs = 182 Entries, Conf. H)

Every pair (`D3DDevice_SetRenderState_<Name>` / `D3DDevice_GetRenderState_<Name>`) is present in `0x827C6400`–`0x827C7D38` (plus `SetRenderState_ScissorTestEnable` at `0x827C9018`) and verified by exact `DeviceRegisters` (`R = 0x2880`) offset and Xenos register bitfield. Asterisk (**\***) marks the 7 required render-state setters in `kXD3DRequiredFunctions`.

| RenderState `<Name>` | Set address | Get address | Register / Device offset & bitfield |
|---|---|---|---|
| `CullMode` | `0x827C6400` | `0x827C6420` | `R+0xC8` (`PA_SU_SC_MODE_CNTL`) bits 0..2 |
| `FillMode` | `0x827C6430` | `0x827C6450` | `R+0xC8` bits 3..10 |
| `AlphaTestEnable` | `0x827C6460` | `0x827C6488` | `R+0xBC` (`RB_COLORCONTROL`) bit 3 |
| `AlphaBlendEnable` \* | `0x827C6498` | `0x827C6518` | `+11852` bit 31 -> `R+0xB8, 0xD8..0xE0` (`blend_control0..3`) |
| `BlendOp` | `0x827C6528` | `0x827C65A8` | `+11848` bits 5..7 -> `blend_control0..3` |
| `SrcBlend` | `0x827C65B8` | `0x827C6638` | `+11848` bits 0..4 -> `blend_control0..3` |
| `DestBlend` | `0x827C6648` | `0x827C66C8` | `+11848` bits 8..12 -> `blend_control0..3` |
| `BlendOpAlpha` | `0x827C66D8` | `0x827C6738` | `+11848` bits 21..23 -> `blend_control0..3` |
| `SrcBlendAlpha` | `0x827C6748` | `0x827C67A8` | `+11848` bits 16..20 -> `blend_control0..3` |
| `DestBlendAlpha` | `0x827C67B8` | `0x827C6818` | `+11848` bits 24..28 -> `blend_control0..3` |
| `SeparateAlphaBlendEnable` | `0x827C6828` | `0x827C68B0` | `+11852` bit 30 -> `blend_control0..3` |
| `AlphaRef` | `0x827C68C0` | `0x827C68F8` | `R+0x84` (`alpha_ref` float) |
| `AlphaFunc` | `0x827C6928` | `0x827C6948` | `R+0xBC` bits 0..2 |
| `BlendFactor` | `0x827C6958` | `0x827C69F8` | `R+0x60..0x6C` (`blend_factor[4]`) |
| `LastPixel` | `0x827C6A78` | `0x827C6AA0` | `R+0x138` (`scan_line_control`) bit 10 |
| `LineWidth` | `0x827C6AB0` | `0x827C6AF0` | `R+0xEE` (`line_control` halfword) |
| `Buffer2Frames` | `0x827C6B20` | `0x827C6B40` | `+22300` bit 0 |
| `ZEnable` \* | `0x827C6B50` | `0x827C6B88` | `R+0xB4` (`RB_DEPTHCONTROL`) bit 1, shadow `+11876` |
| `ZWriteEnable` | `0x827C6B90` | `0x827C6BB0` | `R+0xB4` bit 2 |
| `ZFunc` | `0x827C6BC0` | `0x827C6BE8` | `R+0xB4` bits 4..6 |
| `StencilEnable` \* | `0x827C6BF8` | `0x827C6C30` | `R+0xB4` bit 0, shadow `+11880` |
| `TwoSidedStencilMode` | `0x827C6C38` | `0x827C6C60` | `R+0xB4` bit 7 (`backface_enable`) |
| `StencilFunc` | `0x827C6C70` | `0x827C6C90` | `R+0xB4` bits 8..10 |
| `StencilFail` | `0x827C6CA0` | `0x827C6CC8` | `R+0xB4` bits 11..13 |
| `StencilZFail` | `0x827C6CD8` | `0x827C6D00` | `R+0xB4` bits 17..19 |
| `StencilPass` | `0x827C6D10` | `0x827C6D30` | `R+0xB4` bits 14..16 |
| `CCWStencilFunc` | `0x827C6D40` | `0x827C6D60` | `R+0xB4` bits 20..22 |
| `CCWStencilFail` | `0x827C6D70` | `0x827C6D98` | `R+0xB4` bits 23..25 |
| `CCWStencilZFail` | `0x827C6DA8` | `0x827C6DD0` | `R+0xB4` bits 29..31 |
| `CCWStencilPass` | `0x827C6DE0` | `0x827C6E00` | `R+0xB4` bits 26..28 |
| `StencilRef` | `0x827C6E10` | `0x827C6E28` | `R+0x83` (`RB_STENCILREFMASK` bits 0..7) |
| `StencilMask` | `0x827C6E30` | `0x827C6E48` | `R+0x82` (bits 8..15) |
| `StencilWriteMask` | `0x827C6E50` | `0x827C6E68` | `R+0x81` (bits 16..23) |
| `CCWStencilRef` | `0x827C6E70` | `0x827C6E88` | `R+0x7F` (`RB_STENCILREFMASK_BF` bits 0..7) |
| `CCWStencilMask` | `0x827C6E90` | `0x827C6EA8` | `R+0x7E` (bits 8..15) |
| `CCWStencilWriteMask` | `0x827C6EB0` | `0x827C6EC8` | `R+0x7D` (bits 16..23) |
| `ClipPlaneEnable` | `0x827C6ED0` | `0x827C6F10` | `R+0xC4` (`clip_control`) bits 0..5 |
| `ScissorTestEnable` | `0x827C9018` | `0x827C6F20` | `+11856`; setter tail-calls `SetScissorRect` (`C8738`) |
| `SlopeScaleDepthBias` | `0x827C6F28` | `0x827C6FD0` | `R+0x1D0`/`0x1D8` (`polygon_offset_*_scale`) + `R+0xC8` bits 11..12 |
| `DepthBias` | `0x827C6FF0` | `0x827C7088` | `R+0x1D4`/`0x1DC` (`polygon_offset_*_offset`) + `R+0xC8` bits 11..12 |
| `MultiSampleAntiAlias` | `0x827C7098` | `0x827C70B8` | `R+0xC8` bit 15 (`msaa_enable`) |
| `MultiSampleMask` | `0x827C70C8` | `0x827C70E0` | `R+0x180` (`multisample_mask`, 16-bit) |
| `ColorWriteEnable` \* | `0x827C70E8` | `0x827C7120` | `R+0x5C` (`color_mask`) bits 0..3, shadow `+11860` |
| `ColorWriteEnable1` \* | `0x827C7128` | `0x827C7160` | `R+0x5C` bits 4..7, shadow `+11864` |
| `ColorWriteEnable2` \* | `0x827C7168` | `0x827C71A0` | `R+0x5C` bits 8..11, shadow `+11868` |
| `ColorWriteEnable3` \* | `0x827C71A8` | `0x827C71E0` | `R+0x5C` bits 12..15, shadow `+11872` |
| `PointSpriteEnable` | `0x827C71E8` | `0x827C71F0` | `+11884` |
| `PointSize` | `0x827C71F8` | `0x827C7248` | `R+0xE4`/`0xE6` (`PA_SU_POINT_SIZE`), shadow `+11892` |
| `PointSizeMin` | `0x827C7258` | `0x827C72A0` | `R+0xEA` (`PA_SU_POINT_MINMAX` low 16b), shadow `+11896` |
| `PointSizeMax` | `0x827C72B0` | `0x827C72F8` | `R+0xE8` (`PA_SU_POINT_MINMAX` high 16b), shadow `+11900` |
| `Wrap0`..`Wrap7` | `0x827C7308`, `7328`, `7350`, `7378`, `73A0`, `73C8`, `73F0`, `7418` | `0x827C7568`, `7578`, `7588`, `7598`, `75A8`, `75B8`, `75C8`, `75D8` | `R+0xAC` nibbles 0..7 |
| `Wrap8`..`Wrap15` | `0x827C7438`, `7458`, `7480`, `74A8`, `74D0`, `74F8`, `7520`, `7548` | `0x827C75E8`, `75F8`, `7608`, `7618`, `7628`, `7638`, `7648`, `7658` | `R+0xB0` nibbles 0..7 |
| `ViewportEnable` | `0x827C7668` | `0x827C76A8` | `R+0xCC` (`vertex_transform_control`) + `R+0xC4` bit 16 |
| `HighPrecisionBlendEnable` | `0x827C76B8` | `0x827C7760` | `R+0x04` (`color0_info`), shadow `+12028` |
| `HighPrecisionBlendEnable1` | `0x827C7768` | `0x827C7810` | `R+0x0C` (`color1_info`), shadow `+12032` |
| `HighPrecisionBlendEnable2` | `0x827C7818` | `0x827C78C0` | `R+0x10` (`color2_info`), shadow `+12036` |
| `HighPrecisionBlendEnable3` | `0x827C78C8` | `0x827C7970` | `R+0x14` (`color3_info`), shadow `+12040` |
| `MinTessellationLevel` | `0x827C7978` | `0x827C79A0` | `R+0x100` (`VGT_HOS_MIN_TESS_LEVEL`) |
| `MaxTessellationLevel` | `0x827C79B0` | `0x827C79D8` | `R+0xFC` (`VGT_HOS_MAX_TESS_LEVEL`) |
| `TessellationMode` | `0x827C79E8` | `0x827C7A10` | `R+0xF8` (`VGT_HOS_CNTL`) bits 0..1 |
| `HalfPixelOffset` | `0x827C7A20` | `0x827C7A48` | `R+0x140` (`PA_SU_VTX_CNTL`) bit 0 (`pix_center`) |
| `PrimitiveResetEnable` | `0x827C7A58` | `0x827C7A78` | `R+0xC8` (`PA_SU_SC_MODE_CNTL`) bit 21 (`multi_prim_ib_ena`) |
| `PrimitiveResetIndex` | `0x827C7A88` | `0x827C7AA8` | `R+0x58` (`primitive_reset_index`) |
| `AlphaToMaskEnable` | `0x827C7AB0` | `0x827C7AD0` | `R+0xBC` (`RB_COLORCONTROL`) bit 4 |
| `AlphaToMaskOffsets` | `0x827C7AE0` | `0x827C7B00` | `R+0xBC` bits 24..31 |
| `GuardBand_X` | `0x827C7B18` | `0x827C7B40` | `R+0x14C` (`PA_CL_GB_HORZ_CLIP_ADJ`) |
| `GuardBand_Y` | `0x827C7B48` | `0x827C7B70` | `R+0x144` (`PA_CL_GB_VERT_CLIP_ADJ`) |
| `DiscardBand_X` | `0x827C7B78` | `0x827C7B98` | `R+0x150` (`PA_CL_GB_HORZ_DISC_ADJ`) |
| `DiscardBand_Y` | `0x827C7BA0` | `0x827C7BC8` | `R+0x148` (`PA_CL_GB_VERT_DISC_ADJ`) |
| `HiZEnable` | `0x827C7BD0` | `0x827C7BF0` | `+11852` bits 20..22 |
| `HiZWriteEnable` | `0x827C7C00` | `0x827C7C58` | `+11852` bits 17..19 (+ dirty `+40` bit 8) |
| `HiStencilEnable` | `0x827C7C68` | `0x827C7C88` | `R+0xC0` (`hi_z_control`) bit 3 |
| `HiStencilWriteEnable` | `0x827C7C98` | `0x827C7CB8` | `R+0xC0` bit 2 |
| `HiStencilFunc` | `0x827C7CC8` | `0x827C7CE8` | `R+0xC0` bit 5 |
| `HiStencilRef` | `0x827C7CF8` | `0x827C7D10` | `R+0xC2` (bits 8..15) |
| `PresentInterval` | `0x827C7D18` | `0x827C7D20` | `+13596` (also patched by `src/threading/threading_hooks.cpp`) |
| `PresentImmediateThreshold` | `0x827C7D28` | `0x827C7D38` | `+11852` bits 23..29 |

## 5. Sampler State Shims (20 / 20 Pairs = 40 Entries, Conf. H)

Every pair (`D3DDevice_SetSamplerState_<Name>` / `D3DDevice_GetSamplerState_<Name>`) is present in `0x827C7D48`–`0x827C8720` and verified against `TextureFetch` (`0x480 + sampler*24`, `include/rex/xenos/fetch.h`).

| SamplerState `<Name>` | Set address | Get address | `TextureFetch` dword / shadow & bitfield |
|---|---|---|---|
| `MagFilter` | `0x827C7D48` | `0x827C7E08` | `dword_3` bits 19..20 (`mag_filter`) + `dword_4` bit 10 (`mag_aniso_walk`) |
| `MagFilterZ` | `0x827C7E40` | `0x827C7EC8` | `dword_4` bit 0 (`vol_mag_filter`), shadow `+12002[s]` bit 1 |
| `MinFilter` | `0x827C7ED8` | `0x827C7F98` | `dword_3` bits 21..22 (`min_filter`) + `dword_4` bit 11 (`min_aniso_walk`) |
| `MinFilterZ` | `0x827C7FD0` | `0x827C8058` | `dword_4` bit 1 (`vol_min_filter`), shadow `+12002[s]` bit 0 |
| `MipFilter` | `0x827C8068` | `0x827C80A8` | `dword_3` bits 23..24 (`mip_filter`) |
| `SeparateZFilterEnable` | `0x827C80C0` | `0x827C8148` | shadow `+12002[s]` bit 2 -> updates `vol_mag/min_filter` |
| `MaxAnisotropy` | `0x827C8158` | `0x827C81C0` | `dword_3` bits 25..27 (`aniso_filter`), shadow `+11924[s]` |
| `AnisotropyBias` | `0x827C81D0` | `0x827C8230` | `dword_5` bits 5..8 (`aniso_bias`) |
| `MipMapLodBias` | `0x827C8278` | `0x827C82D8` | `dword_4` bits 12..21 (`lod_bias`) |
| `MaxMipLevel` | `0x827C8318` | `0x827C8388` | `dword_4` bits 2..5 (`mip_min_level`), shadow `+11950[s]` |
| `MinMipLevel` | `0x827C8398` | `0x827C8408` | `dword_4` bits 6..9 (`mip_max_level`), shadow `+11976[s]` |
| `BorderColor` | `0x827C8418` | `0x827C8468` | `dword_5` bits 0..1 (`border_color`) |
| `AddressU` | `0x827C8488` | `0x827C84C0` | `dword_0` bits 10..12 (`clamp_x`) |
| `AddressV` | `0x827C84D8` | `0x827C8510` | `dword_0` bits 13..15 (`clamp_y`) |
| `AddressW` | `0x827C8528` | `0x827C8560` | `dword_0` bits 16..18 (`clamp_z`) |
| `TrilinearThreshold` | `0x827C8578` | `0x827C85B8` | `dword_5` bits 3..4 (`tri_clamp`) |
| `HGradientExpBias` | `0x827C85D0` | `0x827C8610` | `dword_4` bits 22..26 (`grad_exp_adjust_h`) |
| `VGradientExpBias` | `0x827C8628` | `0x827C8668` | `dword_4` bits 27..31 (`grad_exp_adjust_v`) |
| `WhiteBorderColorW` | `0x827C8680` | `0x827C86C0` | `dword_5` bit 2 (`force_bc_w_to_max`) |
| `PointBorderEnable` | `0x827C86D8` | `0x827C8720` | `dword_1` bit 11 (`nearest_clamp_policy`) |

## 6. XD3D Migration Caveats & Non-Shimmed D3D Features Used by NASCAR 09

1. **CPU readback of resolved render targets** (not supported by XD3D v0.17):
   - Callers of `D3DDevice_Resolve` (`sub_827C4CA8`):
     - `sub_82251D70` (screenshot / texture readback: `CreateTexture` -> `Resolve` -> `LockRect` -> `XGUntileTextureLevel` `sub_82799BB0`).
     - `sub_82561CC8` (main end-of-frame wrapper: `Resolve` + `Swap`).
     - `sub_8256E530` (tiled render-pass end: `EndTiling` `sub_827D7028` + `Resolve`).
     - `sub_8257A648`, `sub_8257AA28`, `sub_8257ADF0`, `sub_825A2C08` (RenderWare pass resolve callbacks — include HDR `320x180 R32_FLOAT` luminance resolve read by `sub_825BDD50` and Paint Booth `BakedTexture` resolve read by `sub_825BD440` `DxtEncoder` after `sub_82561C38` `BlockUntilIdle`).
     - `sub_827D3840` (`D3DDevice_Present`) and `sub_827D7028` (`D3DDevice_EndTiling`).
   - Both HDR luminance (`sub_825BDD50`) and Paint Booth `CustomCarBake` (`sub_825BD440`) will require a host readback bridge (similar to the current Xenos HDR patch) or XD3D readback support before XD3D can be feature-complete.
2. **D3D Command Buffers & inline GPU constant streaming** (not in v0.17 `Group::kXD3D` yet):
   - NASCAR 09 links and calls `D3DDevice_BeginCommandBuffer` (`sub_827D3F38`), `D3DDevice_GetCommandBufferSize` (`sub_827D43B0`), `D3DDevice_EndCommandBuffer` (`sub_827D4568`), `D3DDevice_RunCommandBuffer` (`sub_827D4710`), `D3DDevice_GpuBeginVertexShaderConstantF4` (`sub_827D0948`), `D3DDevice_GpuLoadVertexShaderConstantF4` (`sub_827D09E8`), and `D3DDevice_InvalidateGpuCache` (`sub_827C5EB0`). Check whether NASCAR 09 actually executes those paths at runtime once a v0.17 test build is available.
3. **Shader constant setters** (not shims; XD3D reads directly from `DeviceConstants` at `+0x480`):
   - `sub_827CB248` (`SetVertexShaderConstantF`), `sub_827CB328` (`SetPixelShaderConstantF`), `sub_827CB408` (`SetVertexShaderConstantB`), `sub_827CB468` (`SetPixelShaderConstantB`), `sub_827CB4C8` (`SetVertexShaderConstantI`), `sub_827CB520` (`SetPixelShaderConstantI`), `sub_827D0928` (`SetAllDirty`).
4. **First-run verification on v0.17**:
   - Run `rexglue list shim --group xd3d` to confirm no new shim names were added after `be739684`.
   - Watch for `Direct3D function ... was called and the project lists no address for it in [shim]` to verify none of the 21 `0` entries are hit at runtime.
