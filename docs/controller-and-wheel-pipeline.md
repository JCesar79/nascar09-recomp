# Controller & Racing Wheel Pipeline

This guide documents NASCAR 09's native controller/steering architecture and how [`src/input/input_hooks.cpp`](../src/input/input_hooks.cpp) integrates responsive presets and per-axis tuning directly into the game's driving pipeline.

---

## 1. NASCAR 09's Native 4-Layer Input Stack

Disassembly of NASCAR 09's controller manager (`0x8224C048..0x82250240`) and poller (`sub_82449180`) revealed four stacked layers between raw XInput hardware values and the car physics:

```text
XamInputGetState (sub_828C5E20)
        │  raw sThumbLX [-32767..32767], triggers [0..255]
        ▼
sub_82449180 (raw XInput poller)
        │  Layer 1: hardcoded 24% radial deadzone (7849/32767) for gamepads
        │           (skipped for racing wheels, dev->type == 1)
        │           converts sticks to [-1000..+1000]
        ▼
sub_8224F8D0 / sub_8224DF30 (action mapper)
        │  Layer 2: per-action deadzone (*(f32*)0x82014094 for gamepad, 0.0 for wheel)
        ▼
sub_8224EED8 (HandleDrivingAction: 0=throttle, 1=brake, 10=steering)
        │  Layer 3: power curve sign(x) * pow(|x|, in_game_linearity * exp_scale)
        │           - Gamepad steer exp scale: 0x82AD3ED0
        │           - Wheel steer exp scale:   0x82AD3ED4
        │           - Throttle exp:            0x82AD3ED8
        │           - Brake exp:               0x82AD3EDC
        │           - Controls Linearity:      *(*(0x82C2C8CC)+56)+4160
        │  Layer 4: 10-substep speed-sensitive damper (sub_82332F28) on gamepad steering
        │           & pedal damping (sub_823328B0) on gamepad analog triggers
        │           (bypassed natively on wheel branch, sub_8224D0F8 != 0)
        ▼
sub_8224A598 (SetThrottle) / sub_8224A5F0 (SetBrake) / sub_8224A648 (SetSteering)
```

### Why Raw `XamInputGetState` Shaping Fails
Mutating `sThumbLX` inside `XamInputGetState` fails because applying `linearity > 1.0` pushes small/medium deflections *below* Layer 1's 24% radial deadzone where `sub_82449180` zeroes them out; Layer 2/3 then apply a second deadzone and power curve, and Layer 4 heavily damps the remaining signal.

---

## 2. How the 8-Hook Native Pipeline Works

| Hook | Role |
| :--- | :--- |
| `sub_828C5E18` (`XamInputGetCapabilities`) | When `force_wheel` is active, sets `caps.SubType = 2` (`XINPUT_DEVSUBTYPE_WHEEL`), leaving `caps.Flags` untouched. |
| `sub_8224D0F8` (`IsWheel`) | Returns `1` immediately when `force_wheel` is active for live hot-switching across both the Controls UI and driving physics. |
| `sub_828C5E20` (`XamInputGetState`) | **Passive capture only:** stores raw `sThumbLX` in `g_raw_lx[user]` without mutating `state_out`, keeping menu navigation on the stock 24% deadzone with zero cursor drift. |
| `sub_828C5E30` (`XInputSetState`) | Scales left/right vibration motors by `vibration_scale` (clamped `[0, 65535]`), then restores the caller's original buffer immediately after returning. |
| `sub_8224EED8` (`HandleDrivingAction`) | Shapes **throttle (`0`)**, **brake (`1`)**, and **steering (`10`)** using a single clean curve, falls back to incoming `f1` for non-LX bindings (keyboard/D-pad/remapped axes), temporarily sets internal curve constants (`0x82AD3ED0..DC`, `settings+4160`) to `1.0f` via RAII `GuestFloatGuard`, and publishes a thread-local `BridgeGuard` for the corresponding setter. |
| `sub_8224A598` (`SetThrottle`) | Only when invoked under `t_throttle_bridge` (analog inputs checked at `cfg_ptr+16`), blends direct shaped throttle with the damped value using `throttle_damping`. Digital buttons and direct pit/caution callers remain untouched. |
| `sub_8224A5F0` (`SetBrake`) | Symmetric analog-only damper blend (`cfg_ptr+40`) using `brake_damping`. |
| `sub_8224A648` (`SetSteering`) | Blends direct shaped steering with NASCAR 09's speed-sensitive damper using `steering_damping` on gamepad presets (wheel presets bypass the damper natively). |

Key guest layout for analog detection:
- `kAddrPlayerInputBase = 0x82C2C090`, stride `80` bytes per player
- `cfg_ptr = *(u32*)(base + user * 80 + 56)`
- Throttle analog flag: `*(u32*)(cfg_ptr + 16) != 0`
- Brake analog flag: `*(u32*)(cfg_ptr + 40) != 0`

---

## 3. Axis Shaping Math

- **Signed axis (`ShapeSignedAxis`, steering `[-1, +1]`):**
  1. Deadzone/saturation remap: `ax <= dz → 0`, else `copysign(clamp((ax - dz) / (sat - dz), 0, 1), x)`.
  2. Pre-curve wheel rotation gain: `x = clamp(x * gain, -1, 1)`.
  3. Linearity curve: `if (linearity != 1 && x != 0) x = copysign(pow(|x|, linearity), x)`.
  4. Post-curve sensitivity: `clamp(x * sensitivity, -1, 1)`.
- **Unsigned axis (`ShapeUnsignedAxis`, throttle/brake `[0, 1]`):**
  1. Deadzone/saturation remap: `v <= dz → 0`, else `clamp((v - dz) / (sat - dz), 0, 1)`.
  2. Linearity curve: `if (linearity != 1 && v > 0) v = pow(v, linearity)`.
  3. Post-curve sensitivity: `clamp(v * sensitivity, 0, 1)`.
- **Damper blend (gamepad analog channels only):** `clamp(target * (1 - d) + damped * d, min, max)`.

---

## 4. Built-In Presets

| Preset | Steering `(lin / dz / sat / gain / sens / damp)` | Throttle `(lin / dz / sat / sens / damp)` | Brake `(lin / dz / sat / sens / damp)` | Wheel Mode |
| :--- | :---: | :---: | :---: | :---: |
| `default` | retail | retail | retail | off |
| `gamepad_precision` | `1.35 / 0.05 / 1.00 / 1.050 / 1.00 / 0.25` | `1.15 / 0.02 / 0.96 / 1.00 / 0.20` | `1.25 / 0.02 / 0.96 / 1.00 / 0.20` | off |
| `gamepad_smooth` | `2.00 / 0.06 / 1.00 / 1.000 / 0.95 / 0.60` | `1.40 / 0.03 / 0.98 / 1.00 / 0.50` | `1.50 / 0.03 / 0.98 / 1.00 / 0.50` | off |
| `wheel_270` | `1.00 / 0.01 / 1.00 / 1.000 / 1.00 / native` | `1.00 / 0.01 / 0.98 / 1.00 / native` | `1.10 / 0.02 / 0.95 / 1.00 / native` | on |
| `wheel_540` | `1.00 / 0.01 / 1.00 / 2.000 / 1.00 / native` | `1.00 / 0.01 / 0.98 / 1.00 / native` | `1.10 / 0.02 / 0.95 / 1.00 / native` | on |
| `wheel_900` | `1.00 / 0.01 / 1.00 / 3.333 / 1.00 / native` | `1.00 / 0.01 / 0.98 / 1.00 / native` | `1.10 / 0.02 / 0.95 / 1.00 / native` | on |

On `default`, overriding a single setting activates **only that channel**, leaving untouched channels at 100% stock retail behavior.

---

## 5. Complete `[nascar09]` Controller Settings

| Setting | Default | Range | Description |
| :--- | :---: | :---: | :--- |
| `input_preset` | `"default"` | preset name | Base profile (`default`, `gamepad_precision`, `gamepad_smooth`, `wheel_270`, `wheel_540`, `wheel_900`). |
| `force_wheel_mode` | `false` | bool | Force `XINPUT_DEVSUBTYPE_WHEEL` (`0x02`) and native wheel branch. |
| `steering_linearity` | `0.0` | `0.0..4.0` | `0` = preset; `1.0` = linear; `>1.0` = softer center. |
| `steering_deadzone` | `-1.0` | `-1.0..0.5` | `-1` = preset; inner deadzone fraction. |
| `steering_saturation` | `0.0` | `0.0..1.0` | `0` = preset (`1.0`); outer full-lock fraction. |
| `steering_gain` | `0.0` | `0.0..5.0` | `0` = preset; pre-curve gain (e.g. `3.333` for 900° wheel). |
| `steering_sensitivity` | `0.0` | `0.0..3.0` | `0` = preset; post-curve output multiplier. |
| `steering_damping` | `-1.0` | `-1.0..1.0` | `-1` = preset; `0.0` = direct unfiltered, `1.0` = full retail damper. |
| `throttle_linearity` | `0.0` | `0.0..4.0` | `0` = preset; response curve exponent. |
| `throttle_deadzone` | `-1.0` | `-1.0..0.5` | `-1` = preset; inner deadzone fraction. |
| `throttle_saturation` | `0.0` | `0.0..1.0` | `0` = preset; outer full-throttle fraction. |
| `throttle_sensitivity` | `0.0` | `0.0..3.0` | `0` = preset; post-curve output multiplier. |
| `throttle_damping` | `-1.0` | `-1.0..1.0` | `-1` = preset; analog damper blend (`0.0` = instant). |
| `brake_linearity` | `0.0` | `0.0..4.0` | `0` = preset; response curve exponent. |
| `brake_deadzone` | `-1.0` | `-1.0..0.5` | `-1` = preset; inner deadzone fraction. |
| `brake_saturation` | `0.0` | `0.0..1.0` | `0` = preset; outer full-brake fraction (useful for stiff pedals). |
| `brake_sensitivity` | `0.0` | `0.0..3.0` | `0` = preset; post-curve output multiplier. |
| `brake_damping` | `-1.0` | `-1.0..1.0` | `-1` = preset; analog damper blend (`0.0` = instant). |
| `vibration_scale` | `-1.0` | `-1.0..2.0` | `-1` = preset (`1.0`); `0.0` = off; scales left/right rumble motors. |
