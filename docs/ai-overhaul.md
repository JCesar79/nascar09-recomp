# NASCAR 09 AI Overhaul — Architecture, Findings & Implementation

Technical documentation of NASCAR 09's (Xbox 360, Title ID `45410845`) EA-extended ISI gMotor2 AI engine, code-verified retail bugs and design pitfalls, and our phased, toggleable C++ hook overhaul in `src/ai/ai_hooks.cpp`.

All addresses, struct offsets, and float constants are verified directly against `default_base.exe` (image base `0x82000000`), decompiled AI sources, and the ReXGlue recompiled PPC C++ output.

---

## 1. Settings & Stock Parity

Every overhaul phase is controlled from `[nascar09]` in `nascar09.toml` (`src/n09_settings.h`):

| Setting | Default | Values | Purpose |
| :--- | :--- | :--- | :--- |
| `ai_preset` | `"enhanced"` | `"stock"`, `"enhanced"`, `"simulation"` | Master preset. `"stock"` bypasses all AI hooks via `REX_MUSTTAIL` for exact retail Xbox 360 parity. |
| `ai_rubber_banding` | `"off"` | `"off"`, `"mild"`, `"stock"` | Controls EA `SpeedComp` rubber-banding (`off` = true pace, `mild` = `0.35×` clamped `±2.5%`, `stock` = retail slingshot). |
| `ai_bugfixes` | `true` | `true` / `false` | Enables Phase 1 retail AI bug fixes and 43-car threat scanning. |
| `ai_racecraft` | `true` | `true` / `false` | Enables Phase 2 retail AI racecraft expansion (groove blender, driver ratings, drafting, aero tight, slipstream parity). |
| `ai_controls` | `true` | `true` / `false` | Enables Phase 3 retail AI controls smoothness, caution/pit spacing, and spin recovery. |
| `ai_fair_physics` | `true` | `true` / `false` | Enables Phase 4 fair AI tire wear falloff and balanced high-difficulty physics scaling. |

At unload, `n09::LogAiStats()` logs a `[AI] Stats:` summary line with live counters for every Phase 1–4 hook.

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
| `+0x20` | `Aggression` rating (`0..1`) |
| `+0x24` | `ShortTrack` speed rating (`TrackType == 2`) |
| `+0x28` | `SuperSpeedway` speed rating (`TrackType == 1`) |
| `+0x2C` | `Speedway` speed rating (`TrackType == 0`) |
| `+0x30` | `RoadCourse` speed rating (`TrackType == 3`) |
| `+0x40` | `Fitness` rating (`0..1`; late-race composure & battle stamina) |
| `+0x44` | `Intimidation` rating (`0..1`) |
| `+0x48` | `Status` rating (`0..1`) |
| `+0x4C` | `Courtesy` rating (`0..1`; groove separation, yielding, bump-and-run gate) |
| `+0x5C` | `Reputation` rating (`0..1`; draft attraction & yielding pressure) |
| `+0x60` | `ChaseRating` (**intentionally unused in-race** — reserved for Season Mode *The Chase* automatic selection) |
| `+0x64` | Driving mode (`0=STOPPED`, `1=RETIRED`, `3=RACING`, `4=RESTART`, `5..8=PIT_*`, `9..14=FORMATION/CAUTION`) |
| `+0x68` | Pit-stop phase (`0=NONE` .. `6=IN_PITSTALL` .. `9=DRIVING_AWAY_FROM_STALL`) |
| `+0x7C` | Current line (`6=SUPER_LEFT`, `7=LEFT`, `8=RIGHT`, `9=SUPER_RIGHT`, `10=PASSING`, `11=FASTEST`, `12=PACE`) |
| `+0x80` / `+0x84` | Soft / hard mode speed caps (m/s) |
| `+0x94..0xB0` | 8 directional zone slot indices (`0=FRONT`, `1=FL`, `2=FR`, `3=SIDE_L`, `4=SIDE_R`, `5=RL`, `6=RR`, `7=REAR`) |
| `+0xE4` | Live composure / intimidation pressure meter (`f32`) |
| `+0x10C` | On-track flag (`u8`) |
| `+0x118` | Branch / pit-road ID |
| `+0x130` | Scanner dirty flag (`u8`) |
| `+0x138` | Draft partner slot/car index (`-1` = none) |
| `+0x1BC` | Self `Car*` (`+0x10F8` = `veh*`, `+0x1680` = car array index, `+0x16B8` = pace-car flag) |
| `+0x27C` / `+0x280` | `clear_left` / `clear_right` lane-change clearance flags |
| `+0x2B8` | Instantaneous target speed (m/s) |
| `+0x2D8..` | Lookahead waypoint pointer ring (`wp[0..19]`) |
| `+0x32C..` | `OpponentSlot[10]` (stride `0x80`: `+0x04 carPtr`, `+0x2C rel_x`, `+0x34 rel_z`, `+0x5C distSq`, `+0x6C TTC`, `+0x70 COL_*`, `+0x78 COA_*`) |
| `+0xF68` / `+0xF6C` | Last lane-change reason code (`23=draft`, `24=pass outside`, `25=pass inside`) / target car ID |
| `+0xF88` | Rubber-banding speed multiplier written by `sub_8223B508` |

Verified global enum & flag state:
- **`TrackType` (`0x82C84C98`):** `0 = Speedway`, `1 = SuperSpeedway`, `2 = ShortTrack`, `3 = RoadCourse` (verified from `sub_821CFC90` / `sub_821D84B0` / `sub_8231422C`).
- **Race flag state (`rules+0xF0`, where `rules = *(core_mgr + 0x3C)` and `core_mgr = *(0x82C2C8CC)`):** `0 = green flag`, `1..4 = active yellow caution`, `7 = rolling start`.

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
11. **Wreck-plowing hazard bugs (`sub_821D18F8`):** Real lateral wreck-hazard TTL is only `0.10–0.30s`. Separately, `[+1.0, -1.0]` (`min_lat > max_lat`) is EA's intentional speed-only hazard sentinel used during caution/restart (`0x82AD2330` 5-second timer) and on Road Courses (`TrackType == 3`); mutating it into a physical lateral box creates phantom obstacles during caution.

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
| `sub_821D18F8` | `REX_HOOK_RAW` | Preserves EA's intentional `[+1.0, -1.0]` (`min_lat > max_lat`) speed-only sentinel untouched (fixing caution phantom obstacles), and enforces `0.85s` minimum TTL on real physical lateral wreck hazards (`min_lat <= max_lat`). |
| `sub_821D41A0` | `REX_HOOK_RAW` | Read-only-safe post-hook promoting `(-3.10 m, +3.10 m)` quarter-panel overlaps into `SIDE_L/R` (never writes `.rdata`). |
| `sub_821DA550` | `REX_HOOK_RAW` | Strips blind `force=1` during green-flag on-track racing between racing lines (`5..14`). *(Also hosts Phase 2 lane-blend & cooldown tuning.)* |
| `sub_821DF6D0` | `REX_HOOK_RAW` | Snapshots/rolls back blind direct `line_id` courtesy/block mutations when target side is occupied. *(Also hosts Phase 2 closing-speed deadzone & driver-rating yield logic.)* |

---

## 5. Phase 2 Implementation (`ai_racecraft` — Expanding Dormant Retail Systems)

Rather than rewriting steering, pathing, or race starts from scratch, Phase 2 unlocks and recalibrates EA's existing dormant and half-wired calculations while keeping retail steering (`sub_821D2F00`), pathing (`sub_821D9668`, `sub_821DDEB8`, `sub_821D3D58`), and race starts (`rules+0xF0`) intact. All green-flag enhancements gate on `IsGreenFlag(base)` (`rules+0xF0 == 0`).

| Hook | Type | Expansion Summary |
| :--- | :--- | :--- |
| `sub_821DA550` | `REX_HOOK_RAW` | Increases retail lane `blend_step` from `0.005` (`~3.33s`) to `0.011` (`~1.5s`) and trims post-pass cooldowns above `2.0s` by `0.60×` during green-flag `mode == 3`. |
| `sub_821DF6D0` | `REX_HOOK_RAW` | Narrows closing-speed deadzone (`rel_z 8..30 m`, `rel_v <= -1.2`) so faster cars pick a lane before hitting the `7–8 m` `COA_FOLLOW` wall; wires `ai+0xE4` Intimidation composure, `ai+0x4C` Courtesy, and `ai+0x5C` Reputation safe high-lane yielding (`rules+0xF0 == 0`). |
| `sub_821DAB08` | `REX_HOOK_RAW` | Fixes wrong-waypoint bug when `ai+0xF18 <= 0` in `mode == 3` by querying `sub_821D9668` with the car's active `ai+0x7C` line. |
| `sub_821E3408` | `REX_HOOK_RAW` | Revives EA's dead `FASTEST_LINE (11)` multi-groove proximity blender (fixing the `loc_821E3AFC` `opp+0x48` vs `opp+0x7C` bug; Courtesy scales separation radius `24..34 m`), adds `Fitness` late-race composure stability on `ai+0xE4` (`race_prog > 0.50`), wires unread `MaxSpeedRatingDifferenceToDraft` (`ai_db+0xAC8`), biases draft attraction toward higher `Reputation (0x5C)`, and enables partner selection on SuperSpeedways (`1`, `45 m`) + Speedways (`0`, `30 m`). |
| `sub_821E1460` | `REX_HOOK_RAW` | Expands `OP_DRAFT` runs & peel-outs (`SS=45 m / close=7.5 m`, `Speedway=30 m / close=10 m`), recalibrates `OP_BATTLE (0xD)` side-by-side thresholds (`2.5s` SS, `3.5s` Speedway/ShortTrack, `4.0s` RoadCourse) with mid-pack clearance, `Fitness`, and `GetLateRaceDrive` (`0.35*Status + 0.35*Fitness + 0.30*Intimidation`, triggered when `total_laps >= 4 && race_prog >= 0.75 && self_drive > 0.72`; `ChaseRating +0x60` intentionally excluded), and wires dormant bump-and-run (`OP=0xC` → `sub_821DA800`) gated by `Aggression > 0.80`, `Courtesy < 0.55`, and 15s cooldown (`opp+0xF48`). |
| `sub_821CF5A8` | `REX_HOOK_RAW` | Replaces retail's backwards `+5%` dirty-air speed cheat with subtle aero tight (`<= 1.8%` quadratic wake penalty, disabled on SuperSpeedways `TrackType == 1` and whenever `!IsGreenFlag(base)`). |
| `sub_82338B18` | `REX_HOOK_RAW` | Scales AI aerodynamic wake vector (`veh+17544..17552`) by player draft strength (`sub_821B0B00(draft_mgr, 3)`, clamped `[0.5, 2.0]`) via `GuestFloatGuard` during green-flag racing. |

---

## 6. Phase 3 Implementation (`ai_controls` — Smooth Controls, Caution/Pit Awareness & Spin Recovery)

Retail steering (`sub_821D2F00`) and the steering slew filter (`sub_82332F28`) are intentionally left untouched so micro-corrections never induce wobble or spins.

| Hook | Type | Improvement Summary |
| :--- | :--- | :--- |
| `sub_821DC0E8` | `REX_HOOK_RAW` | Eliminates simultaneous throttle+brake drag in `mode == 3` (`max_t = max(0, 1 - brake * 4)` when `brake > 0.05`). |
| `sub_821D3790` | `REX_HOOK_RAW` | **Phase 3D:** Read-only forward hazard spacing in pit-exit (`mode == 8`: `opp_spd < self_spd - 6.0 || opp_spd < 12.0`) and active yellow caution (`mode in 12..14 && rules+0xF0 in 1..4`: stopped/crawling obstacles only `opp_spd < 12.0 && fwd < 16.0`), never during rolling starts (`7`) or by calling `sub_821CFDF0`. **Phase 3B:** Smooths overspeed (`0..2.5 m/s`) and `ai+0x80` soft-cap (`0..3.0 m/s`) cliffs using retail `sub_823393F0` cruise / `sub_823393C0` coast while preserving retail TC/ABS. |
| `sub_821D4D10` | `REX_HOOK_RAW` | Fixes `>100 m` caution catch-up pack split during active yellow caution (`rules+0xF0 in 1..4`, pace car excluded via `self_car+0x16B8 == 0`, read-only `25 m` clearance scan, capped at `min(pace_spd * 1.35, ai+0x84)`). |
| `sub_821D27E8` | `REX_HOOK_RAW` | Self-contained per-car spin detection under active yellow caution (`mode in 12..14`, `rules+0xF0 in 1..4`, pace car excluded; never mutates shared global `rules+0xF0`). |
| `sub_821DBDB8` | `REX_HOOK_RAW` | Holds brakes (`throttle = 0, brake = 1`) during spin rejoin when fast oncoming traffic (`>= 18 m/s`, `ttc < 2.2s`, `perp < 6.5 m`) approaches. |

### Read-Only Caution Diagnostic Hooks (2 Hooks)
| Hook | Type | Purpose |
| :--- | :--- | :--- |
| `sub_82298660` | `REX_HOOK_RAW` | Rate-limited (`<= 64`) `[AI] FlagState: prev={} -> next={} trigger_car={}` logger. |
| `sub_822901B8` | `REX_HOOK_RAW` | Rate-limited (`<= 32`) `[AI] CautionDetect: car_id={} reason={} mode={} speed={:.2f} flag={}` logger on non-zero return from `sub_8229DE20` (`lr == 0x8229DF38`). |

### Diagnostics Counters (`LogAiStats` — 29 Counters)
- **Phase 1:** `outside_lane_fixed`, `outside_pass_brake_fixed`, `draft_fastest_line_fixed`, `scanner_runs`, `waypoints_extended`, `hazards_fixed`, `hazards_cleared_past`, `blind_merges_prevented`
- **Phase 2:** `groove_blends`, `draft_partners`, `draft_runs`, `battles`, `bump_and_runs`, `intimidations_yielded`, `deadzone_passes`, `dab08_wp_fixed`, `aero_tight`, `slipstream_synced`, `clutch_moves`
- **Phase 3:** `brake_drag_fixed`, `throttle_cliffs_smoothed`, `caution_catchups_fixed`, `caution_pit_avoids`, `caution_spins_detected`, `unsafe_rejoins_held`
- **Phase 4:** `rubber_band_blocked`, `rubber_band_damped`, `tire_wear_ticks`, `fair_physics_scaled`

---

## 7. Phase 4 Implementation (`ai_rubber_banding`, `ai_fair_physics` & Launcher AI Tab)

Phase 4 completes the initial 4-phase overhaul by removing artificial rubber-banding, restoring meaningful AI tire wear falloff, and capping hidden high-difficulty physics cheats without modifying `sub_82338D90` (`AITorqueStab`), retail steering, pathing, or race starts.

| Hook | Type | Toggle | Improvement Summary |
| :--- | :--- | :--- | :--- |
| `sub_82231B78` | `REX_HOOK_RAW` | `ai_rubber_banding` | Intercepts `SpeedComp` per-car AI multiplier (`car+0xF88`). `"off"` locks `1.0f`; `"mild"` applies `0.35×` retail delta clamped to `±2.5%`; `"stock"` passes through to retail. |
| `sub_8223B740` | `REX_HOOK_RAW` | `ai_rubber_banding` | Scales the player `SpeedComp` assist blend factor (`f1` into `sc+84..100`): `"off"` sets `0.0`; `"mild"` scales by `0.35×`; `"stock"` passes through. |
| `sub_82362220` | `REX_HOOK_RAW` | `ai_fair_physics` | AI-only (`veh+0x3AB4 == 4`) tire wear (`veh+16356+w*280`) and grip (`veh+16336+w*280`) falloff. Temporarily lifts inputs below `0.70f` to `0.80f` before the retail call to prevent the `0.6875f` clamp from snapping wear back up and to measure the true single-tick delta; applies `2×` rate / `0.55f` floor (`enhanced`) or `3×` rate / `0.45f` floor (`simulation`) while preserving Tire Wear = Off (`delta == 0`). |
| `sub_82359F40` | `REX_HOOK_RAW` | `ai_fair_physics` | Compresses hidden `AIStrength > 100` grip/torque/gear scaling (`f1 > 1.0`): `enhanced` compresses excess by `0.70×` capped at `1.08×`; `simulation` compresses excess by `0.35×` capped at `1.03×`. |

`sub_82338D90` (`AITorqueStab`) is intentionally left untouched to avoid destabilizing AI chassis dynamics across oval banking and bumps.

All six `ai_*` settings are exposed in the standalone Launcher's **AI** tab (`src/launcher/`) with a live **AI Overhaul Status** side panel.

---

## 8. Future Structural Extensions

Phases 1–4 are complete as of `v0.2.0`. Potential future enhancements that structurally fit without rewriting EA's core pipeline include:
- Decoupling internal player & AI physics rates for >30 Hz simulation ticks at 1× game speed.
- Additional track-type tuning for dormant `OP_*` pack states and pit strategy variance.
- Optional per-car skill/consistency tuning layered cleanly on top of the existing `AiController` ratings.
