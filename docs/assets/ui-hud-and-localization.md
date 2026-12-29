# UI, Menus (EA Apt), HUD Overlays, Fonts & Localization

This guide specifies every user-interface and text asset in **NASCAR 09 (Xbox 360)**: frontend **EA `Apt`** bundles (`qkl_interface.ast`, `qkl_boot.ast`, `qkl_fe2ig.ast`), in-game HUD overlays (`.ovl`), pit/garage choreography scripts (`.scr`), the garage camera/screen binary (`fegarage.feb`), TrueType fonts (`.ttf` + `font_extents`), and localization tables (binary `LOCH`/`LOCI`/`LOCL` `.loc` and pipe-delimited `.loc`).

---

## 1. Frontend UI — EA `Apt` Bundles (`523` Total Bundles)

NASCAR 09's frontend menus (Press Start, Main Menu, Select Driver, Track Select, Career Hub, Paint Booth, Pause Menu, button prompts) are driven by **EA `Apt`** (EA's compiled Flash/SWF runtime).

### Where `Apt` Bundles Live
| Parent Archive | Count | Examples |
| :--- | ---: | :--- |
| `qkl_interface.ast` | `352` | `ion\screen\linelook07\popup\kpop`, `external\art_common\icons-linelook07\buttonicons\360\360_a` |
| `qkl_boot.ast` | `139` | Boot/loading screens, legal screens, common UI parts |
| `qkl_fe2ig.ast` | `40` | Race pause/in-game Apt overlays |

Each entry is a **nested hash-only `BGFA 1.05`** (`name_len = 0`, `hash_bytes = 8`).

### Hash Key Encoding (`u64` `hash_raw`)
Inside every nested `Apt` `BGFA`, the 8-byte hash key encodes a deterministic `(bundle_id, resource_id)` pair:
```text
hash_raw = (uint64(bundle_id_u32) << 32) | uint32(resource_id)
```

| `resource_id` | Hex | Payload Type | Format |
| :---: | :--- | :--- | :--- |
| **`-3`** | `0xFFFFFFFD` | **Apt Constant File** (`523` total) | `"Apt constant file\x1a\x00\x00"` (Big-Endian) |
| **`-2`** | `0xFFFFFFFE` | **Apt Data Tree** (`523` total) | `"Apt Data:1:7:4\x1a\x00"` (Big-Endian) |
| **`>= 1`** | `0x00000001+` | **`XPR2` Texture** (`1,603` total) or **Apt Geometry** (`1,561+` total) | Starts with `"XPR2"`, or BE `total_size` header |

### `id = -3`: `Apt constant file` (Big-Endian)
| Offset | Size | Type | Field |
| :--- | :---: | :--- | :--- |
| `0x00` | 20 | bytes | `"Apt constant file\x1a\x00\x00"` |
| `0x14` | 4 | `u32 BE` | `apt_data_offset` |
| `0x18` | 4 | `u32 BE` | `item_count` |
| `0x1C` | 4 | `u32 BE` | `table_offset` (always `0x20`) |
| `0x20..` | `item_count * 8` | `(u32 BE, u32 BE)[]` | `(type, value_or_str_offset)` |

- `type == 1`: Null-terminated ASCII string at `value_or_str_offset` (e.g., `"ion.screen.linelook07.popup.KPop"`, `"Object"`, `"registerClass"`, button labels).
- `type == 4`: 32-bit numeric constant.

### `id = -2`: `Apt Data:1:7:4` (Big-Endian)
- `0x00..0x0F`: `"Apt Data:1:7:4\x1a\x00"`
- `0x10` (`u32 BE`): Root movieclip offset (`0x1C`), or start of `16`-byte import table `(movie_path_off: u32 BE, class_name_off: u32 BE, char_id: u32 BE, 0)` for bundles that import shared parts (e.g., `../ion/part/linelook07/Scrim` → `ion.part.linelook07.Scrim`).
- `0x14` (`u32 BE`): Entry table offset (`0x60`) when no import table precedes it.
- Followed by EA `Apt` Big-Endian character/movieclip/frame/ActionScript bytecode graph.

### `id >= 1`: `Apt Geometry` (Big-Endian, `1,561 / 1,561` Verified)
For non-`XPR2` resource entries:
| Offset | Size | Type | Field |
| :--- | :---: | :--- | :--- |
| `0x00` | 4 | `u32 BE` | `total_size` (always equals `len(payload)`) |
| `0x04` | 4 | `u32 BE` | `sub_count` |
| `0x08` | 4 | `u32 BE` | `0` |
| `0x0C` | 4 | `u32 BE` | `header_size` — **always** `0x0C + sub_count * 4` (`0x10` for `1`, `0x14` for `2`, `0x18` for `3`, `0x1C` for `4`, `0x24` for `6`, `0x2C` for `8`) |
| `header_size..` | var | BE records | Sub-mesh `data_size`, `record_count`, `ARGB` `u32 BE` vertex colors (e.g., `0xFF000000`), and `float32 BE` coordinates |

**UI Texture Swapping:** Because `id >= 1` UI icons/backgrounds (Xbox 360 button prompts, series logos, title banners, menu backdrops) are standard `XPR2` `TX2D` payloads inside hash-only `Apt` `BGFA`s, replacing them (e.g., PlayStation/PC keyboard button prompts, custom menu themes, updated series logos) only requires replacing that `resource_id` entry inside the bundle while preserving its exact 8-byte `hash_raw`.

---

## 2. In-Game HUD Overlays (`.ovl`) & Choreography Scripts (`.scr`)

### `.ovl` HUD Definitions (`326` files in `qkl_fe2ig.ast` / `overlays.ast`)
Plain-text (`cp1252`) hierarchical `ScreenOverlayDefinitions` and `Container` blocks calibrated to `1280x720` (automatically Hor+-adjusted by the recomp's aspect-ratio hooks):
- **Key properties:** `name`, `LayoutFiles { ... }`, `relX` / `relY`, `x` / `y`, `sizeX` / `sizeY`, `texture`, `Animation`, `Layer`, `Color_RGBA`, `PointSize`, `Justification`.
- **Modding Uses:** Custom broadcast HUD layouts (NASCAR on FOX/ESPN/NBC style tickers, tachometers, mirror resizing, minimalist/cockpit-only HUDs).

### `.scr` Pit-Stop & Garage Choreography Scripts (`240` files in `qkl_fe2ig.ast`)
Plain-text (`cp1252`) timeline scripts synchronizing pit crew, garage mechanics, tools, particles, and sounds:
- **Observed directives across all `240` files:** `Tool` (`3,260`), `Actor` (`2,144`), `Particle` (`1,296`), `Sound` (`252`), `Time` (`240`), `Vehicle` (`228`).

---

## 3. Frontend Garage Camera/Screen Binary (`fegarage.feb`)

Located in `qkl_boot.ast` (`18,608` bytes, **Big-Endian**):
- `0x00`: `0x00000103` (magic/version)
- `0x04`: `42` (screen/view count)
- `0x08`: `0x24`, `0x10`: `0x1134`, `0x18`: `0x1194`, `0x20`: `0x129C` (section offsets)
- Contains the screen-to-3D-camera mapping table linking frontend screen keys (`mainmenu`, `selecttrack`, `selectdriver`, `paintshop`, `haulerroom`, `careermodehub`, etc.) to their 3D garage camera positions, focal points, and transition timings.

---

## 4. Fonts (`.ttf` & `font_extents`)

- **`.ttf` (`19` total across `qkl_misc.ast` and `qkl_boot.ast`):** Standard TrueType fonts (`EAHelveticaNeueBold-Mod.ttf`, `arial.ttf`, `cour.ttf`, etc.) — directly replaceable with any `.ttf` font of compatible glyph coverage.
- **`fonts\font_extents`:** Glyph bounding/kerning metrics paired with the runtime font renderer.

---

## 5. Localization & String Tables (`.loc`)

NASCAR 09 uses **two distinct `.loc` formats** (`5` files total across `qkl_boot.ast` / `qkl_misc.ast`):

### Format A: Binary `LOCH` / `LOCI` / `LOCL` (Little-Endian)
Example: `LOCALE_ENGLISH.LOC` (`4,160` bytes, `ver = 1`, `num_languages = 1`):

#### `LOCH` Header (`0x14` bytes)
| Offset | Size | Type | Field |
| :--- | :---: | :--- | :--- |
| `0x00` | 4 | ASCII | `"LOCH"` |
| `0x04` | 4 | `u32 LE` | `chunk_size` (`0x14`) |
| `0x08` | 4 | `u32 LE` | `version` (`1`) |
| `0x0C` | 4 | `u32 LE` | `num_languages` (`1`) |
| `0x10` | 4 | `u32 LE` | `locl_offset` (e.g., `0xAC`) |

#### `LOCI` Index Chunk (starts at `0x14`)
- `0x00`: `"LOCI"` (`4 B`), `chunk_size` (`u32 LE`), `count` (`u32 LE`)
- `0x0C..`: `count` entries of `(string_id: u16 LE, str_index: u16 LE)` (`4 B` each)

#### `LOCL` String Data Chunk (starts at `locl_offset`)
- `0x00`: `"LOCL"` (`4 B`), `chunk_size` (`u32 LE`), `lang_id` (`u32 LE`), `count` (`u32 LE`)
- `0x10..`: `count` `u32 LE` offsets (relative to `locl_offset`) pointing to null-terminated **UTF-16LE** strings.

### Format B: Pipe-Delimited Text `.loc`
Examples: `10_EASO.LOC` (`84,452` B), `1_easo.loc` (`65,763` B), `UI_1_easo.loc` (`1,095` B), `IONCommon_1_easo.loc` (`977` B):
- Plain text `key=value|key2=value2|...` separated by `|` (`cp1252` / UTF-8).
- Carries the vast majority of menu strings, career/season headlines, sponsor blurbs, track descriptions, and ESPN ticker messages.

Both formats are already round-trip supported by `data_tables.py` (`CSV` ↔ `.loc`) and will be exposed cleanly in the Content Manager's **UI & Strings** tab with full-text search and translation-pack export!
