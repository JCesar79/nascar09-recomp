# Graphics, Adaptive HDR & Display Hooks

This guide documents NASCAR 09's Xenos GPU configuration, adaptive HDR luminance stabilization, the targeted SDK resolve-readback patch, Hor+ aspect-ratio and HUD scaling, resolution scaling limits, and the native EA Apt *Quit to Desktop* menu integration.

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

## 4. `tzcnt` Dirty-State Bitmask Flush (`sub_825663E8`)

Located in [`src/gpu/graphics_hooks.cpp`](../src/gpu/graphics_hooks.cpp). Toggle: `nascar09.native_crt_math`.

`sub_825663E8` flushes dirty render states tracked in a 64-bit bitmask at `obj+616` (bits `1..42`, mask `0x000007FFFFFFFFFE`). The native hook jumps directly between set bits with `std::countr_zero` (`tzcnt`), clears each bit, fetches `table = *(u32*)(obj+608)` (`entry = table + bit * 24`) and `val = *(u32*)(obj+632 + bit * 4)`, and dispatches `sub_82562D40` → `sub_82562620`.

---

## 5. Hor+ Aspect Ratio & HUD Scaling (`nascar09.aspect_ratio`)

Located in [`src/gpu/graphics_hooks.cpp`](../src/gpu/graphics_hooks.cpp). Setting: `nascar09.aspect_ratio` (default `"auto"`, accepts `auto`, `stretch`, `4:3`, `5:4`, `3:2`, `16:10`, `16:9`, `21:9`, `32:9`, or custom `W:H` / float in `[1.0, 4.0]`).

When set to `"auto"`, `OnTitleLaunch` inspects `ui.aspect_ratio` and ignores `"stretch"` and `"16:9"`. Three hooks keep 3D geometry, UI, and FMVs geometrically correct:

- **`sub_8259C9B0` (Universal 3D Camera Submission):** When `is_ortho == 0` and `orig_aspect` lies in `[1.25, 1.85]`, substitutes `target_aspect` into `f2` and scales `M00` at `bank + slot * 160 + 224` by `orig_aspect / target_aspect` for true **Hor+** framing.
- **`sub_823FEB48` (EA Apt UI `SetAspectRatio`):** Overrides `f1` with `target_aspect` so EA Apt menus and HUD elements scale cleanly across `21:9`, `32:9`, `16:10`, and `4:3`.
- **`sub_82667220` (VP6 Pixel Aspect Setup):** Writes `pixel_aspect = (16/9) / target_aspect` to `obj+140` so video playback maintains correct proportions.

---

## 6. Resolution Scaling Notes

Validated using `gpu.resolution_scale_x` / `gpu.resolution_scale_y` on a **4 GB GTX 1050 Ti**:

- **`2×2` (`2560×1440`):** Runs cleanly with `gpu.xenos.native_2x_msaa = true`.
- **`3×3` (`3840×2160`):** Stalls on 4 GB GPUs with `native_2x_msaa = true`; runs cleanly with `gpu.xenos.native_2x_msaa = false`.

---

## 7. Native EA Apt Main Menu *Quit to Desktop* (`nascar09.apt_quit_menu`)

Setting: `nascar09.apt_quit_menu` (default `true`).

Replaces the dead Xbox 360 *Xbox LIVE Marketplace* menu entry with a native *Quit to Desktop* button using two coordinated hooks:

1. **In-place label patching ([`src/io/native_inflate_hooks.cpp`](../src/io/native_inflate_hooks.cpp), `sub_8244A188`):**
   - Watches decompressed output for the `"Apt constant fil"` stream header (with a 32-byte sliding overlap window across streaming chunks).
   - NUL-pads and replaces strings in place without shifting offsets:
     - `"Xbox LIVE Marketplace"` / `"XBOX Live Marketplace"` → `"Quit to Desktop"`
     - `"View Available Content"` → `"Confirm Quit Game"`
2. **Shutdown callbacks ([`src/nascar09_hooks.cpp`](../src/nascar09_hooks.cpp)):**
   - `sub_822DA588` (`LaunchStore` Apt callback) and `sub_82215118` (`ShowMarketplaceUI`) call `n09::RequestCleanQuit()`, guarded by an atomic exchange so shutdown fires once and invokes `TitleApp::RequestShutdown()`.
