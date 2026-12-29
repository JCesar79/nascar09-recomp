# Textures, Materials, Shaders & Lighting (`XPR2`, `DDS`, `FX9`, `.pus`, `.sha`)

Textures are the largest asset category in NASCAR 09 by entry count (**25,705** total image assets across all depths, including **25,026** `XPR2` containers, `674` standalone `.dds`, `4` `.png`, and `1` JFIF JPEG).

---

## 1. `XPR2` Texture Container Specification (Big-Endian)

Verified across **all `25,026` `XPR2` textures** (`23,423` `.xpr` files + `1,603` extensionless `XPR2` entries inside `Apt` UI bundles) with **zero parse errors**:
- `resource_count == 1` on `25,026 / 25,026` entries.
- `tiled == 1` on `25,026 / 25,026` entries (`24,742` `TX2D`, `202` `TX3D`, `82` `TXCM`).

### 1.1 Container Header (`0x0C` bytes + Resource Table)

| Offset | Size | Type | Field | Notes |
| :--- | :---: | :--- | :--- | :--- |
| `0x00` | `4` | ASCII | `magic` | `"XPR2"` (`58 50 52 32`) |
| `0x04` | `4` | `u32 BE` | `hdr_size` | GPU pixel payload begins at `data_offset = 0x0C + hdr_size` |
| `0x08` | `4` | `u32 BE` | `data_size` | Byte length of GPU surface payload (aligned to `0x1000` on standalone creates) |
| `0x0C` | `4` | `u32 BE` | `resource_count` | Always `1` |
| `0x10` | `16` | struct | `ResourceDesc[0]` | `type` (`"TX2D"` / `"TXCM"` / `"TX3D"`), `offset` (rel to `0x0C`), `size` (`0x34`), `name_offset` (rel to `0x0C`) |

### 1.2 `D3DBaseTexture9` & `D3DTEXTURE_FETCH_CONSTANT` (`0x34` bytes at `0x0C + offset`)

The six Big-Endian `u32` GPU fetch constant words `dw[0..5]` start at `+0x1C` inside `D3DBaseTexture9`:

| Word | Bitfield | Meaning |
| :--- | :--- | :--- |
| `dw[0]` | bit `31` | `tiled` (`1` = Xbox 360 GPU tiled) |
| `dw[0]` | bits `22..29` | `pitch` (in 64-byte / 32-block units) |
| `dw[1]` | bits `0..5` | `GPUTEXTUREFORMAT` (see §2) |
| `dw[1]` | bits `6..7` | `GPUENDIAN`: `0` = none, `1` = `8in16` (16-bit swap), `2` = `8in32` (32-bit swap) |
| `dw[2]` (`TX2D`/`TXCM`) | bits `0..12` | `width - 1` (`1..8192`) |
| `dw[2]` (`TX2D`/`TXCM`) | bits `13..25` | `height - 1` (`1..8192`) |
| `dw[2]` (`TX3D`) | bits `0..10`, `11..21`, `22..31` | `width - 1` (11b), `height - 1` (11b), `depth - 1` (10b) |
| `dw[3]` | — | Channel swizzle mask (`0x00000D10` typical for DXT, `0x00000C14` for `A8R8G8B8`) |
| `dw[4]` | — | Dimension/mip flags (`0x00000280` with mips, `0x00000180` single mip) |
| `dw[5]` | bits `6..9` | `max_mip_level` (`mip_count = max_mip_level + 1`; e.g., `1024×1024` `PAINT_COL.XPR` has `dw[5] = 0x80A00` → `9` mips) |
| `dw[5]` | bits `12..31` | `mip_address` (in `4 KB` / `0x1000` pages relative to `data_offset`) |

---

## 2. Complete Observed `GPUTEXTUREFORMAT` Matrix

| Format ID | Codec | Block Dim | Texel Pitch | `GPUENDIAN` | `TX2D` | `TXCM` | `TX3D` | Common Uses |
| :---: | :--- | :---: | :---: | :---: | ---: | ---: | ---: | :--- |
| `0x13` | `DXT2/3` (`BC2`) | `4×4` | `16 B` | `1` (`8in16`) | Most liveries / UI | — | `140` | Car liveries, numbers, sharp-alpha UI |
| `0x12` | `DXT1` (`BC1`) | `4×4` | `8 B` | `1` (`8in16`) | Opaque diffuse | `2` | `10` | Opaque car liveries (`PAINT_COL.XPR`), track asphalt/walls |
| `0x06` | `A8R8G8B8` | `1×1` | `4 B` | `2` (`8in32`) | Crisp UI / decals | — | `38` | `360_a` icons, `32×32×32` color-grading `LUT_*.xpr` (`131,072 B`) |
| `0x14` | `DXT4/5` (`BC3`) | `4×4` | `16 B` | `1` (`8in16`) | Smooth-alpha UI | `80` | `14` | Environment cubemaps (`128×128×6` = `393,216 B`), smooth decals |
| `0x31` | `DXN` (`BC5`/`ATI2`) | `4×4` | `16 B` | `1` (`8in16`) | Normal maps | — | — | Tangent-space normal maps (`normalmap_cot.xpr`, `garageGuy_NORM.xpr`, `LAKE_NORM.XPR`) — 2-channel XY (`Z = sqrt(1 - x² - y²)`) |
| `0x0F` | `A4R4G4B4` | `1×1` | `2 B` | `1` (`8in16`) | Rare (`8`) | — | — | Track/grass detail masks (`GRIMETRACHIC01_DIRT.XPR`) |
| `0x04` | `A1R5G5B5` / `R5G6B5` | `1×1` | `2 B` | `1` (`8in16`) | Rare (`2`) | — | — | Track color/collision masks (`CALITRACK01_CMOD.XPR`) |
| `0x02` | `L8` | `1×1` | `1 B` | `0` (none) | Rare (`2`) | — | — | 8-bit grayscale masks (`scratchpattern_col.xpr`) |

---

## 3. Xbox 360 GPU Endianness & 2D/3D Tiling

### 3.1 Endianness Swapping
Before untiling (on decode) and after retiling (on encode):
- **`GPUENDIAN == 1` (`8in16`):** Swap every 2-byte pair (`[b0, b1] → [b1, b0]`). Used by all DXT/DXN and 16-bit formats.
- **`GPUENDIAN == 2` (`8in32`):** Reverse every 4-byte word (`[b0, b1, b2, b3] → [b3, b2, b1, b0]`). Used by `A8R8G8B8`.
- **`GPUENDIAN == 0`:** No byte swap (`L8`).

### 3.2 2D Tiling (`XGAddress2DTiledOffset`)
- Surface dimensions in blocks/texels (`bw = ceil(w / block_dim)`, `bh = ceil(h / block_dim)`) are aligned up to **`32`** (`aligned_bw = align_up(bw, 32)`, `aligned_bh = align_up(bh, 32)`).
- Every `TX2D` mip level and each of the 6 `TXCM` cubemap faces (`+X, -X, +Y, -Y, +Z, -Z`) is tiled independently via `XGAddress2DTiledOffset(x, y, aligned_bw, texel_pitch)`.
- **Mipmap Chain Packing Note:** Mip levels with `bw < 32` or `bh < 32` pack into the Xbox 360 packed mip tail (`XGGetMipTailLevelOffsetCoords`). When converting user `PNG`/`DDS` files into `XPR2`, the converter MUST regenerate every mip level present in the original (or generate a clean `0x1000`-aligned chain via `create_xpr2`) so distant cars and tracks never display stale retail mipmaps!

---

## 4. Non-`XPR2` Image Assets

| Extension | Count | Magic / Format | Typical Usage |
| :--- | ---: | :--- | :--- |
| `.dds` | `674` | `"DDS "` (standard Little-Endian DirectDraw Surface: `DXT1`/`3`/`5` or `A8R8G8B8`) | Driver portraits (`24_driverphoto.dds`), track preview shots (`MICHIGAN_SHOT.DDS`), track maps (`MICHIGAN_MAP.DDS`), UI spinners (`UI_HOURGLASS.DDS`) |
| `.png` | `4` | `89 50 4E 47` (standard PNG) | `MEMCARDFILE.PNG`, `COCACOLA600 SCENE.PNG`, `COCACOLA600 LOGO.PNG`, `CorruptFile.png` |
| `.bin` | `1` | `FF D8 FF E0` (standard JFIF JPEG) | `testDriverPhotoJPG.bin` |

---

## 5. Shaders, Render Pipeline Scripts & Spherical Harmonics

### 5.1 Compiled Effects (`qkl_boot.ast -> shaders.ast`, `150` entries)
- Sorted by ascending `u64` FNV-1a hash (`name_len = 43`, `align = 4`, uncompressed).
- Each entry is an **Xbox 360 D3DX9 Compiled Effect (`FX9`)** binary (Big-Endian):
  - `0x00` (`4 B`): Magic `0xA3D70141` (`A3 D7 01 41`)
  - `0x04` (`u32 BE`): `payload_size` (`file_size - 12`)
  - `0x08` (`u32 BE`): `param_or_footer_offset`
  - Contains compiled `vs_3_0` / `ps_3_0` Xbox 360 Xenos microcode and D3DX9 Effect semantics (`MaterialSemantic`, `tiburon`, sampler names).
- **Note for Recompilation:** Our startup shader pre-compiler (`src/gpu/shader_precompile.cpp` + `data/shaders/n09_xsh_recipe.bin`) indexes these microcode blocks from `qkl_boot.ast` to build the shareable Xenos shader cache locally.

### 5.2 HLSL Sources (`.fx` `7`, `.fxh` `1`)
- `registermap.fxh` (`qkl_misc.ast`): Shared Xbox 360 shader constant register layout.
- Plain-text HLSL utilities: `ErrorMissing.fx`, `DebugImageOverlay.fx`, `RenderTexture.fx`, `FIXEDCOLOR.FX`, `REVEALFIXEDCOLOR.FX`, etc.

### 5.3 EDRAM Render Pipeline Scripts (`.pus` `5`, `.push` `2`)
- **`RacingRenderCommon.push` (`38,429 B`):** Declares Xbox 360 EDRAM surfaces (`HDRFrameBuffer A2B10G10R10F_EDRAM`, `FrameBuffer4xMSAA`, `ShadowBufferDepth`).
- **`.pus` (`RacingRender.pus`, `RacingRenderNight.pus`, `RacingRenderFE.pus`, `FMV.pus`, `FMV4x3.pus`):** Render pass ordering, shadow buffers (`512×512 G16R16_EDRAM 4x` / `D24FS8`), and HDR luminance downsample passes.

### 5.4 Spherical Harmonics Lighting Presets (`.sha`, `20` files in `qkl_fe2ig.ast`)
- Plain-text (`cp1252`) 9-band RGB Spherical Harmonics exported via HDRShop `RFGIcoeffs` (`asphalt_pCloudy_final.sha`, `SH_ASPHALT_CLEAR_DUSK_01.sha`, etc.) — `9` rows of `RED GREEN BLUE` float triples.

---

## 6. Converter Upgrade Checklist (`python/tools/tex_convert.py`)

Current `tex_convert.py` supports `TX2D` (`DXT1`, `DXT3`, `DXT5`, `A8R8G8B8`) base-mip decode/encode and standalone `create_xpr2`. For full zero-headache Content Manager support, upgrade it to:
1. **Regenerate all mip levels** in `replace_with_image()` (currently only replaces mip 0, leaving old retail mipmaps visible at distance!).
2. **Add `DXN` (`0x31` / `BC5`)** decode/encode for tangent-space normal maps (reconstructing `Z` on export to standard RGB normal PNG and packing `XY` on import).
3. **Add rare `TX2D` codecs:** `0x0F` (`A4R4G4B4`), `0x04` (`A1R5G5B5`/`R5G6B5`), and `0x02` (`L8`).
4. **Add `TXCM` (6-face cubemap)** and **`TX3D` (3D LUT / DXT volume)** export/import.
5. **Vectorize `untile_2d`/`tile_2d` and `encode_dxt` in NumPy** (or use a fast C/Pillow/BCn encoder) so `1024×1024` car liveries convert in `< 100 ms` instead of several seconds of Python loops.
