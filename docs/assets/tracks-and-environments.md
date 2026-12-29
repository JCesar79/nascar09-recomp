# Tracks, Events, AI Waypoints & Environments

This guide documents every asset that defines a race venue and event in **NASCAR 09 (Xbox 360)**: event databases (`.edb`), per-event archives (`*.AST`), track `.RSF` geometry + vertex lighting (`RLCV`), AI waypoints (`.aiw`), terrain collision (`.hat`), spatial BVH volumes (`.vol`), racing-line splines (`.lin`), cameras and cinematics (`.cam`, `.cin`), auto-load setups (`.gal`), lighting timelines (`.ble`), Own The Track records (`.ott`), binary color tables (`*PITBOXCOLOR.TXT`, `*INSTCOLOR.TXT`), and the `.tmx` engine container.

---

## 1. Track & Event Architecture Overview

In NASCAR 09, a **venue** (physical track geometry, terrain collision, base lighting, and AIW) is separated from an **event** (specific race weekend, time-of-day, lap count, signage, sponsors, and series rules):

```mermaid
flowchart TD
    EDB["<Event>.EDB (qkl_boot.ast)\nTrackID, TrackTypeID, EventID, RaceLaps, SceneFile"]
    EventAST["<event>.AST (qkl_fe2ig.ast)\nEvent signage .XPR, props .RSF, .BLE, .SHA, .AIW/.CAM/.CIN/.GAL"]
    TrackRSF["<Venue>.rsf (qkl_misc.ast / event AST)\n3D track mesh + RLCV baked lighting"]
    Spatial["Spatial & Physics Data\n.AIW (waypoints/grid), .HAT (height collision), .VOL (BVH), .LIN (splines)"]
    Env["Environment & Look\n.BLE (sun/sky keyframes), .SHA (asphalt preset), TXCM (cubemap), TX3D (LUT)"]
    CamSetup["Presentation & Defaults\n.CAM (TV/blimp), .CIN (cinematics), .GAL (auto .svm setups), *PITBOXCOLOR.TXT"]

    EDB --> EventAST
    EDB --> TrackRSF
    EventAST --> Spatial
    EventAST --> Env
    EventAST --> CamSetup
```

---

## 2. Complete Venue & Event Table (`25` Venues, `86` `.EDB` Events)

Verified directly across all `86` `.EDB` files in `qkl_boot.ast` (`37` Sprint Cup, `29` Nationwide, `20` Craftsman Truck) and `89` track/event `.AST` archives in `qkl_fe2ig.ast`:

### `TrackTypeID` Enumeration
| `TrackTypeID` | Type | In-Game AI / Physics Role |
| :---: | :--- | :--- |
| `0` | **Speedway** | Standard 1–2.5 mile ovals (intermediate, cookie-cutter, flat ovals) |
| `1` | **SuperSpeedway** | Restrictor-plate pack tracks (Daytona, Talladega) |
| `2` | **ShortTrack** | Sub-1 mile ovals (Bristol, Martinsville, Richmond, IRP) |
| `3` | **RoadCourse** | Left-and-right circuits (Infineon, Watkins Glen, Chicago Fantasy) |

### All `25` Retail Track Venues
| `TrackID` | `TrackTypeID` | Type | Venue / `SceneFile` | Retail `.EDB` Events |
| :---: | :---: | :--- | :--- | :--- |
| `1` | `0` | Speedway | Atlanta Motor Speedway | Sprint (`2`), Nationwide (`1`), Craftsman (`2`) |
| `2` | `2` | ShortTrack | Bristol Motor Speedway | Sprint (`2`), Nationwide (`2`), Craftsman (`1`) |
| `3` | `0` | Speedway | Auto Club Speedway (California) | Sprint (`2`), Nationwide (`2`), Craftsman (`1`) |
| `4` | `0` | Speedway | Chicagoland Speedway | Sprint (`1`), Nationwide (`1`) |
| `5` | `0` | Speedway | Darlington Raceway | Sprint (`1`), Nationwide (`1`) |
| `6` | `1` | SuperSpeedway | Daytona International Speedway | Sprint (`3` incl. All-Star/Shootout), Nationwide (`2`), Craftsman (`1`) |
| `7` | `0` | Speedway | Dover International Speedway | Sprint (`2`), Nationwide (`2`), Craftsman (`1`) |
| `8` | `0` | Speedway | Homestead-Miami Speedway | Sprint (`1`), Nationwide (`1`), Craftsman (`1`) |
| `9` | `0` | Speedway | Indianapolis Motor Speedway | Sprint (`1`) |
| `10` | `3` | RoadCourse | Infineon Raceway (Sonoma) | Sprint (`1`) |
| `11` | `0` | Speedway | Kansas Speedway | Sprint (`1`), Nationwide (`1`), Craftsman (`1`) |
| `12` | `0` | Speedway | Las Vegas Motor Speedway | Sprint (`1`), Nationwide (`1`), Craftsman (`1`) |
| `13` | `0` | Speedway | Lowe's Motor Speedway (Charlotte) | Sprint (`3` incl. All-Star), Nationwide (`2`), Craftsman (`1`) |
| `14` | `2` | ShortTrack | Martinsville Speedway | Sprint (`2`), Craftsman (`2`) |
| `15` | `0` | Speedway | Michigan International Speedway | Sprint (`2`), Nationwide (`1`), Craftsman (`1`) |
| `16` | `0` | Speedway | New Hampshire Motor Speedway | Sprint (`2`), Nationwide (`1`), Craftsman (`1`) |
| `17` | `0` | Speedway | Phoenix International Raceway | Sprint (`2`), Nationwide (`2`), Craftsman (`1`) |
| `18` | `0` | Speedway | Pocono Raceway | Sprint (`2`) |
| `19` | `2` | ShortTrack | Richmond International Raceway | Sprint (`2`), Nationwide (`2`) |
| `20` | `1` | SuperSpeedway | Talladega Superspeedway | Sprint (`2`), Nationwide (`1`), Craftsman (`1`) |
| `21` | `0` | Speedway | Texas Motor Speedway | Sprint (`2`), Nationwide (`2`), Craftsman (`2`) |
| `22` | `3` | RoadCourse | Watkins Glen International | Sprint (`1`), Nationwide (`1`) |
| `24` | `2` | ShortTrack | O'Reilly Raceway Park (IRP) | Nationwide (`1`), Craftsman (`1`) |
| `25` | `0` | Speedway | The Milwaukee Mile | Nationwide (`1`), Craftsman (`1`) |
| `26` | `3` | RoadCourse | Chicago Fantasy Road Course | Nationwide (`1`) |

> [!NOTE]
> `TrackID = 23` is absent in the retail Xbox 360 `.EDB` set (`25` active venues spanning IDs `1..22` and `24..26`).

---

## 3. Event Database (`.edb`) & Event Archives (`*.AST`)

### `.edb` Files (`172` total: `86` in `qkl_boot.ast` + copies inside event `.AST`s)
Plain-text (`cp1252`) ISI/rFactor event definition:
- **Core keys:** `Filter Properties`, `EventName`, `VenueName`, `TrackName`, `TrackID`, `TrackTypeID`, `EventID`, `SceneFile`, `RaceLaps`, `QualifyLaps`, `PitWindow`, `TrackLength`, `TimeOfDay`, `Weather`.
- **Series filtering:** `Filter Properties` matches `.veh` `Classes=` tokens so Sprint Cup, Nationwide, and Craftsman Truck events automatically populate the right field.

### Per-Event Nested `.AST` Archives (`89` in `qkl_fe2ig.ast`)
Example: **`daytona500.AST`** (`341` entries):
- Event copy of `DAYTONA500.EDB`
- Event-specific billboard, infield, wall, and sponsor signage `.XPR` textures (`TX2D`)
- Event prop `.RSF`s (`CAMPER_TWCS.RSF`, `SAFETY_TRUCK.RSF`, haulers, grandstands, flaggers)
- Track spatial & lighting overrides (`.AIW`, `.HAT`, `.VOL`, `.CAM`, `.CIN`, `.GAL`, `.BLE`, `.SHA`, `*PITBOXCOLOR.TXT`, `*INSTCOLOR.TXT`).

**Modding advantage:** Because each event `.AST` is a self-contained depth-1 archive (`~15–35 MB`), replacing track signage, sponsors, or event rules only requires rebuilding that single small `.AST` (or overriding its individual entries in a `priority="99"` delta `.ast`) — never repacking the `2.35 GB` `qkl_fe2ig.ast`.

---

## 4. Track Geometry (`.rsf`) & Baked Vertex Colors (`RLCV`)

Base track meshes (e.g., `qkl_misc.ast :: Daytona.rsf`, `7,515,504` bytes uncompressed) use the exact same Little-Endian `RSF\0` chunk layout documented in [models-and-animations.md](models-and-animations.md):
- `Daytona.rsf` contains `365` `MRTS` vertex streams, `365` `XDNI` index streams, `365` `HSEM` primitives, `194` `LTAM` materials (`Track_asphault_MAT`, `Track_asphaultLight_MAT`, `TrackApron_MAT`, `TrackPit2_MAT`, etc.), and `365` `SGNodeRenderable` scene-graph nodes.
- Track `.RSF`s frequently include **`RLCV`** (`VCLR`) chunks supplying per-vertex baked ambient occlusion / track grime / night-light illumination. Any track geometry converter must preserve or re-bake `RLCV` vertex colors when replacing track meshes.

---

## 5. AI Waypoints, Grids & Corridors (`.aiw`)

- **Count:** `88` files (`qkl_misc.ast` + event `.AST`s, e.g., `Daytona.AIW`, `881,451` B).
- **Format:** Plain-text (`cp1252`) ISI/rFactor waypoint file.
- **Key Sections:**
  - `[Features]`: `pitlanes`, `startinggrid=48`, `pitspots=44`, `garagespots`, `auxspots`.
  - `[GRID]`: `GridIndex`, `Pos=(x,y,z)`, `Ori=(rx,ry,rz)` — starting grid coordinates (also read by the recomp's AI hooks for race-start positioning).
  - `[PITS]`, `[TELEPORT]`, `[AUX]`: Pit stall locations, pit entry/exit branches, pace car spot.
  - `[Waypoint]` / `wp_pos`, `wp_perp`, `wp_normal`, `wp_width=(left_road, right_road, far_left_wall, far_right_wall)`, `wp_dwidth`, `wp_pathinfo`, `wp_score`, `wp_branchID`, `wp_bitfields`, `wp_galpha`: Defines the centerline, fastest racing line, left/right alternative paths, lateral track widths, apron boundaries, and banking normals.
- **Modding Uses:** Fixing AI cornering speeds/grooves, tuning pit-road merge points, repositioning pace car or grid spots, or authoring custom track layouts.

---

## 6. Binary Spatial & Collision Formats (`.hat`, `.vol`, `.lin`)

All three binary track spatial formats are **Big-Endian** (Xbox 360 native):

### `.hat` — Height / Terrain Collision Grid (`87` files)
Example: `MICHIGAN.HAT` (`383,923` B). ISI/rFactor binary height-acceleration table used by wheel-to-ground raycasting and surface-material queries (asphalt vs. apron vs. grass vs. wall):
- `0x00..0x2D` (`46` B): ASCII signature `"Ver 0.07 This file is automatically generated\x00"`
- `0x2E..`: Big-Endian header (grid bounding box floats, cell size, `u32 BE` vertex count and triangle count)
- Payload: Big-Endian `float3` XYZ collision vertices, triangle index/material records, and spatial cell lookup lists.

### `.vol` — Spatial / Collision BVH (`91` files)
Example: `DAYTONA_X360.VOL` (`508,480` B), `MICHIGAN_X360.VOL` (`304,224` B):
| Offset | Size | Type | Value / Meaning |
| :--- | :---: | :--- | :--- |
| `0x00` | 4 | `u32 BE` | Magic `0xB8EF44FE` |
| `0x04` | 4 | `u32 BE` | `version = 1` |
| `0x08` | 4 | `u32 BE` | `total_size` (file length) |
| `0x0C` | 4 | `u32 BE` | `header_size = 0x10` |
| `0x10` | 4 | `u32 BE` | `section_count` (`13`) |
| `0x14..` | `section_count * 4` | `u32 BE[]` | Section offsets (`0x50, 0x120, 0x180, ...`) into BVH nodes & wall/track collision primitives |

### `.lin` — Racing-Line Splines (`6` files)
Example: `DAYTONA.LIN` (`18,196` B):
| Offset | Size | Type | Value / Meaning |
| :--- | :---: | :--- | :--- |
| `0x00` | 4 | `u32 BE` | `section_count = 10` |
| `0x04` | 4 | `u32 BE` | `version / stride = 8` |
| `0x08..0x2F` | 40 | `u32 BE[10]` | Section offsets (`0x30, 0xEE0, 0x1D90, ...`) |
| `0x30..` | var | BE structs | Per-section `u32 BE` point count/metadata + Big-Endian `float3` XYZ spline coordinates |

---

## 7. Lighting, Shaders, Cubemaps & LUTs (`.ble`, `.sha`, `TXCM`, `TX3D`)

- **`.ble` Lighting Timelines (`35` files in `qkl_fe2ig.ast`, e.g., `Daytona_Day.ble`, `Daytona_Night.ble`):**
  XML `<root><KeyFrame time="0.000"><Vector3 name="SunDirColor" value="..."/>...</KeyFrame></root>` controlling sun direction/color, sky dome gradients, fill/bounce lights, fog, and dynamic day-to-dusk transitions over race progress.
- **`.sha` Asphalt & Time-of-Day Shader Presets (`20` files in `qkl_fe2ig.ast`, e.g., `SH_ASPHALT_CLEAR_DUSK_01.sha`):**
  Plain-text parameter blocks selecting specular intensity, wet/rubbered track reflection curves, and shader constants per weather/time-of-day state.
- **`TXCM` Cubemaps (`78` files) & `TX3D` 3D Color-Grading LUTs (`59` files, e.g., `LUT_ATLANTA.xpr`):**
  See [textures-and-materials.md](textures-and-materials.md) for the exact `XPR2` `TXCM` (`6` faces, `128x128 DXT5`) and `TX3D` (`32x32x32 A8R8G8B8`) layouts. Replacing a track's `.ble` + `TXCM` + `TX3D` LUT enables full custom time-of-day / weather / visual-grading mods (e.g., sunset, overcast, broadcast color grading).

---

## 8. Cameras, Cinematics, Auto-Load Setups & Pit Colors

| Format | Count | Encoding | Purpose & Key Structure |
| :--- | :---: | :--- | :--- |
| **`.cam`** | `92` | `cp1252` text | Trackside TV, blimp, pit-road, and vehicle cameras (`Position`, `Orientation` in radians, `FOV` in degrees, `ActivationLocation`, `TrackingRate`). |
| **`.cin`** | `89` | `cp1252` text | `// Cinematic Script File`: named race states (`YellowFlag`, `RaceWeekendPrePractice`, `PreRaceIntro`) containing `CinematicEvent { Type=CAMERA_SELECT\|CAMERA_SET_LAST, Time=..., Camera=... }`. |
| **`.gal`** | `88` | `cp1252` text | `AutoLoadEntry { Track="...", Classes="AND: ...", Session=8, FileAi="...", FilePlayerDefault="...", FilePlayerAdvance="..." }` binding each track + series to its default `.svm` setups. |
| **`.ott`** | `112` (`25` in `qkl_boot.ast`) | `cp1252` text | Own The Track leaderboard records (`OwnTheTrackRecord { Persona, TrackID, BestLapTimeInSeconds, ... }`). |
| **`*PITBOXCOLOR.TXT`, `*INSTCOLOR.TXT`** | subset of `.txt` | **Binary Big-Endian** | Despite the `.txt` extension, these are **binary color arrays**: `u32 BE count` (e.g., `44` pit spots in `MICHIGANPITBOXCOLOR.TXT`, `180` B) followed by `count` `u32 BE` `ARGB`/`RGBA` colors (`0xFFFFFFFF`). Never open with a text editor! |
| **`nascar_001-engine.tmx`** | `1` (`qkl_misc.ast`, `1,063,300` B) | **Binary Big-Endian** | Engine/track parameter container with 12-byte GUID/magic `10114A3986ED4C4AB9E01724`, `"0001"` version tag, and `u32 BE` section offset table (`0x60, 0xA0, 0x108, ...`). |

---

## 9. Modding Recipes & Content Manager Targets

1. **Custom Race Calendar / Laps / Rules:** Edit `.edb` (`RaceLaps`, `QualifyLaps`, `PitWindow`, `EventName`) via CSV/JSON converter in the Content Manager and deploy via `priority="99"` delta `.ast`.
2. **Track Sponsorship & Signage Overhaul:** Extract/replace `.XPR` signage inside `<event>.AST` using PNG/DDS → mipmapped `XPR2`, keeping the parent `qkl_fe2ig.ast` untouched.
3. **Time-of-Day / Lighting Mod:** Edit `.ble` keyframes + `.sha` + `TX3D` LUT + `TXCM` skybox cubemap.
4. **AI Racing Line / Pit Road Tuning:** Edit `.aiw` waypoints, corridors, and `[GRID]` entries via a visual 2D top-down AIW spline/corridor viewer in the Content Manager.
5. **Broadcast TV Camera Pack:** Edit `.cam` and `.cin` camera definitions with live FOV/position validation.
