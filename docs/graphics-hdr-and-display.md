# Graphics, Adaptive HDR & Display Hooks

This guide documents NASCAR 09's Xenos GPU configuration, adaptive HDR luminance stabilization, the targeted SDK resolve-readback patch, Paint Booth custom car baking, automatic startup shader pre-compilation, Hor+ aspect-ratio and HUD scaling, resolution scaling limits, and the native EA Apt *Quit to Desktop* menu integration.

---

## 1. Xenos GPU Backend Configuration

`Nascar09App::OnConfigure` sets three `SettingLayer::kTitle` defaults (overridable via TOML or CLI):

| Setting | Title Default | Rationale |
| :--- | :---: | :--- |
| `gpu.d3d12.render_target_path` | `"rtv"` | Reliable, high-performance D3D12 render target path (Vulkan FBO also supported). |
| `gpu.xenos.readback_resolve` | `"full"` | Required for retail-accurate same-frame adaptive HDR luminance on daylight tracks and garage scenes. |
| `gpu.xenos.readback_resolve_format` | `36` | Filters readbacks strictly to `ColorFormat::k_32_FLOAT` when running with the patched SDK. |

`readback_resolve = "fast"` introduces exposure flicker and graphical inaccuracies compared to retail Xbox 360 hardware, while unfiltered `readback_resolve = "full"` stalls 43-car daylight races down to ~22 FPS on a GTX 1050 Ti because it reads back every resolve target instead of just the HDR luminance buffer.

---

## 2. Native HDR Luminance Reduction & Stabilization (`sub_825BDD50`)

Located in [`src/gpu/graphics_hooks.cpp`](../src/gpu/graphics_hooks.cpp). Toggle: `nascar09.hdr_lum_stabilize` (default `true`).

NASCAR 09 computes average scene log-luminance on the CPU from a **`320×180` `R32_FLOAT`** resolved buffer (`14,400` 4-pixel blocks = `57,600` pixels) indexed by `idx_tbl` (`r4`), storing the scalar result at guest global `0x82DEAE8C`.

The native hook replaces the emulated PowerPC reduction with:
1. **AVX2/FMA `FastLogx8` fast path:** Processes 2 blocks (8 big-endian float32 pixels) per iteration via `pshufb` byte swap, range reduction around `sqrt(0.5)..sqrt(2)` (`0x3F3504F3`), and a degree-3 `atanh` polynomial (max error `< 3e-8`). Ordered compares reject NaN, negative, zero, and `> 65504.0f` values, falling back to a per-block scalar path for edge lanes.
2. **Invalid-frame rejection:** Rejects frames that are non-finite, have `< 50%` valid pixels, are all zero, or fall at/below `1.05e-4f`, holding the previous valid luminance when available.
3. **3-frame temporal median:** Smooths single-frame readback outliers (`Median3(g_hist[0], g_hist[1], g_hist[2])`) before writing `0x82DEAE8C`.

---

## 3. Targeted HDR Resolve Readback SDK Patch

Patch file: [`patches/rexglue-sdk-v0.16.0-targeted-readback.patch`](../patches/rexglue-sdk-v0.16.0-targeted-readback.patch) (3 files).

Adds two optional Xenos settings to ReXGlue SDK `v0.16.0`:

| Setting | Default | Purpose |
| :--- | :---: | :--- |
| `gpu.xenos.readback_resolve_address` | `0` | When non-zero, only perform resolve readback if `(written_address & 0x1FFFFFFF)` matches. |
| `gpu.xenos.readback_resolve_format` | `-1` | When `>= 0`, only perform resolve readback if `RB_COPY_DEST_INFO.copy_dest_format` matches (`36` = `k_32_FLOAT`). |

Filtering is applied identically at the top of `IssueCopyReadbackResolvePath()` in:
- `src/gpu/xenos/d3d12/command_processor.cpp`
- `src/gpu/xenos/vulkan/command_processor.cpp`

At runtime, `sub_825BDD50` dynamically binds the luminance buffer's physical address (`lum_buf & 0x1FFFFFFF`) to `gpu.xenos.readback_resolve_address` whenever `nascar09.targeted_hdr_readback` is `true`.

- **With patched SDK:** Only the single `320×180` `R32_FLOAT` luminance target is read back, restoring **~30 FPS / ~40% CPU / ~80% GPU** on 43-car Michigan Day with retail-accurate adaptive HDR.
- **With unpatched SDK:** Logs a one-time warning and continues running cleanly with unfiltered readback.

---

## 4. Paint Booth Custom Car Baking (`CustomCarBakeObj`)

Located in [`src/gpu/graphics_hooks.cpp`](../src/gpu/graphics_hooks.cpp).

### How Retail Baking Works

Custom cars created or edited in the Paint Booth are baked by `CustomCarBakeObj` using a multi-pass CPU readback pipeline:

1. **`sub_825CD948` (`CustomCarBakeObj::OnRenderEvent`, `'NORM'` event `0x4E4F524D`):** Compares the car recipe revision against `*(bake_obj+184)` and early-outs during normal racing. When dirty, it runs a **15-pass state machine** (`layer_id = 0..14`), setting SCRAPE boolean parameter `CustomCarBake` (`*(u8*)(*(u32*)(*(u32*)(bake_obj+156)+76))`) to `1` while SCRAPE renders each decal/paint/number/sponsor layer into EDRAM and resolves the result to `BakedTexture` (`*(bake_obj+172)`, `1024×1024` tiled `A8R8G8B8`, Xenos `ColorFormat::k_8_8_8_8`).
2. **Pass 15 (`loc_825CEF5C` → `sub_825BD440`, `StartDxtEncode`):** Drains the GPU (`sub_82561C38` / `D3DDevice_BlockUntilIdle`), unbinds all 16 samplers (`sub_82562B38`), locks `BakedTexture`, untiles it to linear RAM via `sub_82799BB0` (`XGUntileSurfaceToLinear`, 4 MB buffer stored at `*(bake_obj+116)`), and launches the async `DxtEncoder` (`sub_828F3AB0` / `sub_828F3BB8`) to compress 512 KB of DXT1 into `CustomCarCompressedTexture` (`*(bake_obj+128)`).
3. **`sub_825BD5D0` (`FinishDxtEncode`):** Once `DxtEncoder` completes (`sub_828F3BB0` returns non-zero), unlocks both textures, frees `"CustomCarBakeObj::Untiled"`, and increments the completion counter at `*(bake_obj+192)`. Profile persistence copies the compressed DXT1 texture via `sub_8232FA80`.

### Why It Breaks Under Disabled or Filtered Readback

When resolve readbacks are disabled (`readback_resolve = "none"`) or strictly filtered to `k_32_FLOAT` (`36`) for HDR luminance, `BakedTexture` (`k_8_8_8_8`) is never copied back from GPU to guest RAM. `XGUntileSurfaceToLinear` and `DxtEncoder` then compress blank or stale memory, so custom cars fail to render properly.

### Dynamic Filter Suspension Fix

Three hooks temporarily lift the targeted HDR readback filter only while a custom car is actively baking:

- **`sub_825CD948` (`CustomCarBakeObj::OnRenderEvent`):** After each `'NORM'` pass, checks `CustomCarBake` and `m_isEncoding` (`*(bake_obj+124)`). While either is active, refreshes a 12-frame grace counter and calls `SetReadbackFilterSuspended(true)`, setting `gpu.xenos.readback_resolve_address = "0"` and `gpu.xenos.readback_resolve_format = "-1"`.
- **`sub_825BD440` (`CustomCarBakeObj::StartDxtEncode`):** Keeps the filter suspended across the GPU flush/untile and samples 4,096 pixels of the untiled RGB buffer for telemetry (`nonzero_rgb`, `nonzero_any`, `first_nz`).
- **`sub_825BD5D0` (`CustomCarBakeObj::FinishDxtEncode`):** Samples 1,024 dwords of the compressed DXT1 output before unlocking (`nonzero_dxt`, `first_dxt`).

Once baking ends, `sub_825BDD50` counts down the 12-frame grace window and restores `gpu.xenos.readback_resolve_format = "36"` plus the tracked HDR luminance physical address — keeping zero extra readback overhead during normal racing. Verified across 5 consecutive live bakes (`3,925–4,036 / 4,096` non-zero sampled RGB pixels, `1,024 / 1,024` non-zero sampled DXT1 dwords, `0` rejected HDR frames across `37,363` calls).

> **Note — Driver Profile Avatar:** When editing custom driver info, the Xbox gamerpic avatar appears solid white because ReXGlue SDK's `XamReadTileToTexture` fills the tile buffer with `0xFF`. Custom username and avatar selection is earmarked for the planned standalone launcher.

---

## 5. Startup Shader Pre-Compilation (`nascar09.shader_precompile`)

Located in [`src/gpu/shader_precompile.h`](../src/gpu/shader_precompile.h) and [`src/gpu/shader_precompile.cpp`](../src/gpu/shader_precompile.cpp), paired with [`data/shaders/`](../data/shaders/) and [`scripts/update_shader_manifests.py`](../scripts/update_shader_manifests.py). Toggle: `nascar09.shader_precompile` (default `true`).

### Copyright-Clean `.xsh` Reconstruction

No copyrighted Xenos shader microcode is committed to the repository. Instead, `data/shaders/n09_xsh_recipe.bin` (`18,736` bytes) stores only:
- Source offsets into the user's own `qkl_boot.ast` (`301` shaders) or mapped `default.xex` guest memory (`3` shaders, read via `TitleRuntime::GetGuestMemory().CopyFrom()`),
- Expected `XXH3_64` and `FNV1a_64` hashes, and
- Differential XOR masks for the `174` runtime-patched vertex shaders (`vfetch` vertex-declaration patches, `1,276` patch dwords total).

During `Nascar09App::OnTitleLaunch` — after `title.Load()` maps `default.xex` and before `title.Launch()` attaches the GPU and opens shader storage — `PrepareShaderPrecompileCache(title)` reconstructs any missing entries into `user/cache/shaders/shareable/45410845.xsh`, verifies every reconstructed shader against its `FNV1a_64` hash before writing via atomic temp-file replacement, and lets ReXGlue's loader double-check `XXH3_64` integrity on load.

### Cross-Backend `.xsh` Header Preservation

ReXGlue `v0.16.0` uses identical 12-byte `ShaderStoredHeader` records on both backends, but writes different `be_u32` header versions: `0x20201219` (D3D12) vs `0x20261017` (Vulkan). Without handling this, switching backends causes ReXGlue to discard the shader cache. `PrepareShaderPrecompileCache` reads existing `.xsh` files accepting **both** versions and updates the 4-byte header in-place to match the active `gpu.driver` so D3D12 ↔ Vulkan switches preserve all shaders.

### Hash-Only `.xpso` Manifests & Dynamic Setting Adaptation

All four shareable pipeline manifests (containing only `PipelineStoredDescription` hashes and fixed-function state keys) are merged non-destructively so user-discovered pipelines are always preserved:

| Manifest | Unique PSOs | Size | Notes |
| :--- | :---: | :---: | :--- |
| `45410845.rtv.d3d12.xpso` | 347 | 26,384 B | D3D12 RTV default path |
| `45410845.rov.d3d12.xpso` | 82 | 6,244 B | D3D12 ROV path |
| `45410845.fbo.vk.xpso` | 98 | 6,676 B | Vulkan FBO path |
| `45410845.fsi.vk.xpso` | 82 | 5,588 B | Vulkan FSI path |

- **`vertex_math` / `texture_fetch` accuracy bits (`0x90000000`):** Updated automatically in the 12-byte `.xpso` header to match the user's active settings.
- **Resolution scaling & MSAA:** ReXGlue stores the *guest* sample count in `.xpso` and applies `draw_resolution_scale_x/y` (`1×1`, `2×2`, `3×3`) and `native_2x_msaa` dynamically during startup translation and PSO creation, so one manifest set automatically pre-warms every scale and MSAA combination.

### Verified Timings (GTX 1050 Ti)

| Scenario | Pre-Compiler (`[SHD]`) | ReXGlue Translation & PSO Creation |
| :--- | :--- | :--- |
| Cold D3D12 RTV (empty `shareable/`) | `reconstructed=304, skipped=0` in **32.0 ms** (`191,588 B` exact match) | `304` shaders in **26 ms**; `347` PSOs in **655 ms** |
| Warm D3D12 RTV | `preserved=304, skipped=0` in **2.1 ms** | `304` shaders in **25 ms**; `347` PSOs in **516 ms** |
| D3D12 → Vulkan switch | `preserved=304, xsh_ver=0x20261017` in **3.0 ms** | `93` shaders in **80 ms**; `98/98` PSOs in **98 ms** |

To fold newly discovered shaders/PSOs from later gameplay sessions into `data/shaders/`, run `python scripts/update_shader_manifests.py` (which rebuilds, deduplicates, and self-verifies 100% reconstruction).

---

## 6. `tzcnt` Dirty-State Bitmask Flush (`sub_825663E8`)

Located in [`src/gpu/graphics_hooks.cpp`](../src/gpu/graphics_hooks.cpp). Toggle: `nascar09.native_crt_math`.

`sub_825663E8` flushes dirty render states tracked in a 64-bit bitmask at `obj+616` (bits `1..42`, mask `0x000007FFFFFFFFFE`). The native hook jumps directly between set bits with `std::countr_zero` (`tzcnt`), clears each bit, fetches `table = *(u32*)(obj+608)` (`entry = table + bit * 24`) and `val = *(u32*)(obj+632 + bit * 4)`, and dispatches `sub_82562D40` → `sub_82562620`.

---

## 7. Hor+ Aspect Ratio & HUD Scaling (`nascar09.aspect_ratio`)

Located in [`src/gpu/graphics_hooks.cpp`](../src/gpu/graphics_hooks.cpp). Setting: `nascar09.aspect_ratio` (default `"auto"`, accepts `auto`, `stretch`, `4:3`, `5:4`, `3:2`, `16:10`, `16:9`, `21:9`, `32:9`, or custom `W:H` / float in `[1.0, 4.0]`).

When set to `"auto"`, `OnTitleLaunch` inspects `ui.aspect_ratio` and ignores `"stretch"` and `"16:9"`. Three hooks keep 3D geometry, UI, and FMVs geometrically correct:

- **`sub_8259C9B0` (Universal 3D Camera Submission):** When `is_ortho == 0` and `orig_aspect` lies in `[1.25, 1.85]`, substitutes `target_aspect` into `f2` and scales `M00` at `bank + slot * 160 + 224` by `orig_aspect / target_aspect` for true **Hor+** framing.
- **`sub_823FEB48` (EA Apt UI `SetAspectRatio`):** Overrides `f1` with `target_aspect` so EA Apt menus and HUD elements scale cleanly across `21:9`, `32:9`, `16:10`, and `4:3`.
- **`sub_82667220` (VP6 Pixel Aspect Setup):** Writes `pixel_aspect = (16/9) / target_aspect` to `obj+140` so video playback maintains correct proportions.

---

## 8. Resolution Scaling Notes

Validated using `gpu.resolution_scale_x` / `gpu.resolution_scale_y` on a **4 GB GTX 1050 Ti**:

- **`2×2` (`2560×1440`):** Runs cleanly with `gpu.xenos.native_2x_msaa = true`.
- **`3×3` (`3840×2160`):** Stalls on 4 GB GPUs with `native_2x_msaa = true`; runs cleanly with `gpu.xenos.native_2x_msaa = false`.

---

## 9. Native EA Apt Main Menu *Quit to Desktop* (`nascar09.apt_quit_menu`)

Setting: `nascar09.apt_quit_menu` (default `true`).

Replaces the dead Xbox 360 *Xbox LIVE Marketplace* menu entry with a native *Quit to Desktop* button using two coordinated hooks:

1. **In-place label patching ([`src/io/native_inflate_hooks.cpp`](../src/io/native_inflate_hooks.cpp), `sub_8244A188`):**
   - Watches decompressed output for the `"Apt constant fil"` stream header (with a 32-byte sliding overlap window across streaming chunks).
   - NUL-pads and replaces strings in place without shifting offsets:
     - `"Xbox LIVE Marketplace"` / `"XBOX Live Marketplace"` → `"Quit to Desktop"`
     - `"View Available Content"` → `"Confirm Quit Game"`
2. **Shutdown callbacks ([`src/nascar09_hooks.cpp`](../src/nascar09_hooks.cpp)):**
   - `sub_822DA588` (`LaunchStore` Apt callback) and `sub_82215118` (`ShowMarketplaceUI`) call `n09::RequestCleanQuit()`, guarded by an atomic exchange so shutdown fires once and invokes `TitleApp::RequestShutdown()`.
