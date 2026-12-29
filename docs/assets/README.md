# NASCAR 09 (Xbox 360) — Technical Asset Architecture & Reference

Comprehensive, empirically verified documentation of every asset format in **NASCAR 09** (Xbox 360, Title ID `45410845`, Media ID `1FD89D56`), organized by **how each asset class works in-game** and designed as the engineering foundation for the NASCAR 09 Content Manager and native format converters.

All byte offsets, struct layouts, endianness rules, counts, and runtime loading behaviors have been verified directly against the complete **47,543-entry** recursive census of all `6` top-level `.ast` archives (`104` depth-1 and `18` depth-2 nested `.ast` archives) and the recompiled `default.xex` (`default_base.exe`, image base `0x82000000`).

> [!IMPORTANT]
> **No copyrighted game files or extracted retail assets are included.** This directory contains only clean-room format specifications, schemas, and architectural documentation.

---

## Subsystem Documentation Index

| Guide | In-Game Role | Formats Covered |
| :--- | :--- | :--- |
| [archives-and-vfs.md](archives-and-vfs.md) | Archive containers, storage mounting & zero-repack modding | `BGFA 1.05` (`.ast`), `FNV-1a` 64-bit hashes, `storages.ast`, `QKLSTORAGELIST.XML`, `StorageList.xml`, ReXGlue `game_vfs_overlay` |
| [vehicles-and-liveries.md](vehicles-and-liveries.md) | Drivers, rosters, paint schemes, car geometry, damage & physics | `.veh`, `.alt`, `vehicles.ast`, `paint.ast` (`SPRINT`/`NATIONWIDE`/`CRAFTSMAN`/`MAPNUMBERS.AST`), `PAINT_COL.XPR`, `damage.ini`, `.dmg`, `blendmap.txt`, `.hdv`, `.pm`, `.tbc`, `.svm` |
| [textures-and-materials.md](textures-and-materials.md) | 2D/3D/cubemap textures, Xbox 360 tiling, shaders & lighting presets | `XPR2` (`TX2D`/`TXCM`/`TX3D`), `XGAddress2DTiledOffset`, `DXT1/3/5`, `DXN/BC5`, `A8R8G8B8`, `A4R4G4B4`, `A1R5G5B5`, `L8`, `.dds`, `.png`, JPEG, `shaders.ast` (`FX9`), `.fx`/`.fxh`, `.pus`/`.push`, `.sha` |
| [models-and-animations.md](models-and-animations.md) | 3D car/track/prop meshes, scene graphs, skeletal animations & particles | `.rsf` (`OFNI`, `NBOJ`, `MOEG` v1/v2, `TMFV`, `MRTS`, `XDNI`, `HSEM`, `RLCV`, `TXET`, `RDHS`, `LTAM`, `FRGS`), `.anm`, `.lnx` |
| [tracks-and-environments.md](tracks-and-environments.md) | Tracks, race events, AI waypoints, collision, cameras & time-of-day | `.edb`, track `.rsf` + `RLCV`, `.aiw`, `.hat`, `.vol` (`0xB8EF44FE`), `.lin`, `.cam`, `.cin`, `.gal`, `.ble`, `.ott`, event `.AST`s, binary `*PITBOXCOLOR.TXT`/`*INSTCOLOR.TXT`, `.tmx` |
| [audio-and-video.md](audio-and-video.md) | Music, UI SFX, engine RPM loops, spotter/commentary & FMVs | `rbas` (`sabr`), `EAAC` (`SNR`/`SNS` v0: `PCM16BE`, `XMA2`, `EALayer3 v1`), `sfx_*`, `commentary_*`, `EVENTS_CSI` (`MOIR`), `EVENTS_EVT`, `music_def.xml`, `sound_def_common.xml`, `.vp6` (`SCHl`), `.wmv` |
| [ui-hud-and-localization.md](ui-hud-and-localization.md) | Frontend EA Apt menus, in-game HUD, garage views, fonts & strings | `qkl_interface.ast` Apt bundles (`Apt constant file`, `Apt Data:1:7:4`, `Apt Geometry`), `.ovl`, `.scr`, `fegarage.feb`, `.ttf`, `font_extents`, `LOCH`/`LOCI`/`LOCL` `.loc`, pipe `.loc` |
| [configs-and-progression.md](configs-and-progression.md) | Series rules, Career/Season schedules, sponsors, badges & profiles | `.srs`, `.gdb`, `.ini` (`REPUTATIONCONFIG.INI`, `badgeCriteria.ini`), `setupLODManager.xml`, `PLACEHOLDER.PLR`, `PLACEHOLDER.CTL` |

See also: [Content Manager & Native Converter Master Plan](../content-manager-plan.md).

---

## Top-Level Archive Map (`5.39 GB` Total Retail Dump)

| Top-Level `.ast` | Size | Depth-0 Entries | Depth-1 `.ast` | Depth-2 `.ast` | Primary In-Game Subsystem |
| :--- | ---: | ---: | ---: | ---: | :--- |
| `storages.ast` | `732 B` | `2` | `0` | `0` | Storage mount & priority manifests (`QKLSTORAGELIST.XML`, `QUICKLOADBOOTSTORAGELIST.XML`) |
| `qkl_interface.ast` | `11.3 MB` | `352` | `0` (`352` hash-only Apt bundles) | `0` | Frontend EA `Apt` screens, button icons, vector geometry, fonts |
| `qkl_boot.ast` | `185.6 MB` | `4,286` | `8` | `0` | Boot UI, `vehicles.ast`, `shaders.ast`, `swappables.ast`, `garage.AST`, `sfx_ui/preload/swap.ast`, `commentary_preload.ast`, `.edb`, `.srs`, `.tbc`, `.loc` |
| `qkl_misc.ast` | `386.2 MB` | `4,474` | `0` | `0` | Base track `.rsf`s (`Daytona.rsf`, etc.), `TXCM`/`TX3D` LUTs, `.ttf`, `.fx`/`.fxh`, `Career_*.gdb`, XML audio/storage manifests, `.wmv` |
| `qkl_fe2ig.ast` | `2.35 GB` | `1,503` | `96` (`89` track/event + `7` shared) | `18` (`5` in `paint.ast`, `13` in `pitmanager.ast`) | Race tracks & event `.AST`s, `paint.ast` liveries, `commoninstances.AST`, `pitmanager.ast`, `overlays.ast`, `particles.ast`, `.hdv`/`.pm`/`.svm`, `sfx_stream.ast`, `commentary_stream.ast` |
| `qkl_stream.ast` | `2.46 GB` | `165` | `0` | `0` | Uncompressed `16`-byte-aligned `.vp6` (`SCHl`) FMV video streams |

---

## In-Game Cross-Subsystem Asset Flow

```mermaid
flowchart LR
    Storages["storages.ast\n(QKLSTORAGELIST.XML)"] --> VFS["Tiburon Priority VFS\n(Priority 5..51, Mods = 99)"]
    VFS --> Boot["qkl_boot.ast\n(vehicles.ast, .edb, .srs, .tbc, shaders.ast)"]
    VFS --> Misc["qkl_misc.ast\n(Track .rsf, .gdb, XML, .ttf, LUTs)"]
    VFS --> FE2IG["qkl_fe2ig.ast\n(Event .AST, paint.ast, .hdv/.pm/.svm, streams)"]
    VFS --> UI["qkl_interface.ast\n(352 EA Apt Bundles)"]
    VFS --> FMV["qkl_stream.ast\n(165 .vp6 FMVs)"]

    Boot -->|"Series + Event"| Race["Race Session Loader"]
    Misc -->|"Track Mesh + Lighting"| Race
    FE2IG -->|"Liveries + Physics + AIW/HAT/VOL + Audio"| Race
    UI -->|"Frontend Menus"| Race
```

---

## Complete Asset Census Summary (`47,543` Entries Across All Depths)

| Category | Extensions / Magic | Total Entries | Endianness | Primary Converter Target |
| :--- | :--- | ---: | :--- | :--- |
| **Textures** | `.xpr` (`23,423`), Apt `<noext>` `XPR2` (`1,603`), `.dds` (`674`), `.png` (`4`), `.bin` JPEG (`1`) | `25,705` | `XPR2` BE / `.dds` LE | `PNG` / `DDS` / `TGA` ↔ `XPR2` |
| **3D Models & Anim** | `.rsf` (`3,939`), `.anm` (`2,657`), `.lnx` (`58`), `.ble` (`35`), `.dmg` (`3`) | `6,692` | `.rsf`/`.anm` LE; `.lnx`/`.ble` XML | `GLB` / `OBJ` ↔ `.rsf`; JSON/XML editors |
| **UI & EA Apt** | Apt Geometry (`~1,776`), Apt Const (`523`), Apt Data (`523`), `.ovl` (`326`), `.scr` (`240`), `fegarage.feb` (`1`) | `3,389` | Apt/`feb` BE; `.ovl`/`.scr` text | JSON / PNG / Layout editors |
| **Audio & Video** | `rbas` (`1,260`), EAAC `HDR`/`STH` (`510`), `SNS`/`DAT` streams (`340`), `.vp6` (`165`), `.wmv` (`2`) | `2,277` | `rbas` LE / `EAAC` BE / `SCHl` mixed | `WAV`/`MP3`/`OGG`/`FLAC` → `rbas`/EAAC; `MP4` → `.vp6` |
| **Tracks & Spatial** | `.cam` (`92`), `.vol` (`91`), `.cin` (`89`), `.gal` (`88`), `.aiw` (`88`), `.hat` (`87`), `.lin` (`6`), `.tmx` (`1`) | `542` | `.vol`/`.hat`/`.lin`/`.tmx` BE; others text | Track JSON / AIW / Camera editors |
| **Data, Roster & Physics** | `.txt` (`204`, mixed text/BE binary), `.gdb` (`195`), `.svm` (`183`), `.edb` (`172`), `.alt` (`158`), `.veh` (`154`), `.ott` (`112`), `.ini` (`99`), `.xml` (`25`), `.loc` (`5`), `.tbc` (`4`), `.srs` (`3`), `.hdv` (`3`), `.pm` (`3`), `.plr` (`1`), `.ctl` (`1`) | `1,322` | `cp1252` text (`LOCH` LE; `*COLOR.TXT` BE) | `CSV` / `JSON` ↔ `.veh`/`.edb`/`.hdv`/`.loc` |
| **Shaders & Fonts** | Compiled `FX9` (`150`), `.sha` (`20`), `.ttf` (`19`), `.fx`/`.fxh` (`8`), `.pus`/`.push` (`7`) | `204` | `FX9`/`.ttf` BE; others text | Direct text / `.ttf` swap |
| **Nested Containers** | `.ast` (`122`), nested hash-only `BGFA1.05` (`527`) | `649` | Little-Endian | Automatic via VFS overlay / delta `.ast` |

---

## Modding Override Matrix (Zero-Repack Strategy)

Because `qkl_fe2ig.ast` (`2.35 GB`) and `qkl_stream.ast` (`2.46 GB`) are multi-gigabyte archives, the modding architecture avoids repacking top-level retail archives altogether by combining **ReXGlue `title.game_vfs_overlay`** with **NASCAR 09's native priority storage list (`QKLSTORAGELIST.XML`)**:

| Mod Target | Retail Location | Priority | Clean Override Method (No 2 GB Repack) |
| :--- | :--- | :---: | :--- |
| **Car Liveries & Numbers** | `paint.ast -> SPRINT/NATIONWIDE/CRAFTSMAN/MAPNUMBERS.AST` | `51` | Put individual `.XPR` entries inside a `priority="99"` delta `.ast` in `game_vfs_overlay` |
| **Car Physics & Setups** | `qkl_fe2ig.ast` (`.hdv`, `.pm`, `.svm`, `damage.ini`, `.dmg`) | `10` | `priority="99"` delta `.ast` or `type="loosefile"` mount |
| **Track Models, AIW, Lighting, LUTs** | `qkl_misc.ast` (`5`) & `qkl_fe2ig.ast` (`10`) | `5`–`10` | `priority="99"` delta `.ast` |
| **Music & Streamed SFX/Commentary** | `sfx_swap.ast` (`51`), `sfx_stream.ast` (`20`), `commentary_stream.ast` (`20`) | `20`–`51` | `priority="99"` delta `.ast` (`align_shift = 16` for streams, `flags = 0x10` uncompressed) |
| **UI SFX & Menus (`sfx_ui`, `qkl_interface`)** | `sfx_ui.ast` (`6`), `qkl_interface.ast` (`5`) | `5`–`6` | `priority="99"` delta `.ast` (preserving Apt bundle hash keys) |
| **FMV Videos (`.vp6`)** | `qkl_stream.ast` | `20` | `priority="99"` delta `.ast` (`align_shift = 4`, uncompressed `flags = 0x10`) |
| **Roster (`.veh`/`.alt`), Event `.AST`s, `overlays.ast`** | Depth-1 archives opened by archive name (`vehicles.ast` `130 KB`, `overlays.ast` `840 KB`, `daytona500.AST` `~20 MB`) | `10` | Place rebuilt small sub-archive inside `priority="99"` delta `.ast` (overrides the parent `qkl_boot.ast`/`qkl_fe2ig.ast` entry without touching the parent!) |
| **Strings (`.loc`), Events (`.edb`), Series (`.srs`), Tires (`.tbc`)** | `qkl_boot.ast` (`10`), `qkl_misc.ast` (`5`) | `5`–`10` | `priority="99"` delta `.ast` |
