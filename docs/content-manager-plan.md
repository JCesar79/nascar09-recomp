# NASCAR 09 Content Manager & Native Converter Suite — Master Blueprint

> **Branch:** `modding` (`E:\Apps\N09 modding stuff\recomp\nascar09-rexglue-modding`)
> **Reference Architecture:** [`mauricristiano95-hub/F1_CE_PS3`](https://github.com/mauricristiano95-hub/F1_CE_PS3) (`launcher/cm/`, `tools/cm_backend.py`, `tools/season_pack.py`, `TRACK_MANAGER_SPEC.md`, `runtime/mods.cpp`)
> **Asset Foundation:** [`docs/assets/README.md`](assets/README.md) (all `47,543` retail entries verified across `6` top-level `.ast` archives)

---

## 1. Design Philosophy: Zero-Headache Modding

Modding console sports/racing games historically fails for three reasons:
1. **Format friction:** Creators have to manually run 6 command-line tools to swizzle Xbox 360 textures, encode proprietary audio, hex-edit `.RSF` vertex counts, and repack 2.4 GB `.ast` archives.
2. **Destructive edits & silent conflicts:** Overwriting retail dumps or dropping loose mods on top of each other silently clobbers shared tables (such as roster entries, localization files, or `music_def.xml`).
3. **No visual feedback:** Creators have to launch the game and load into Daytona just to discover a flipped UV, mismatched driver ID, or broken loop point.

Our **NASCAR 09 Content Manager (`nascar09_content_manager.exe`)** eliminates all three problems by adapting the proven architecture of **`F1_CE_PS3`** specifically to NASCAR 09's Tiburon/ISI engine and ReXGlue runtime:

| Capability | `F1_CE_PS3` Reference Pattern | NASCAR 09 Content Manager Adaptation |
| :--- | :--- | :--- |
| **UI ↔ Backend Split** | Native C++ desktop GUI (`launcher/cm/`) talking over **newline-delimited JSON stdin/stdout** to a persistent Python worker (`tools/cm_backend.py`) + standalone CLI pack builder (`tools/season_pack.py`). | Native C++23 `nascar09_content_manager.exe` (matching `nascar09_launcher.exe`'s NASCAR 09 aesthetic, launchable right from the Launcher) ↔ persistent Python worker `tools/cm_backend.py` + CLI `tools/mod_pack_builder.py`. |
| **Single-Source-of-Truth Packs** | Creators edit standard files (`PNG`/`DDS`, `GLB`/`OBJ`, `WAV`/`MP3`, `JSON`/`CSV`) inside a self-contained Mod Pack folder; clicking **Apply** compiles them into game format. | Same declarative **Mod Pack** folder (`pack.json` + human-friendly `ROSTER/`, `LIVERIES/`, `MODELS/`, `TRACKS/`, `AUDIO/`, `PHYSICS/`, `UI/`, `STRINGS/`). Never touch raw `.xpr`, `.rsf`, or `rbas` by hand! |
| **Non-Destructive Deployment** | Installs mods via runtime mod layer (`runtime/mods.cpp`) with 1-click **Revert to Stock**. | **Zero-Repack VFS Overlay:** Compiles only modified assets into tiny `priority="99"` delta `.ast`s (`n09_mods.ast` + `n09_mods_stream.ast`) + `storages.ast` inside ReXGlue's `title.game_vfs_overlay`. Retail `5.39 GB` dump is **never modified**; **Revert to Stock** takes <100 ms. |
| **Conflict-Safe Multi-Pack Layering** | Explicitly solves shared-table clobbering (avoiding the `entities.bin` conflict pitfall documented in `TRACK_MANAGER_SPEC.md`). | **Field-level semantic merging** for shared tables (`.veh` rosters, `.loc` strings, `.edb`/`.gdb` calendars, `music_def.xml`) + deterministic pre-build **Conflict Inspector** before applying stacked packs. |
| **Built-In Live Previews** | `preview.cpp`, `livery.cpp`, `model3d.cpp`, `engine_editor.cpp`, commentary browser. | Integrated **3D Car/Track Viewport** (showing live `.RSF` + livery `.XPR` + UV wireframe), **Livery & Number Paint Preview**, **Audio/Spotter/Engine RPM Previewer**, and **2D Top-Down `.AIW` Corridor Viewer**. |

---

## 2. End-to-End Architecture & Zero-Repack Pipeline

```mermaid
flowchart LR
    subgraph User["Creator Workspace (Common Formats Only)"]
        Pack["Mod Pack Folder(s)\npack.json\nROSTER/*.csv|json\nLIVERIES/*.png|dds\nMODELS/*.glb|obj\nAUDIO/*.wav|mp3|ogg|flac\nTRACKS/*  PHYSICS/*  UI/*  STRINGS/*"]
    end

    subgraph App["nascar09_content_manager.exe (C++23 GUI)"]
        Tabs["8 Tabs + 3D/Livery/Audio/AIW Previews\nConflict Checker & Pack Load-Order Stack"]
    end

    subgraph Backend["tools/cm_backend.py (Persistent JSON-RPC Worker)"]
        Conv["Native Converter Suite (tools/modding/)\ntex_convert | rsf_model | audio_rbas\ndata_tables | vp6_mux | bgfa_delta"]
        Merger["Semantic Table Merger\n(.veh, .loc, .gdb, music_def.xml)"]
    end

    subgraph Overlay["ReXGlue title.game_vfs_overlay (Zero Retail Edits)"]
        Storages["storages.ast\n(QKLSTORAGELIST.XML + priority=99 mounts)"]
        DeltaRAM["n09_mods.ast\n(priority=99, RefPack/uncompressed, 16 B align)"]
        DeltaStr["n09_mods_stream.ast\n(priority=99, uncompressed, 64 KiB align)"]
        Game["nascar09.exe\n(Retail assets/ 100% untouched)"]
    end

    Pack <--> Tabs
    Tabs <-->|"NDJSON stdin/stdout"| Backend
    Conv --> Merger
    Merger --> Storages
    Merger --> DeltaRAM
    Merger --> DeltaStr
    Storages --> Game
    DeltaRAM --> Game
    DeltaStr --> Game
```

### 2.1 Zero-Repack Deployment Mechanics (Verified on Retail Loader)
As verified in [`docs/assets/archives-and-vfs.md`](assets/archives-and-vfs.md):
1. Retail `storages.ast` (`732 B`) contains `QKLSTORAGELIST.XML`, which registers `qkl_boot.ast`, `qkl_misc.ast`, `qkl_fe2ig.ast`, `qkl_interface.ast`, `qkl_stream.ast`, `paint.ast`, `sfx_swap.ast`, etc. at priorities `5..51`.
2. When the user clicks **Apply Mod Stack**, `tools/mod_pack_builder.py`:
   - Resolves enabled Mod Packs in user-defined load order (highest priority wins per asset, with semantic key merging for shared tables).
   - Converts only changed assets (with an incremental SHA-256 build cache in `mods/.cache/` so re-applying a 50-car season pack after tweaking 1 livery takes **<2 seconds**!).
   - Packages regular overrides (liveries `.XPR`, models `.RSF`, physics `.hdv`/`.tbc`/`.svm`, tracks `.AIW`/`.BLE`/`.CAM`, rebuilt small sub-archives like `vehicles.ast` `130 KB` / `overlays.ast` `840 KB` / individual event `.AST`s, RAM `rbas` audio, `.loc` strings) into **`n09_mods.ast`** (`priority="99"`).
   - Packages streamed overrides (`*_SNS` music, `*_DAT` spotter/commentary, `.vp6` FMVs) into **`n09_mods_stream.ast`** (`priority="99"`, `flags = 0x10` uncompressed, `align_shift = 16` for 64 KiB audio streams / `align_shift = 4` for `.vp6`).
   - Emits a tiny patched **`storages.ast`** (`<1 KB`) mounting both delta `.ast`s at `priority="99"` and writes all three files into the ReXGlue `title.game_vfs_overlay` directory (`mods/active_overlay/`).
   - Writes `mods/active_state.json` tracking exact active packs, build hashes, and conflict resolutions.
3. **Optional Runtime Safety Net (`src/io/mod_vfs_hooks.cpp`):** If live testing uncovers any asset lookup path that opens a nested sub-archive directly by parent handle without consulting top-level `QKLSTORAGELIST.XML` priority (for example, hash-only depth-1 Apt bundles or direct `paint.ast` sub-handles), we will add a clean, lightweight `REX_HOOK_RAW` VFS overlay hook in `nascar09.exe` (mirroring `F1_CE_PS3`'s `runtime/mods.cpp`) so **100% of all 47,543 entries** are guaranteed overridable with zero multi-GB repacking.

### 2.2 Declarative Mod Pack Structure
Every mod — whether a single Jeff Gordon throwback paint scheme, a spotter voice pack, a realistic physics mod, or a complete 2026 Season Total Conversion — uses the exact same human-readable folder layout (also zip-importable as `.n09mod.zip`):

```text
mods/packs/<pack_id>/
├── pack.json                  # Name, author, version, category, dependencies, load_order_hint, thumbnail.png
├── ROSTER/
│   ├── drivers.csv            # Partial or full driver/AI rating overrides (merged by DriverID / VehFile)
│   └── series_rules.json      # .srs points, field sizes, SpeedComp overrides
├── LIVERIES/
│   ├── SPRINT/
│   │   └── 24_JeffGordon/
│   │       ├── body.png       # Auto-converted -> mipmapped DXT5 XPR2 (PAINT_COL.XPR)
│   │       ├── number.png     # Auto-converted -> MAPNUMBERS.AST XPR2
│   │       ├── suit.png       # Driver firesuit / helmet / pitbox overrides
│   │       └── livery.json    # Target slot, alt slot, paint finish metadata
│   ├── NATIONWIDE/
│   └── CRAFTSMAN/
├── MODELS/
│   └── <target_rsf_stem>/
│       ├── mesh.glb           # Arbitrary-topology GLB/OBJ -> native .RSF (preserving scene graph & materials)
│       └── model.json         # Target archive path, LOD policy, material/shader bindings
├── TRACKS/
│   └── <event_or_venue>/
│       ├── event.json         # .edb laps, TrackID, EventName, time-of-day
│       ├── signage/           # *.png / *.dds -> track billboard & wall .XPR overrides
│       ├── lighting.json      # .ble keyframes + .sha + LUT PNG -> TX3D + skybox -> TXCM
│       ├── aiw_patch.json     # .aiw waypoints, corridors, grid overrides
│       └── cameras.json       # .cam / .cin overrides
├── AUDIO/
│   ├── music/                 # *.wav|mp3|ogg|flac + music.json -> sfx_swap stub + *_SNS stream + music_def.xml
│   ├── engines/               # *.wav + engine_curves.json -> looping R_ACL/DCL + ENGINE_* RPM curves
│   ├── sfx/                   # *.wav -> sfx_ui / sfx_swap rbas (PCM16BE or EALayer3)
│   └── commentary/            # *.wav or {"action": "silence"} -> spotter/commentary clip overrides
├── PHYSICS/
│   ├── sprint_hdv.json        # .hdv chassis/aero/engine/driveline overrides
│   ├── tires_tbc.json         # .tbc slip curves & compounds
│   ├── damage.json            # damage.ini / blendmap.txt overrides
│   └── setups/                # *.svm per-track AI/player setup overrides
├── UI/
│   ├── icons/                 # *.png -> qkl_interface.ast Apt XPR2 texture swaps (e.g. PS/PC prompts)
│   ├── hud/                   # *.ovl layout overrides
│   ├── fonts/                 # *.ttf replacements
│   └── videos/                # *.mp4 -> .vp6 (SCHl) / .wmv replacements
└── STRINGS/
    └── strings.json           # Key-value patches merged cleanly into LOCALE_ENGLISH.LOC & *_EASO.LOC
```

---

## 3. Native Format Converter Suite (`tools/modding/`)

All existing baseline scripts in `E:\Apps\N09 modding stuff\python\tools\` (`bgfa.py`, `tex_convert.py`, `rsf_model.py`, `audio_rbas.py`, `data_tables.py`, `inspect_formats.py`) will be migrated into the repo at **`tools/modding/`**, unified into a clean Python package with a comprehensive `pytest` round-trip verification suite against live retail fixtures, and upgraded to close every single technical gap discovered during our asset audit:

| Module | Common Input/Output | Native NASCAR 09 Target | Key Upgrades Over Existing `python/tools/` |
| :--- | :--- | :--- | :--- |
| **`bgfa.py`** | Virtual paths (`a.ast::b.ast::c`), delta build manifests | `BGFA 1.05` (`.ast`) | Add `build_delta_bgfa()`, single-entry streaming reader across 3 nesting depths, explicit `align_shift = 16` (`64 KiB`) + `flags = 0x10` stream mode, `hash_bytes = 2/7/8`, `name_len = 43`, and `storages.ast` generator. |
| **`tex_convert.py`** | `PNG`, `DDS` (BC1/2/3/5, RGBA), `TGA`, `HDR` cube strips, 2D HALD LUT `PNG` | `XPR2` (`TX2D`, `TXCM`, `TX3D`) | Full **mipmap chain regeneration** on import (`dw[4]`/`dw[5]` mip offsets + `XGAddress2DTiledOffset` per mip), **NumPy-vectorized** tiling/untiling (100x faster than Python loops), plus missing codecs: **`DXN`/`BC5`** (`0x71`, normal maps!), **`A4R4G4B4`** (`0x0F`), **`A1R5G5B5`** (`0x11`), **`L8`** (`0x02`), **`TXCM`** 6-face cubemaps, and **`TX3D`** `32×32×32` color-grading LUTs. |
| **`rsf_model.py`** | `glTF 2.0` (`.glb` w/ embedded PBR/diffuse textures), Wavefront `.obj` | `.RSF` (`OFNI`, `NBOJ`, `MOEG` v1/v2, `TMFV`, `MRTS`, `XDNI`, `HSEM`, `RLCV`, `TXET`, `RDHS`, `LTAM`, `FRGS`) | Fix **explicit `MOEG` named-object binding** (never assume `MRTS[i] == SGNodeRenderable[i]`), support **arbitrary-topology `.glb`/`.obj` import** (new vertex/index counts, automatic tangent-space/normal generation, bounding box recomputation, multi-LOD preservation), support all **16 `TMFV` vertex formats**, `RLCV` vertex colors, `MOEG v1`, and `LTAM 4v\0\0` shader parameter preservation. |
| **`audio_rbas.py`** | `WAV`, `MP3`, `OGG`, `FLAC`, JSON RPM curves | `rbas` (`sabr`), `EAAC` (`SNR`/`SNS` v0: `PCM16BE`, `EALayer3 v1`, `XMA2`), `*_SNS`/`*_DAT`, `ENGINE_*` | Eliminate mandatory external `ealayer3.exe` via **zero-dependency `PCM16BE` (`0x02`)** + **pure-Python `EALayer3 v1` (`0x05`) granule packer** (using `lameenc`), support **streamed `SNS` + `200 B` `rbas` stub (`pyta=0`)** for custom EA Trax, looping `flags=0x20` for engines, commentary clip swap/silence (`commentary_preload` + `commentary_stream`), and `ENGINE_*` RPM curve editor. |
| **`data_tables.py`** | `CSV`, `JSON`, `XML` | `.veh`/`.alt`, `.edb`, `.srs`, `.gdb`, `.hdv`, `.pm`, `.tbc`, `.svm`, `.aiw`, `.cam`, `.cin`, `.gal`, `.ble`, `.lnx`, `.ovl`, `.scr`, `.loc` (`LOCH` & pipe), binary `*COLOR.TXT`, `setupLODManager.xml` | Lossless comment-preserving ISI/rFactor text round-tripper, recursive `{ ... }` `.gdb`/`.ovl` parser, binary `*PITBOXCOLOR.TXT`/`*INSTCOLOR.TXT` BE array converter, schema validator (preventing physics/ID crashes), and **semantic key-level merger** for stacked Mod Packs. |
| **`apt_ui.py`** *(new)* | `PNG`, `JSON` string patches | Hash-only `qkl_interface.ast` EA `Apt` bundles (`id=-3`, `-2`, `>=1`) | Inspect & replace `XPR2` textures (`id >= 1`) inside `Apt` bundles while preserving exact `(bundle_id << 32) | resource_id` hashes, plus safe string/constant inspection (`id = -3`). |
| **`vp6_video.py`** *(new)* | `MP4` / `AVI` / `PNG` sequence + `WAV` | `.vp6` (`SCHl`/`MVhd`/`SCCl`/`MV0K`/`MV0F`), `.wmv` | Inspect/extract retail `.vp6` streams and mux custom intro/tutorial/badge videos (or instant-skip 1-frame intro replacements) into `align_shift = 4` uncompressed `SCHl` streams. |
| **`cm_backend.py`** *(new)* | NDJSON stdin/stdout RPC | All converters + pack builder + preview cache | Persistent Python backend process modeled directly on `F1_CE_PS3`'s `tools/cm_backend.py`: indexes retail `.ast` catalog once, serves instant thumbnails/3D `.glb` previews/audio `.wav` previews, validates packs, runs incremental builds, and executes 1-click **Revert to Stock**. |

---

## 4. Desktop Content Manager UI (`nascar09_content_manager.exe`)

Built in C++23 right inside this repository (`src/cm/`) using the same visual language, color palette (NASCAR 09 crimson/carbon/chrome), Direct2D/D3D11 rendering, and SDL3 gamepad support already proven in `nascar09_launcher.exe` (with an embedded **Content Manager** button added to `nascar09_launcher.exe`).

### 4.1 The 8 Core Tabs

| # | Tab | Creator Experience (Zero Headaches) |
| :-: | :--- | :--- |
| **1** | **Mod Packs & Load Order** | Drag-and-drop `.n09mod.zip` install, enable/disable toggles, drag-to-reorder load priority, **Conflict Inspector** (shows exact overlapping drivers/tracks/files before building), **Apply to Game** (progress bar + incremental build), **Revert to Stock**, and **Launch NASCAR 09**. |
| **2** | **Drivers & Roster** | Filterable table of all `154` drivers (`Sprint` 63 / `Nationwide` 50 / `Craftsman` 41) + `158` `.alt` slots. Edit names, car numbers, sponsors, manufacturers, teams, and every AI rating (`Intimidation`, `Courtesy`, `Speed*`, `Consistency`, `Aggression`, `ChaseRating`), with **CSV/JSON Bulk Import & Export** for full-season rosters. |
| **3** | **Cars & Liveries** | Visual card grid of every driver & paint scheme (`paint.ast`). Drag-and-drop a `PNG`/`DDS` paint template directly onto a car slot → automatic mipmapped `XPR2` conversion + **live 3D rotating car preview** with toggleable UV wireframe, number plate (`MAPNUMBERS.AST`), and damage blend preview. Export stock templates in 1 click. |
| **4** | **3D Models (`.RSF`)** | Browse car chassis, wheels, pit props, and track `.RSF`s. Export any retail model to **`.glb` (with textures already embedded)** for Blender, then re-import modified `.glb`/`.obj` with automatic topology/LOD/material mapping and live 3D viewport inspection. |
| **5** | **Tracks & Events** | All `25` venues & `86` `.EDB` events. Edit lap counts, event names, schedules (`SeasonMode_*.gdb`), drag-and-drop track billboard/wall signage PNGs, tweak `.ble` sun/sky lighting & `TX3D` color-grading LUTs with live preview, and adjust `.cam` TV cameras. |
| **6** | **Audio, Music & Spotter** | **EA Trax Jukebox** (drop `MP3`/`WAV`/`OGG`/`FLAC` onto any of the 15 soundtrack slots + edit Artist/Title in `music_def.xml`), **Engine Sound & RPM Curve Editor** (play/swap `R_ACL`/`DCL` loops & edit `ENGINE_*` curves), **Spotter/Commentary Browser** (listen, replace, or mute individual calls), and **UI SFX** swapper. |
| **7** | **Physics, Tires & AIW** | Guided sliders & numeric editors for `.hdv` (aero, drag, engine torque, suspension), `.tbc` (tire grip/wear/slip curves), `.svm` track setups, `damage.ini`, and an interactive **2D Top-Down `.AIW` Viewer** showing track centerline, fastest groove, corridor widths (`wp_width`), grid, and pit lane. |
| **8** | **UI, HUD & Strings** | Swap button prompt icons (`qkl_interface.ast` Apt `XPR2`s — e.g. PlayStation / Keyboard prompts), customize `.ovl` HUD positions/colors, swap `.ttf` fonts, tweak `setupLODManager.xml` draw distances, and search/edit/translate every `.loc` string with diff-only export. |

### 4.2 IPC Protocol (`nascar09_content_manager.exe` ↔ `tools/cm_backend.py`)
Mirrors `F1_CE_PS3`'s clean newline-delimited JSON protocol over stdin/stdout (zero sockets, zero firewall prompts, clean teardown):
- **Request:** `{"id": 42, "cmd": "preview_livery", "pack": "2026_season", "slot": "SPRINT/24_GORDON"}`
- **Streaming Progress:** `{"id": 42, "event": "progress", "pct": 65, "msg": "Converting DXT5 mipmaps (1024x1024)..."}`
- **Response:** `{"id": 42, "ok": true, "data": {"glb_path": "...", "tex_path": "...", "warnings": []}}`

---

## 5. Phased Implementation Roadmap

Each phase produces a **working, verifiable milestone** that can be tested independently before moving to the next:

### Phase M1 — Core Native Converter Suite & Delta `BGFA` Engine (`tools/modding/`)
- Migrate and upgrade `bgfa.py`, `tex_convert.py`, `rsf_model.py`, `audio_rbas.py`, `data_tables.py`, plus new `apt_ui.py` into `tools/modding/`.
- Implement NumPy-accelerated mipmapped `XPR2` (`TX2D`/`TXCM`/`TX3D`, all 8 codecs incl. `DXN`/`BC5`).
- Implement `MOEG`-bound arbitrary-topology `.glb`/`.obj` → `.RSF` converter.
- Implement pure-Python `PCM16BE` + `EALayer3 v1` + streamed `SNS` audio encoder (no `ealayer3.exe` needed).
- Implement `build_delta_bgfa()` + `storages.ast` `priority="99"` generator.
- **Verification Gate:** Automated `pytest` suite running lossless round-trip & live retail fixture tests across all asset classes.

### Phase M2 — Mod Pack Compiler, Semantic Merger & Live In-Game VFS Verification
- Build `tools/mod_pack_builder.py` (CLI) and `tools/cm_backend.py` (NDJSON worker) with incremental SHA-256 caching, semantic `.veh`/`.loc`/`.gdb`/`music_def.xml` merging, and Conflict Inspector.
- **Live In-Game Verification:** Deploy a smoke-test Mod Pack via `title.game_vfs_overlay` + `priority="99"` delta `.ast` modifying (1) a driver name/rating in `vehicles.ast`, (2) a car livery `.XPR` in `paint.ast`, (3) a custom EA Trax song in `sfx_swap`/`sfx_stream` + `music_def.xml`, (4) a `.loc` menu string, and (5) a `.edb` race lap count — confirm **all 5 work live in `nascar09.exe` with zero retail file edits** (adding `src/io/mod_vfs_hooks.cpp` only if any retail path bypasses `QKLSTORAGELIST.XML` priority).

### Phase M3 — Desktop Content Manager Core UI (`nascar09_content_manager.exe`)
- Scaffold C++23 `nascar09_content_manager.exe` (CMake target alongside `nascar09_launcher.exe`), NDJSON worker bridge, and NASCAR 09 UI theme.
- Deliver Tabs 1, 2, 3, and 6: **Mod Packs & Load Order**, **Drivers & Roster**, **Cars & Liveries** (with drag-and-drop PNG/DDS import + template export + 2D/3D preview), and **Audio, Music & Spotter** (with live playback & waveform preview).
- Add **Open Content Manager** launch button in `nascar09_launcher.exe`.

### Phase M4 — Full 3D Viewport, `.RSF` Model Pipeline & Track/Event Manager
- Embed interactive D3D11/OpenGL 3D orbit/wireframe/material viewport in `nascar09_content_manager.exe` for **Cars & Liveries** and **3D Models (`.RSF`)** (Tab 4).
- Deliver **Tracks & Events** (Tab 5): event calendar editor, billboard/wall signage swapper, `.ble` lighting & `TX3D` LUT previewer, and `.cam` editor.

### Phase M5 — Physics/AIW/UI/Strings Editors, FMV Converter & Release Packaging
- Deliver **Physics, Tires & AIW** (Tab 7, including 2D top-down `.AIW` spline/corridor inspector) and **UI, HUD & Strings** (Tab 8, including Apt icon swapper, `.ovl` HUD editor, `setupLODManager.xml` preset, and searchable `.loc` translator).
- Add `vp6_video.py` FMV muxer/skipper.
- Bundle embedded Python runtime + `nascar09_content_manager.exe` cleanly into `scripts/package_release.ps1` so end users never have to install Python or pip packages manually!
