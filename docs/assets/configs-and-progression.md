# Series Rules, Career/Season Progression, Sponsors & Configs

This guide documents the high-level gameplay databases, series rules, career/season calendars, sponsor contracts, reputation/badge configs, LOD budgets, and default profile/controller templates in **NASCAR 09 (Xbox 360)**.

---

## 1. Series Rules (`.srs` — `3` Files in `qkl_boot.ast`)

One `.srs` file governs each of the three NASCAR series (`Sprint`, `Nationwide`, `Craftsman`). Encoded as plain-text (`cp1252`) ISI/rFactor key-value definitions:
- **Key settings:**
  - `MaximumNumberOfVehicles` (field size, e.g., `43` for Sprint Cup / Nationwide, `36` for Craftsman Truck)
  - `SpeedCompEasy`, `SpeedCompMedium`, `SpeedCompHard` (difficulty AI speed scaling — also tuned dynamically by the recomp's AI hooks)
  - `DefaultScoring` / points table, Chase qualification count, caution/pit rules
  - `Vehicle Filter` & default vehicle class string
- **Modding Uses:** Updating the points format (e.g., modern 1-point-per-position or Winston Cup classic scoring), changing field sizes, or rebranding series names (e.g., *Cup Series* / *Xfinity Series* / *Craftsman Truck Series*).

---

## 2. Career, Season & Sponsor Databases (`.gdb` — `195` Files)

Located across `qkl_misc.ast` (`107` files) and `qkl_boot.ast` (`88` files), encoded as `cp1252` nested `{ ... }` ISI/rFactor blocks:

| File Pattern | Purpose & Editable Structure |
| :--- | :--- |
| **`Career_*.gdb`** | Career progression tiers, unlocking rules, and starting car filters (`PlayerDefaultVehicleClasses = NOT: DLC AND: Craftsman`). |
| **`Career_*_Standard.gdb` / `SeasonMode_*.gdb`** | Full season calendars: `SeasonRaces { Event { TrackId = ..., EventId = ..., Laps = ... } }`. |
| **`SponsorContracts.gdb` / `Sponsorship_*.gdb`** | Career sponsor offers, rep thresholds, payout schedules, and bonus objectives. |
| **`CREATEACAR.GDB`** | Paint Booth / Create-A-Car catalog (`Sponsors { ... }`, unlockable decals, car templates). |

**Modding Uses:** Building complete historical or modern season packs (e.g., a **2026 Season Pack** with an updated 36-race calendar, modern sponsors, and updated career progression) from a single declarative JSON/CSV schedule.

---

## 3. Reputation, Badges & LOD Configs (`.ini`, `.xml`)

### `REPUTATIONCONFIG.INI` & `badgeCriteria.ini`
Part of the `99` `.ini` config files across `qkl_boot.ast`, `qkl_fe2ig.ast`, and `qkl_misc.ast`:
- **`REPUTATIONCONFIG.INI`:** Controls `Default Rating`, `Max Rating = 9999`, `Max Ai Rating = 6500`, and reputation gain/loss multipliers for clean laps, drafting, passes, and wrecks.
- **`badgeCriteria.ini`:** Defines unlock conditions for Driver Badges (`MovieKey = Badges_Intro.VP6`, `Driver = ...`, target metrics).

### `setupLODManager.xml` (`qkl_boot.ast`)
XML configuration controlling 3D mesh and shadow level-of-detail switching:
- `ModelLODPools`, `ModelLODs`, `ShadowModelLODs`
- `FarClipPlane = 500.0` (can be increased on PC for longer draw distance!)
- `ModelLODPoolBudget`, `ModelLODPoolCost` (can be raised on PC to eliminate aggressive Xbox 360 LOD pop-in on cars and track props!).

> [!TIP]
> Raising `ModelLODPoolBudget` and `FarClipPlane` in `setupLODManager.xml` via a lightweight PC Graphics Enhancement Mod Pack is a safe, zero-code way to eliminate Xbox 360 car/grandstand LOD pop-in on modern PCs.

---

## 4. Default Player Profile & Controls (`PLACEHOLDER.PLR`, `PLACEHOLDER.CTL`)

Both live in `qkl_boot.ast` as `cp1252` ISI/rFactor INI files used as templates when initializing a new profile:
- **`PLACEHOLDER.PLR` (`26,248` B):** `[ USER ]`, `[ Driving Aids ]`, `[ Graphic Options ]`, `[ Game Options ]`, `[ Race Conditions ]` — exposes dozens of underlying ISI/rFactor engine parameters (AI limiter, tire wear multiplier, fuel usage multiplier, damage multiplier, mechanical failures, yellow flag sensitivity, mirror/FOV defaults).
- **`PLACEHOLDER.CTL` (`3,904` B):** `[ Controls ]` — default Xbox 360 gamepad axis/button bindings and deadzone/sensitivity curves (layered underneath the recomp's native input hooks).

---

## 5. `data_tables.py` Upgrade Checklist

Current baseline (`E:\Apps\N09 modding stuff\python\tools\data_tables.py`) handles binary `LOCH` `.loc`, pipe `.loc`, and `.veh` CSV export/import. For the Content Manager (`tools/modding/data_tables.py`), expand to full structured JSON/CSV round-tripping with lossless comment/formatting preservation across every text & binary table:

- [ ] **`.veh` / `.alt`:** Full field coverage including all AI ratings (`Intimidation`, `Courtesy`, `Speed*`, `Consistency`, `Aggression`, `ChaseRating`), livery/team/chassis links, and driver dependency validation against `paint.ast` and `vehicles.ast`.
- [ ] **`.edb` & `.srs`:** Season/Event schedule editor (`CSV`/`JSON` ↔ `.edb`/`.srs`), validating `TrackID`, `TrackTypeID`, `EventID`, and `Filter Properties`.
- [ ] **`.gdb`:** Nested `{ ... }` recursive block parser/serializer for `SeasonMode_*.gdb`, `Career_*.gdb`, `SponsorContracts.gdb`, and `CREATEACAR.GDB`.
- [ ] **`.hdv` / `.pm` / `.tbc` / `.svm`:** Physics & Tire & Setup editors with typed numeric schemas, unit labels, and safe bounds checking (so mods cannot accidentally enter NaN/zero-mass values that crash the physics solver).
- [ ] **`.aiw` / `.cam` / `.cin` / `.gal`:** Structured waypoint, grid, camera, cinematic, and auto-load setup parsers/writers.
- [ ] **`.ble` / `.lnx` / `.ovl` / `.scr`:** XML lighting/particle editors and HUD overlay layout parser/writer.
- [ ] **Binary `*PITBOXCOLOR.TXT` / `*INSTCOLOR.TXT`:** JSON/hex color array ↔ Big-Endian `u32 count + u32[] ARGB` converter (preventing accidental text corruption).
- [ ] **`LOCH`/`LOCI`/`LOCL` + Pipe `.loc`:** Unified searchable string table with diff-based translation patches (only store overridden keys in a Mod Pack, merge cleanly onto stock `.loc` at build time so multiple mods never conflict!).
