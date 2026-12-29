# Vehicles, Roster, Liveries, Damage & Physics

This guide maps every asset that makes up a drivable or AI car in NASCAR 09—from its roster entry and AI skill ratings to its paint scheme, 3D exterior/interior geometry, crash deformation rig, and ISI gMotor2 vehicle physics.

---

## 1. Series & Roster Layout (`qkl_boot.ast -> vehicles.ast`)

`vehicles.ast` (`130 KB`, `312` entries) stores every stock driver/car definition across all three NASCAR national series:

| Series | Folder Prefix | `.VEH` Count | Physics `.HDV` | Paint Archive (`paint.ast`) | Series Rules |
| :--- | :--- | :---: | :--- | :--- | :--- |
| **Sprint Cup (COT)** | `SPRINT\<MAKE>\<NUM>\` | `63` | `Sprint.hdv` | `SPRINT.AST` (`210` entries) | `SPRINT.SRS` |
| **Nationwide Series** | `NATIONWIDE\<MAKE>\<NUM>\` | `50` | `Nationwide.hdv` | `NATIONWIDE.AST` (`156` entries) | `NATIONWIDE.SRS` |
| **Craftsman Truck Series** | `CRAFTSMAN\<MAKE>\<NUM>\` | `41` | `Craftsman.hdv` | `CRAFTSMAN.AST` (`126` entries) | `CRAFTSMAN.SRS` |
| **Total** | | **`154`** `.veh` + **`158`** `.alt` | `3` `.hdv` | `492` livery/number/team `.XPR`s + `153` `MAPNUMBERS.AST` | `3` `.srs` |

Manufacturers (`<MAKE>`): `CHEVY`, `FORD`, `DODGE`, `TOYOTA` (where applicable per series).

---

## 2. `.VEH` Driver & Vehicle Definition Schema

Plain-text `cp1252` key-value file with `//` comments (e.g., `NATIONWIDE\FORD\124\124.VEH`).

### 2.1 Asset & Camera Bindings
| Key | Example | In-Game Role |
| :--- | :--- | :--- |
| `HDVehicle` | `Nationwide.hdv` | Vehicle physics file in `qkl_fe2ig.ast` |
| `PitBoxGraphics` | `pit_box_low.rsf` | Pit-box 3D model |
| `MapNumberGraphic` | `124_NATIONAL_mapnumber` | Track-map car number sprite in `paint.ast -> MAPNUMBERS.AST` (`*_COT_MAPNUMBER.XPR`, `*_NATIONAL_MAPNUMBER.XPR`, `*_CRAFTSMAN_MAPNUMBER.XPR`) |
| `HeadPhysics` | `headphysics.ini` | Cockpit head bounce/G-force parameters |
| `Eyepoint` | `(0.000, 0.000, 0.000)` | Per-car cockpit camera offset |
| `CameraTarget` | `(0.000, 0.550, 0.350)` | Chase / TV / trackside look-at pivot |
| `MirrorPos` | `(0.000, 1.100, 2.300)` | Virtual rear-view mirror camera origin |
| `SteeringWheelAxis` | `(0.0, 0.5, 1.0)` | Cockpit steering wheel rotation axis |

### 2.2 Identity & Visual Fields
| Key | Example | Notes |
| :--- | :--- | :--- |
| `Number` | `24` / `124` | Displayed car number and livery lookup stem |
| `Driver` | `"Jeff, Gordon"` | `"First, Last"` format used in standings, ticker, and commentary hooks |
| `Team` | `"Hendrick Motorsports"` | Team string (also used by AI teammate matching in `sub_821E2A30` at `car+0x1524`) |
| `Chassis` | `""` | Optional chassis tag |
| `Classes` | `"NASCAR, Sprint, Chevy"` | Filter tags queried by `.SRS` and `Career_*.gdb` (`Filter Properties`) |
| `Color` | `(214,198,156)` | Primary RGB UI/pit-crew/hud accent color |

### 2.3 Driver AI Skill & Personality Ratings (`0..100` → normalized `0.0..1.0` in `AiController`)

Every rating in `.VEH` maps directly to a verified `f32` field on `AiController` (see [AI Overhaul](../ai-overhaul.md)):

| `.VEH` Key | `AiController` Offset | In-Game Behavior (Retail + AI Overhaul) |
| :--- | :---: | :--- |
| `SpeedShortTrack` | `+0x24` | Speed rating when `TrackType == 2` (Short Track) |
| `SpeedSuperSpeedway` | `+0x28` | Speed rating when `TrackType == 1` (Daytona, Talladega) |
| `SpeedSpeedway` | `+0x2C` | Speed rating when `TrackType == 0` (1.0–2.5 mi Speedways) |
| `SpeedRoadCourse` | `+0x30` | Speed rating when `TrackType == 3` (Watkins Glen, Infineon, Chicago Fantasy) |
| `SpeedQualify` | *(qualifying)* | Qualifying pace multiplier |
| `Aggression` | `+0x20` | Side-by-side `OP_BATTLE` roll weight & bump-and-run threshold (`> 0.80`) |
| `Fitness` | `+0x40` | Late-race (`> 50%` laps) composure retention and battle stamina |
| `Intimidation` | `+0x44` | Pressures ahead car's composure (`+0xE4`) and feeds late-race drive |
| `Status` | `+0x48` | High-status courtesy requests and late-race drive |
| `Courtesy` | `+0x4C` | Scales multi-groove separation (`24..34 m`), high-lane yielding, and gates bump-and-run (`< 0.55`) |
| `Reputation` | `+0x5C` | Draft partner attraction bias and yielding pressure |
| `ChaseRating` | `+0x60` | Season Mode *The Chase* automatic qualification weighting (not used for in-race physics) |
| `Consistency` | *(variance)* | Per-lap pace variance |
| `CompletedLaps%` | *(sim reliability)* | Mechanical/DNF simulation reliability |

---

## 3. Alternate Paint Schemes (`.ALT`) & Livery Textures (`paint.ast`)

### 3.1 `.ALT` Files (`158` in `vehicles.ast`)
Every paint scheme variant sits in `<SERIES>\<MAKE>\<NUM>\<NUM>-<IDX>\<IDX>.ALT` (e.g., `SPRINT\CHEVY\5\5-02\02.ALT`, usually `< 64 B`, stored uncompressed):
```ini
Color=(14,90,178)
SecColor=(214,38,44)
Sponsor=""
```

### 3.2 Livery Texture Naming (`qkl_fe2ig.ast -> paint.ast -> <SERIES>.AST`)
Each car slot resolves up to four texture types inside `paint.ast` and `swappables.ast`:

| Asset Pattern | Archive | Typical Size & Codec | In-Game Role |
| :--- | :--- | :--- | :--- |
| `<SERIES>\<MAKE>\<NUM>\<NUM>-<IDX>\PAINT_COL.XPR` | `paint.ast -> <SERIES>.AST` | `1024×1024` `DXT1` (`0x12`) or `DXT3` (`0x13`), `9` mips (`720,896 B`) | Main car body livery UV map |
| `<SERIES>\<MAKE>\<NUM>\<NUM>-<IDX>\TEAMOBJECTS.XPR` | `paint.ast -> <SERIES>.AST` | `TX2D` `DXT1`/`DXT3` | Pit crew suits, pit box signage, war wagon branding |
| `<SERIES>\<MAKE>\<NUM>\<NUM>_NUMBERSMALL.XPR` | `paint.ast -> <SERIES>.AST` | `TX2D` `DXT3`/`DXT5` | Small HUD/scoring pylon car number |
| `<NUM>_<SERIES>_MAPNUMBER.XPR` | `paint.ast -> MAPNUMBERS.AST` | `TX2D` `DXT3` | Track-map car number icon |
| `<NUM>_driverphoto.dds` / `<NUM>-0_NumberBig.xpr` | `qkl_boot.ast -> swappables.ast` (`277` `.dds` + `167` `.xpr`) | Standard LE `.dds` / `XPR2` | Driver select portrait & big UI number |

### 3.3 Paint Booth Custom Car Baking
Custom player cars created in Paint Booth bake via `CustomCarBakeObj` (15-pass SCRAPE composite → CPU untile → `DxtEncoder` → `DXT1` livery saved into the user's save folder). In the recompilation, `src/gpu/graphics_hooks.cpp` dynamically suspends the targeted HDR readback filter during the bake so custom cars render cleanly in Paint Booth, Garage, and on track.

---

## 4. Car 3D Meshes, Damage Rig & Animations

### 4.1 Exterior & Interior Car Models (`.RSF`)
- Located per series & manufacturer (e.g., `sprint/chevy/chevy_exterior.rsf` `699,056 B`, `161` `MRTS` vertex streams across `4` LODs: `LOD_12000`, `LOD_4000`, etc., `39` `LTAM` materials, `37` `SGNodeJoint` bones, `1` `SGNodeLattice`).
- Uses `4f16` (float16) positions, `3s10n` (`DEC3N`) normals/binormals, `4f16` UVs, and `4u8`/`4u8n` joint skinning weights.
- Car shaders referenced in `RDHS`: `car_paint.fx`, `car_glass.fx`, `car_interior.fx`, `car_alpha.fx`, `car_tire.fx`.
- See [models-and-animations.md](models-and-animations.md) for the complete `.RSF` binary layout.

### 4.2 Damage System (`qkl_fe2ig.ast -> <series>\damage*`)
NASCAR 09 uses a **three-file hybrid deformation pipeline**:
1. **`<series>\damage.ini`** (plain text `cp1252`):
   - `[PHYSICAL]`: `RadiusAdd`, `RadiusMult`, `RadiusMax`, `Engine` seizure threshold, `AeroDiv`/`AeroMin`/`VertMult`, `RadiatorCoverInstance`, and detachable `Part<N>Detach`/`Pos`/`MassInertia`/`CollParams`.
   - `[VERTEX]`: `DefaultLimit` (`1.00 m`), `RestrictionLimit` (`0.10 m`), cockpit `RestrictionSphere=(x,y,z,r)`, and protective `ForceFieldSphere=(x,y,z,r)` around driver legs, radiator, and all 4 wheels.
2. **`<series>\damage\damagemap.dmg`** (plain text `[DAMAGEANIM]` blocks):
   - Maps collision `Direction` (`FRONT_CENTER`, etc.), `MinMag`, `MaxMag`, and `Start` to keyframed `.anm` clips (e.g., `FRONT_1.anm`) and per-joint activation flags (`frontleftarch_rip_joint=1`, `frontleftarch_bend_joint=1`).
3. **`<series>\damage\blendmap.txt`** (`50` pipe-delimited Maya DAG paths):
   - `25` primary LOD (`blendshape_group|...`) + `25` LOD 4000 (`blendshape_group_4000|...`): `13` crushable body panels (`front_end`, `hood`, `roof`, `boot`, doors, arches) + `12` tire deformation states (`tireFlat`, `tireTurnOut`, `tireTurnIn` × 4 wheels).

---

## 5. Vehicle Physics, Suspension, Tires & Setups

All physics files are **plain-text `cp1252` ISI / rFactor gMotor2** format (with `//` comments), making them 100% directly moddable with structured JSON/INI editors:

| File | Archive | Count | Key Sections & Moddable Parameters |
| :--- | :--- | :---: | :--- |
| **`Sprint.hdv`**, **`Nationwide.hdv`**, **`Craftsman.hdv`** | `qkl_fe2ig.ast` | `3` | `[GENERAL]` (mass, inertia, fuel), `[DYNAMICS]`, `[BODYAERO]` (drag, downforce, draft), `[DIFFUSER]`, `[SUSPENSION]`, `[CONTROLS]`, `[ENGINE]` (torque curve, RPM), `[DRIVELINE]` (gears, final drive), `[FRONTLEFT]`/`[FRONTRIGHT]`/`[REARLEFT]`/`[REARRIGHT]`, and `AITorqueStab` (`veh+16144..16152`) |
| **`*.pm`** | `qkl_fe2ig.ast` | `3` | Chassis rigid bodies (`[BODY]`) and suspension link geometry (`[JOINT&HINGE]`) |
| **`goodyear-*.tbc`** (`speedway`, `superspeedway`, `shorttrack`, `roadcourse`) | `qkl_boot.ast` | `4` | Tire slip curves (`[SLIPCURVE]` ×3) and compound grip/heat/wear curves (`[COMPOUND]`) |
| **`settings\player\*.svm`**, **`settings\ai\*.svm`** | `qkl_fe2ig.ast` | `183` | Per-track garage setups (`[GENERAL]`, `[LEFTFENDER]`, `[RIGHTFENDER]`, `[FRONTWING]`, `[REARWING]`, `[BODYAERO]`, `[SUSPENSION]`, tire pressures, wedge, gear ratios, shocks), auto-mapped to tracks via `<Track>.GAL` |

---

## 6. End-to-End Dependency Web for Adding / Editing a Driver

To mod a driver cleanly without mismatches, the Content Manager tracks all linked files as a single unit:

```text
Driver Slot (e.g., SPRINT / CHEVY / #24)
 ├── Roster & AI Ratings:  vehicles.ast -> SPRINT\CHEVY\24\24.VEH
 ├── Alt Scheme Colors:    vehicles.ast -> SPRINT\CHEVY\24\24-01\01.ALT (..02, 03)
 ├── Main Livery:          paint.ast -> SPRINT.AST -> SPRINT\CHEVY\24\24-01\PAINT_COL.XPR
 ├── Pit Crew / Pit Box:   paint.ast -> SPRINT.AST -> SPRINT\CHEVY\24\24-01\TEAMOBJECTS.XPR
 ├── Small Car Number:     paint.ast -> SPRINT.AST -> SPRINT\CHEVY\24\24_NUMBERSMALL.XPR
 ├── Track Map Number:     paint.ast -> MAPNUMBERS.AST -> 24_COT_MAPNUMBER.XPR
 ├── Driver Portrait:      swappables.ast -> 24_driverphoto.dds
 └── Big UI Number:        swappables.ast -> 24-0_NumberBig.xpr
```
