# Archives, Containers & VFS Mounting (`BGFA 1.05` & `QKLSTORAGELIST.XML`)

NASCAR 09 stores virtually all game data inside **EA Tiburon `BGFA 1.05` (`.ast`)** bigfile archives, mounted through XML storage lists inside `storages.ast`. Understanding the exact binary layout, hash scheme, and priority mount order enables **zero-repack modding** where the user's original `5.39 GB` game dump is never modified.

---

## 1. `BGFA 1.05` Binary Format Specification

Verified across all `6` top-level `.ast` archives, `104` depth-1 nested `.ast` archives, `18` depth-2 nested `.ast` archives, and `527` nested hash-only `Apt` bundles.

### 1.1 Header Layout (`0x40` bytes, Little-Endian)

| Offset | Size | Type | Field | Observed Values & Notes |
| :--- | :---: | :--- | :--- | :--- |
| `0x00` | `8` | ASCII | `magic` | `"BGFA1.05"` (`42 47 46 41 31 2E 30 35`) |
| `0x08` | `4` | `u32` | `archive_id` | Build/timestamp identifier (varies per archive) |
| `0x0C` | `4` | `u32` | `entry_count` | Number of entries in the TOC |
| `0x10` | `8` | `u64` | `toc_offset` | Always `0x40` in observed retail archives |
| `0x18` | `8` | `u64` | `toc_size` | Exact byte length: `group_count * 4 + entry_count * entry_stride` |
| `0x20` | `1` | `u8` | `toc_mode` | `0` or `1` (`1` in `storages.ast`, nested `.ast`s, and `Apt` bundles) |
| `0x21` | `1` | `u8` | `group_id_bytes` | Byte width of `group_id` per entry (`0` or `1`) |
| `0x22` | `1` | `u8` | `hash_bytes` | Byte width of entry key/hash: **`8`** (normal), **`7`** (`2` Apt bundles), **`2`** (`fonts\fonts`, `fonts\font_extents`) |
| `0x23` | `1` | `u8` | `offset_bytes` | Byte width of `offset_shifted` (`1`, `2`, `3`, or `4`) |
| `0x24` | `1` | `u8` | `comp_size_bytes` | Byte width of stored payload length (`2`, `3`, or `4`) |
| `0x25` | `1` | `u8` | `delta_size_bytes` | Byte width of `uncomp_size - comp_size` (`0`, `2`, or `3`) |
| `0x26` | `1` | `u8` | `align_shift` | Alignment exponent (`align = 1 << align_shift`): `2` (`4 B`), `3` (`8 B`), `4` (`16 B`), **`16` (`65,536 B` / `64 KB`)** |
| `0x27` | `1` | `u8` | `reserved_27` | Always `0` |
| `0x28` | `4` | `u32` | `group_count` | Number of `u32` prefix entries (`>= 1` in every valid retail `.ast`) |
| `0x2C` | `4` | `u32` | `name_len` | Fixed null-padded ASCII path field width: `0` (hash-only), `43` (`shaders.ast`), `99`, or `100` |
| `0x30` | `16` | `bytes` | `padding` | Zero-filled (`0x00 * 16`) |

### 1.2 Table of Contents (TOC) & Variable-Width Records

Starting at `toc_offset` (`0x40`):

1. **Group Prefix Table:** `group_count * 4` bytes (`u32[group_count]` LE). Every valid game `.ast` contains at least one entry (e.g., `0x8FE5B6D9` in `storages.ast`, or FourCC-like tags such as `0x2E585052` `".XPR"` / `0x536E6441` `"SndA"`).
2. **Entry Records:** `entry_count` fixed-stride records of width:
   ```text
   entry_stride = 1 + group_id_bytes + hash_bytes + offset_bytes + comp_size_bytes + delta_size_bytes + name_len
   ```
   Each record stores little-endian unsigned integers:
   - **`flags` (`1 B`):**
     - Bit `0` (`0x01`): `1` = zlib compressed, `0` = stored raw.
     - Bit `4` (`0x10`): `1` = inline ASCII filename present (`name_len > 0`), `0` = hash-only (`name_len == 0`).
   - **`group_id` (`group_id_bytes`):** Index into the group prefix table.
   - **`hash` (`hash_bytes`):** Lookup key (see §1.3).
   - **`offset_shifted` (`offset_bytes`):** Byte offset in archive is `offset_shifted << align_shift`.
   - **`comp_size` (`comp_size_bytes`):** Stored byte length in archive.
   - **`delta_size` (`delta_size_bytes`):** `uncomp_size = comp_size + delta_size` (`0` when uncompressed).
   - **`filename` (`name_len`):** Null-terminated, null-padded ASCII path (when `name_len > 0`).

### 1.3 Hash Algorithm (`FNV-1a 64-bit`) & Special Keys

- **Standard Named Entries (`hash_bytes == 8`, `name_len > 0`):**
  64-bit **FNV-1a** of the **ASCII uppercased** `toc_name` (including backslashes `\` and extensions), stored Little-Endian:
  - Offset basis: `0xCBF29CE484222325`
  - Prime: `0x100000001B3`
  - Verified **100% exact (`11,935 / 11,935` entries)** across all top-level and named depth-1 `.ast` archives.
- **Nested Hash-Only `Apt` UI Bundles (`name_len == 0`):**
  The key is **not** an FNV-1a path hash — it encodes `(bundle_id_u32 << 32) | (resource_id_u32)` (`-3` = Apt Constant File, `-2` = Apt Data Tree, `>= 1` = `XPR2` texture or Apt Geometry). When `bundle_id` fits in 24 bits, EA's packer shrinks `hash_bytes` to `7` (seen in `ion\part\linelook07\multilevelsliderbar` and `nascar\screen\career\selectmanufacturer`).
- **Font Bundles (`fonts\fonts`, `fonts\font_extents`):**
  Uses `hash_bytes = 2` with 16-bit sequential IDs (`1000..1004` = `0x03E8..0x03EC` for `.ttf` fonts; `1005` = `0x03ED` for `font_extents`).

### 1.4 Compression, Alignment & Sort Rules

| Rule | Verified Behavior |
| :--- | :--- |
| **Zlib Header** | All compressed entries use standard zlib **`0x78 0xDA`** (`level = 9`, `flags = 0x11`). |
| **Always Uncompressed (`flags = 0x10`)** | Nested `.ast` archives (`100%`), extensionless `<noext>` entries (`Apt` bundles, `sfx_ui`, `shaders.ast`), streaming media (`.vp6` in `qkl_stream.ast`, `*_SNS`, `*_DAT`), and tiny payloads (`<= 64 B`, e.g., `.alt` files). |
| **Streaming Alignment** | `qkl_stream.ast` uses `align_shift = 4` (`16 B`). `sfx_stream.ast` (`85` entries) and `commentary_stream.ast` (`255` entries) use **`align_shift = 16` (`64 KB`)** so `offset_bytes = 2` addresses up to `4 GB` for direct `rw::audio::core::StreamPool` reads. |
| **TOC Ordering** | `storages.ast`, `shaders.ast`, `sfx_ui.ast`, and `sfx_swap.ast` sort TOC records by **ascending `u64` hash** (binary search compatible). `sfx_preload.ast` and `commentary_preload.ast` sort alphabetically by `toc_name`. Top-level `qkl_*.ast` archives preserve data-bucket order. |

---

## 2. Archive Nesting Hierarchy (Depth 0 → Depth 2)

```text
storages.ast (732 B)
 ├── QKLSTORAGELIST.XML
 └── QUICKLOADBOOTSTORAGELIST.XML

qkl_boot.ast (185.6 MB, 4,286 entries, 8 depth-1 .ast)
 ├── shaders.ast              (3.97 MB, 150 entries, align=4, name_len=43)
 ├── sfx_swap.ast             (21.94 MB, 577 entries, align=8)
 ├── sfx_preload.ast          (0.04 MB, 42 entries, align=8)
 ├── sfx_ui.ast               (0.55 MB, 22 entries, align=8)
 ├── swappables.ast           (5.24 MB, 444 entries: 277 .dds + 167 .xpr)
 ├── vehicles.ast             (0.13 MB, 312 entries: 154 .veh + 158 .alt)
 ├── commentary_preload.ast   (0.10 MB, 512 entries)
 └── garage.AST               (18.62 MB, 118 entries: 115 .xpr + 2 .txt + 1 .rsf)

qkl_fe2ig.ast (2.35 GB, 1,503 entries, 96 depth-1 .ast, 18 depth-2 .ast)
 ├── commoninstances.AST      (33.28 MB, 630 entries)
 ├── overlays.ast             (0.84 MB, 363 entries)
 ├── particles.ast            (0.60 MB, 50 entries)
 ├── sfx_stream.ast           (198.25 MB, 85 entries, align=65536)
 ├── commentary_stream.ast    (47.08 MB, 255 entries, align=65536)
 ├── paint.ast                (55.25 MB, 5 depth-2 .ast)
 │    ├── SPRINT.AST          (22.52 MB, 210 entries)
 │    ├── NATIONWIDE.AST      (17.28 MB, 156 entries)
 │    ├── CRAFTSMAN.AST       (15.33 MB, 126 entries)
 │    ├── MAPNUMBERS.AST      (0.12 MB, 153 entries)
 │    └── MISSING.AST         (1 entry)
 ├── pitmanager.ast           (47.73 MB, 13 depth-2 .ast: PIT_*.AST, PITANIM_*.AST)
 └── <89 track/event .ASTs>   (e.g., daytona500.AST: 341 entries)

qkl_misc.ast (386.2 MB, 4,474 entries)
qkl_interface.ast (11.3 MB, 352 hash-only Apt bundles)
qkl_stream.ast (2.46 GB, 165 .vp6 FMVs, align=16)
```

---

## 3. Runtime Storage Loader & Priority Hierarchy (`default.xex`)

### 3.1 Boot Probe Order (`sub_821F4BD8`)
At startup, `sub_821F4BD8` (`nascar09_recomp.67.cpp:768`) calls `sub_821F4298` with a 3-entry fallback table:
1. `0`: `qklstoragelist.xml` (loaded from `storages.ast` in retail builds)
2. `1`: `bigfilestoragelist.xml` (legacy split-archive dev manifest still present in `qkl_misc.ast`)
3. `2`: `storagelist.xml` (loose-file dev manifest still present in `qkl_misc.ast`)

BGFA archive I/O and TOC query/stream dispatch execute through `sub_82415E88` (`nascar09_recomp.121.cpp`), `sub_82417568` (`nascar09_recomp.59.cpp`), and `sub_82417AA8` (`nascar09_recomp.157.cpp`).

### 3.2 `QKLSTORAGELIST.XML` Priority Stack
Higher `priority` values shadow lower ones whenever the same normalized path/hash exists in multiple mounted storages:

| Priority | Mounted Archives |
| :---: | :--- |
| **`99+`** | **Modding Overlay Delta `.ast` / Loose-File Mounts** (injected via `storages.ast` in `game_vfs_overlay`) |
| `51` | `commoninstances.ast`, `pitmanager.ast`, `paint.ast`, `Nationwide.ast`, `Sprint.ast`, `craftsman.ast`, `mapnumbers.ast`, `sfx_swap.ast` |
| `20` | `qkl_stream.ast`, `sfx_stream.ast`, `commentary_stream.ast` |
| `10` | `qkl_boot.ast`, `qkl_fe2ig.ast` |
| `6` | `shaders.ast`, `sfx_preload.ast`, `sfx_ui.ast`, `commentary_preload.ast` |
| `5` | `qkl_misc.ast`, `qkl_interface.ast` |

### 3.3 Supported `<storage>` Mount Types (Verified from `qkl_misc.ast :: StorageList.xml`)
EA's storage parser natively accepts **two** mount types:
- **Bigfile (`.ast`):**
  ```xml
  <storage name="mod_pack.ast" type="bigfile" recurse="false" priority="99" numfiles="128" extensions="false" />
  ```
- **Loose-File Directory (`TIB:\`):**
  ```xml
  <storage name="TIB:\Mod\GameData" type="loosefile" recurse="true" priority="99" numfiles="512" extensions="true" />
  ```

---

## 4. Zero-Repack Modding Architecture (ReXGlue `game_vfs_overlay`)

ReXGlue SDK supports `title.game_vfs_overlay`, which layers a host directory cleanly over `game:` without modifying any file inside the user's stock dump:

1. The Content Manager compiles modified assets into one or more small **`priority="99"`** delta `.ast` files (e.g., `n09_mods.ast`, plus `n09_mods_stream.ast` with `align_shift = 16` for uncompressed streamed audio/VP6) inside the active overlay directory.
2. It emits a tiny updated **`storages.ast`** (`~780 B`) in the overlay directory whose `QKLSTORAGELIST.XML` appends the `priority="99"` delta mount(s) at the bottom.
3. For assets mounted globally (`paint.ast` liveries, `.rsf` tracks/cars, `.hdv`/`.pm`/`.tbc`/`.svm`, `.edb`/`.srs`/`.gdb`, `.loc`, `sfx_*`, `commentary_*`, `.vp6`), individual modified entries inside `n09_mods.ast` immediately shadow the retail copies.
4. For small depth-1 sub-archives opened explicitly by archive name rather than global entry lookup (such as `vehicles.ast` `130 KB`, `overlays.ast` `840 KB`, `swappables.ast` `5.2 MB`, or a single track event `.AST`), placing the rebuilt small sub-archive inside `n09_mods.ast` shadows the parent `qkl_boot.ast`/`qkl_fe2ig.ast` archive entry **without ever repacking `qkl_boot.ast` or `qkl_fe2ig.ast`**.
5. **Reverting to Stock** is instant: clear `title.game_vfs_overlay` (or uncheck the mod pack). The `5.39 GB` retail dump remains 100% untouched.

---

## 5. Required Tooling Fixes (`python/tools/bgfa.py`)

Auditing `python/tools/bgfa.py` against all edge cases identified the following upgrades needed for the Content Manager backend:
- Add a **`build_delta_bgfa(entries_map, out_ast, align_shift=3, sort_by_hash=True)`** builder that constructs brand-new `BGFA 1.05` delta archives from scratch without needing an existing `manifest.json` template (auto-setting `group_count = 1`, `group_table = 0x8FE5B6D9`, proper `FNV-1a` hashes, uncompressed `flags = 0x10` for nested `.ast` / `<noext>` / `.vp6` / streams / `<= 64 B`, and `zlib level=9` `flags = 0x11` for everything else).
- Add **recursive depth-0/1/2 virtual path resolution** (`archive.ast::sub.ast::entry`) and random-access single-entry extraction without unpacking entire gigabyte archives to disk.
- Preserve exact `hash_bytes` (`2`, `7`, `8`), `align_shift` (`2..16`), and `name_len` (`0`, `43`, `99`, `100`) on round-trip.
