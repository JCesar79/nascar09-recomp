# NASCAR 09 AI Overhaul — Architecture, Findings & Implementation

Technical documentation of NASCAR 09's (Xbox 360, Title ID `45410845`) EA-extended ISI gMotor2 AI engine, code-verified retail bugs and design pitfalls, and our phased, toggleable C++ hook overhaul in `src/ai/ai_hooks.cpp`.

All addresses, struct offsets, and float constants are verified directly against `default_base.exe` (image base `0x82000000`), decompiled AI sources, and the ReXGlue recompiled PPC C++ output.

---

## 1. Settings & Stock Parity

Every overhaul phase is controlled from `[nascar09]` in `nascar09.toml` (`src/n09_settings.h`):

| Setting | Default | Values | Purpose |
| :--- | :--- | :--- | :--- |
| `ai_preset` | `"enhanced"` | `"stock"`, `"enhanced"`, `"simulation"` | Master preset. `"stock"` bypasses all AI hooks via `REX_MUSTTAIL` for exact retail Xbox 360 parity. |
| `ai_rubber_banding` | `"off"` | `"off"`, `"mild"`, `"stock"` | Rubber-banding mode (wired in Phase 4). |
| `ai_bugfixes` | `true` | `true` / `false` | Enables Phase 1 retail AI bug fixes and 43-car threat scanning. |

At unload, `n09::LogAiStats()` logs a `[AI] Stats:` summary line with live counters for every Phase 1 hook.

---

## 2. NASCAR 09 AI Architecture

Each AI car (`*(int*)(veh + 0x3AB4) == 4`, with `AiController == Car*`, `ai+0x1BC == ai`, `veh = *(ai + 0x10F8)`) executes a **13-stage deterministic per-tick pipeline** in `sub_821E4048`:

1. `sub_821DED28` — Pit strategy triggers, random mistakes/failures.
2. `sub_821DB458` — Pit-road orchestration (`sub_821DAFE0` = pit-stall state machine `ai+0x68`).
3. `sub_821DDEB8` — High-level driving mode FSM (`ai+0x64`), mode speed caps (`ai+0x80` soft, `ai+0x84` hard), target speed reset (`ai+0x2B8`), and lateral line blending (`ai+0x7C`).
4. `sub_821CFDF0` — Nearby vehicle scanner filling `OpponentSlot[10]` at `ai+0x32C` (stride `0x80`).
5. **Inline damage/instability speed multiplier (`ai+0xF80`)** — Clamped `[0.90, 1.00]` above 60 mph.
6. `sub_821DC0E8` — Forward waypoint corner-speed braking lookahead (reads `sub_821D06F0`, writes initial `ai+0x238` throttle and `ai+0x240` brake).
7. `sub_821E0318` — Track corridor bounds & hazard avoidance lateral clamping.
8. `sub_821E3408` → `sub_821E1460` → `sub_821DD420` — 8-zone spatial classifier (`ai+0x94..0xB0`), draft-partner selector, tactical plan table `OpponentPlan[43]` (`ai+0x82C`, stride `0x28`, `OP_* 0..16`), and traffic speed/passing execution (`COL_* 0..9`, `COA_* 0..4`).
9. `sub_821D3D58` — Lateral target smoothing & off-track throttle cut.
10. `sub_821D2F00` — Lookahead steering command (`ai+0x22C`).
11. `sub_821D3790` — Final throttle/brake PID, speed-cap enforcement, traction control, and ABS (`sub_823393C0` coast, `sub_823393F0` cruise, `sub_82339528` peak-grip brake).
12. `sub_821D3280` — Gear selection.
13. `sub_821DEE38` → `sub_821D35B8` — Macro lane-change rules (`LC_*`), spin recovery (`sub_821D27E8` / `sub_821DBDB8`), and pushing controls to `veh`.

Separately:
- **`sub_82244480`** drives the field-wide **`SpeedComp`** rubber-banding singleton (`*(void**)0x82BB3A6C`).
- AI cars run on a **separate simplified physics solver** (`sub_823666F8`, `sub_82362220`, `sub_82338600`, `sub_82338B18`, `sub_82338D90`).

### Key Struct Fields (`AiController`)

| Offset | Meaning |
| :--- | :--- |
| `+0x64` | Driving mode (`0=STOPPED`, `1=RETIRED`, `3=RACING`, `4=RESTART`, `5..8=PIT_*`, `9..14=FORMATION/CAUTION`) |
| `+0x68` | Pit-stop phase (`0=NONE` .. `6=IN_PITSTALL` .. `9=DRIVING_AWAY_FROM_STALL`) |
| `+0x7C` | Current line (`6=SUPER_LEFT`, `7=LEFT`, `8=RIGHT`, `9=SUPER_RIGHT`, `10=PASSING`, `11=FASTEST`, `12=PACE`) |
| `+0x80` / `+0x84` | Soft / hard mode speed caps (m/s) |
| `+0x94..0xB0` | 8 directional zone slot indices (`0=FRONT`, `1=FL`, `2=FR`, `3=SIDE_L`, `4=SIDE_R`, `5=RL`, `6=RR`, `7=REAR`) |
| `+0x10C` | On-track flag (`u8`) |
| `+0x118` | Branch / pit-road ID |
| `+0x130` | Scanner dirty flag (`u8`) |
| `+0x138` | Draft partner slot/car index (`-1` = none) |
| `+0x1BC` | Self `Car*` (`+0x10F8` = `veh*`, `+0x1680` = car array index) |
| `+0x27C` / `+0x280` | `clear_left` / `clear_right` lane-change clearance flags |
| `+0x2B8` | Instantaneous target speed (m/s) |
| `+0x2D8..` | Lookahead waypoint pointer ring (`wp[0..19]`) |
| `+0x32C..` | `OpponentSlot[10]` (stride `0x80`: `+0x04 carPtr`, `+0x2C rel_x`, `+0x34 rel_z`, `+0x5C distSq`, `+0x6C TTC`, `+0x70 COL_*`, `+0x78 COA_*`) |
| `+0xF68` / `+0xF6C` | Last lane-change reason code (`23=draft`, `24=pass outside`, `25=pass inside`) / target car ID |
| `+0xF88` | Rubber-banding speed multiplier written by `sub_8223B508` |

---

## 3. Code-Verified Retail Bugs & Pitfalls (18 Total)

### Passing, Overtaking & Single-File Freight Trains
1. **Outside-pass sign bug (`sub_821DD420` @ `0x821DD804`):** Tests `fabs(rel_x) <= -1.9f` (`0x820060D4`) instead of `>= 1.9f`, forcing outside passers with `TTC < 3.0s` to slam brakes to `opp_speed - 2.0 m/s` even when laterally clear.
2. **Wrong-lane bug (`sub_821D5378`):** Returns `(opp_line == 7) ? 8 : 7`, sending outside passers trying to clear a `FASTEST_LINE (11)` car to `LEFT_LINE (7)` (inside).
3. **Closing-speed deadzone (`sub_821DF6D0`):** `|closing_speed| < 5.0 m/s` and `rel_z > 15 m` forces `OP_STAY_BEHIND`, lifting inside the `7.0–7.9 m` `COA_FOLLOW` zone before initiating a pass.
4. **Higher-status courtesy stall (`sub_821DF6D0`):** Faster high-status cars skip lane-picking waiting on a `HigherStatusCourtesyProbability` roll over a 5s window.
5. **3.33s lane-change lockout (`sub_821DA550` / `sub_821DDEB8`):** `blend_step = 0.005f/tick` = 200 ticks (3.33s) per move, plus 4.0–10.5s cooldowns.

### Pack Racing, Drafting & Dead Behaviors
6. **Broken SuperSpeedway drafting (`sub_821E1460`, `sub_821DD420`):** `OP_DRAFT` only runs on `TrackType == 1`, forces `COA_FOLLOW` braking at `7.0–7.9 m`, and `COL_DRAFT` rejects `FASTEST_LINE (11)`.
7. **Dead pack behaviors (`sub_821E1460`, `sub_821E3408`):** `OP_BUMP (7)`, `OP_BLOCK (8)`, `OP_GAIN (2)`, `OP_STAY_EVEN (9)`, `OP_CHARGE (12)`, `OP_FALLBACK (14)` are unused; `OP_BATTLE (13)` requires 45–75 seconds continuously side-by-side.

### Spatial Blind Spots, Wrecks & Quarter-Panel Chops
8. **4-behind / 6-ahead spline blind spot (`sub_821CFDF0`):** Stops once `slots[9]` fills with no 2D distance pruning, and forward walk forgets to skip `IN_PITSTALL (pitPhase == 6)`.
9. **Blind `force=1` merges & quarter-panel chops (`sub_821DEE38`, `sub_821DF6D0`, `sub_821DD420`, `sub_821D41A0`):** Hardcoded `force=1`, direct `line_id` writes ignoring `clear_left/right`, and `halfLen` shrinking from `4.5 m` to `2.25 m` inside `6 m`.
10. **Pit-road & caution blindness (`sub_821E4048`, `sub_821D3790`):** Skips scanner/classifier during pit driving and yellow file-up while flooring speed at `paceSpeed * 0.90`.
11. **Wreck-plowing hazard bugs (`sub_821D18F8`):** Hazard TTL is only `0.10–0.30s`; `TrackType == 3` (`Speedway`) overwrites hazard bounds to `[+1.0, -1.0]`, disabling lateral wreck avoidance.

### Steering, High-Speed Stability & Spin Recovery
12. **Unfiltered AI steering (`sub_821D35B8`, `sub_821D3D58`):** Raw `ai+0x22C` bypasses the `ai+0xFF4` slew filter; wheelspin `ai+0x1D8 >= 5` bypasses lateral smoothing.
13. **>179 mph NULL waypoint dropout (`sub_821D5798` / `sub_821DC940` vs `sub_821CFA08` / `sub_821D2F00`):** Only `wp[0..7]` are filled while `lookahead_idx` reaches `6` or `7` above 179 mph, causing `sub_821D2F00` to read `NULL` at `wp[8..9]`.
14. **Broken spin recovery & caution split (`sub_821D27E8`, `sub_821DBDB8`, `sub_821D4D10`):** Spin detection disabled under caution, dead `SpinRecoveryMultiplier`/`SpinRecoveryLookAhead`, blind full-throttle reverse, and `>100 m` caution catch-up slowdown.

### Throttle/Brake, Rubber-Banding & Physics Cheats
15. **Brake-checking & brake+throttle drag (`sub_821D3790`, `sub_821DC0E8`):** Harsh `+1/+3/+10 m/s` brake cliffs, corner brake with `throttle *= 0.80f`, every-other-waypoint decel skip, and up to `-35%` steering throttle cut.
16. **Field-wide rubber-banding slingshot (`sub_8223B508`, `sub_82231B78`):** Writes one uniform `car+0xF88` multiplier to all 42 AI cars from the player's gap to `TargetPositionForBoost/Slowdown` using `AIBoostExponential = 0.10`.
17. **Hidden high-difficulty physics cheats (`sub_82359F40`, `sub_82338D90`):** Above `AIStrength > 100`, boosts AI tire grip linearly by `m`, torque by `m^0.45`, and gears by `m^-0.27`; `AITorqueStab` damps angular acceleration on all 3 axes.
18. **8× slower AI tire wear & 68.75% floor (`sub_82362220`, `goodyear-*.tbc`):** Hard wear clamp at `0.6875f` (`0x8200B5F0`) prevents meaningful long-run tire falloff.

---

## 4. Phase 1 Implementation (`src/ai/ai_hooks.cpp` — 9 Hooks)

| Hook | Type | Fix Summary |
| :--- | :--- | :--- |
| `sub_821D5378` | `REX_HOOK_RAW` | Fixes outside/inside pass lane selection against `FASTEST_LINE (11)` and adjacent lanes while preserving live `f1`. |
| `sub_821DD420` | `REX_HOOK_RAW` | Fixes `COL == 4` `fabs(rel_x) <= -1.9f` sign bug via TTC guard, blocks blind `COL == 8/9` direct `line_id` writes, and enables `COL_DRAFT` onto `FASTEST_LINE (11)`. |
| `sub_821CFDF0` | `REX_HOOK_RAW` | Replaces 1D 4-behind/6-ahead walk with full 43-car 2D nearest-threat scan (skipping `IN_PITSTALL`, `RETIRED`, and out-of-range IDs). |
| `sub_821D5798` | `REX_HOOK_RAW` | Extends lookahead ring past `wp[7]` (`wp[8..10]`) after base fill. |
| `sub_821DC940` | `REX_HOOK_RAW` | Extends lookahead ring past `wp[7]` (`wp[8..10]`) after waypoint advance and clears passed/expired hazard state (`ai+0xF34`, `ai+0xF2C..0xF30`, `ai+0x1C0`) with lap-length wrap-around. |
| `sub_821D18F8` | `REX_HOOK_RAW` | Removes `TrackType == 3` `[+1.0, -1.0]` hazard width collapse, ensures `min_lat <= max_lat`, and enforces `0.85s` minimum TTL. |
| `sub_821D41A0` | `REX_HOOK_RAW` | Read-only-safe post-hook promoting `(-3.10 m, +3.10 m)` quarter-panel overlaps into `SIDE_L/R` (never writes `.rdata`). |
| `sub_821DA550` | `REX_HOOK_RAW` | Strips blind `force=1` during green-flag on-track racing between racing lines (`5..14`). |
| `sub_821DF6D0` | `REX_HOOK_RAW` | Snapshots/rolls back blind direct `line_id` courtesy/block mutations when target side is occupied. |

### Diagnostics Counters (`LogAiStats`)
- `outside_lane_fixed`
- `outside_pass_brake_fixed`
- `draft_fastest_line_fixed`
- `scanner_runs`
- `waypoints_extended`
- `hazards_fixed`
- `hazards_cleared_past`
- `blind_merges_prevented`

---

## 5. Planned Roadmap (Pending Phase 1 Verification)

- **Phase 2 — Racecraft, Passing, Multi-Groove & Pack/Drafting:** Closing-speed & courtesy fixes (`sub_821DF6D0`), faster lane-change blend (`sub_821DA550`), Speedway & SuperSpeedway drafting, `OP_BUMP` / `OP_BLOCK`, realistic `OP_BATTLE` timer.
- **Phase 3 — Smooth Controls, Wreck/Caution/Pit Intelligence & Spin Recovery:** Smooth throttle/brake controller (`sub_821D3790`, `sub_821DC0E8`), AI steering slew filter (`sub_821D35B8`, `sub_821D3D58`), caution/pit spacing & `>100 m` catch-up (`sub_821E4048`, `sub_821D4D10`), active spin recovery (`sub_821D27E8`, `sub_821DBDB8`).
- **Phase 4 — Anti-Rubber-Banding, Fair Physics & Launcher Integration:** `SpeedComp` off/mild/stock modes (`sub_82238C00`, `sub_8223B508`), fair AI physics/tire wear (`sub_82359F40`, `sub_82362220`, `sub_823666F8`, `sub_8221BBD0`), Launcher AI tab & presets.
