# Setup & Settings Launcher & Profile Hooks

This guide documents the standalone pre-launch configuration GUI (`nascar09_launcher.exe`) and the three runtime hooks that enable custom driver names and gamerpic avatars without breaking existing save folders.

---

## Standalone Setup & Settings Launcher (`src/launcher/`)

### Architecture & Dependencies

- **Target:** `nascar09_launcher` (`WIN32` executable built alongside `nascar09.exe` in `CMakeLists.txt`).
- **UI & Media Stack:** Pure Win32 + Direct2D + DirectWrite + WIC + DXGI (no Electron, Qt, or extra UI runtime DLLs).
- **Controller Stack:** Links config-matched `SDL3.lib` / `SDL3d.lib` / `SDL3rd.lib` directly from the ReXGlue SDK and shares the same `SDL3.dll` already deployed beside `nascar09.exe`.
- **Source Layout:**
  - `src/launcher/launcher_theme.h` — Palette, slanted parallelogram/hash/chevron/honeycomb Direct2D helpers, and controller button glyph renderers.
  - `src/launcher/launcher_config.h` & `.cpp` — Configuration model, round-trip atomic `nascar09.toml` reader/writer, `nascar09_launcher.ini` persistence, 7-file game dump & shader cache validator, DXGI GPU/VRAM probe, and exact driving-curve evaluator matching `src/input/input_hooks.cpp`.
  - `src/launcher/launcher_widgets.h` & `.cpp` — Seven-tab row builder, formatting/stepping helpers, and specialized side panels (Dump Checklist, Response Curve Graph + Live Meters, AI Overhaul Status, Driver Card Preview).
  - `src/launcher/launcher_main.cpp` — DPI-aware dark-titlebar Win32 window, `IFileOpenDialog` pickers, SDL3 Gamepad polling & hotplug, seamless input-mode switching, adaptive button prompts, `--check-config` headless check, and `CreateProcessW` launch handoff.

### Authentic NASCAR 09 Presentation

The interface mirrors NASCAR 09's EA Sports / ESPN garage menus:

- Carbon-slate vertical gradient backdrop with subtle crimson ambient glow.
- Crimson gloss selection highlights, chrome outlines, hexagonal honeycomb panel mesh, diagonal `////` section hashes, and `-16°` slanted parallelogram tabs and action buttons.
- Bottom contextual description strip on every tab, including automatic VRAM warnings when `3×` (`4K`) resolution scale and `Native 2x MSAA` are combined on GPUs with `≤ 4 GB` VRAM.

### Tabs & Exposed Settings

| Tab | Contents |
| :--- | :--- |
| **SETUP** | Game data folder, optional user data and VFS mod overlay folders (with native `IFileOpenDialog` pickers), `close_on_launch` toggle, Clear Shader Cache, Open Saves/Logs shortcuts, plus a **Game Dump Checklist** (7 required files), shader cache/PSO manifest status, and DXGI GPU/VRAM summary. |
| **GRAPHICS** | GPU backend (`any` / `d3d12` / `vulkan`), target path (`rtv` / `rov`, `fbo` / `fsi`), resolution scale (`1×` / `2×` / `3×`), `native_2x_msaa`, anisotropic filtering, post-processing filter (`none`, `fxaa`, `fxaa_extreme`, `cas`, `fsr`), window mode/size/monitor, Hor+ `aspect_ratio`, `render_fps`, `ui_60fps`, V-Sync, tearing/VRR, frame limit, adaptive HDR readback controls, vertex/texture math accuracy, and async shader compilation. |
| **CONTROLS** | Native `input_preset`, `force_wheel_mode`, vibration & `vibration_scale`, background input, shared gamepads, mouse/keyboard mode, and full per-axis steering, throttle, and brake linearity/deadzone/saturation/sensitivity/gain/damper overrides — paired with a **Response Curve Graph** (matching `src/input/input_hooks.cpp`) and live SDL3 controller readout meters. |
| **AI** | AI Overhaul master preset (`enhanced` / `simulation` / `stock`), `SpeedComp` rubber-banding (`off` / `mild` / `stock`), individual Phase 1–4 toggles (`ai_bugfixes`, `ai_racecraft`, `ai_controls`, `ai_fair_physics`), and a live **AI Overhaul Status** side panel summarizing active modules, tire wear rate/floor, and difficulty caps. |
| **AUDIO** | Master volume, mute / mute-when-unfocused, force stereo, center / surround / LFE channel gains, peak limiter, and SDL3 queued audio frame buffer count. |
| **PROFILE** | Custom Driver / Gamertag (`nascar09.profile_name`), custom PNG/JPG/BMP avatar image picker (`nascar09.profile_avatar`), console language, console country, and a live **Driver Card Preview** with WIC-cropped avatar thumbnail. |
| **ADVANCED** | Toggles for native CRT/math/matrix, RefPack/zlib inflate, VP6 decoder, RWAC DSP, spin-loop pauses, waitable-timer pacing, native threading/QPC clock, `WaitOnAddress` job sync, *Quit to Desktop* menu hook, startup shader pre-compilation, cursor timeout, log level/console, GPU timing counters, and Factory Reset. |

### Configuration Persistence & Launch Handoff

- **Round-Trip TOML Writer:** Saving updates `nascar09.toml` atomically while preserving unknown sections, keys, and comments not owned by the launcher.
- **Launcher Preferences:** `close_on_launch` (default `true`) and `last_game_root` are stored separately in `nascar09_launcher.ini` so they never pollute game settings.
- **Launch Handoff:** Clicking **Launch NASCAR 09** (or pressing `START` / `OPTIONS` / `+`) saves settings, validates the game dump, and spawns `nascar09.exe` via `CreateProcessW` with `--game_data_root="<path>"` and `--config_file="<path>"`.
- **Headless Validation:** Passing `--check-config` runs configuration load and dump validation without opening a window, exiting `0` if the dump is valid or `2` otherwise.

### SDL3 Gamepad & Adaptive Button Prompts

- Initializes SDL3 with `SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK` and `SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS="0"`, and loads `<exe_dir>/gamecontrollerdb.txt` via `SDL_AddGamepadMappingsFromFile` when present (matching `nascar09.exe`).
- Handles hotplugging (`SDL_EVENT_GAMEPAD_ADDED` / `SDL_EVENT_GAMEPAD_REMOVED`) and multi-gamepad polling with per-device button edge tracking.
- **Seamless Mode Switching:** Any gamepad button press or axis deflection `> 0.35` enters controller mode and identifies the active device via `SDL_GetGamepadType`; mouse clicks, mouse moves `> 16 px`, or keyboard presses return to keyboard/mouse mode.
- **Adaptive Direct2D Glyphs (`launcher_theme.h`):**
  - **Xbox:** Glossy colored orbs `A` (green), `B` (red), `X` (blue), `Y` (yellow), and metallic `LB` / `RB` / `START` pills.
  - **PlayStation:** Vector Cross (blue), Circle (red), Square (pink), Triangle (emerald), and `L1` / `R1` / `OPTIONS` pills.
  - **Nintendo:** `B` / `A` / `Y` / `X` with accent rims, and `L` / `R` / `+` pills.
  - Prompts appear cleanly beside the top tab bar (trimmed `22×16` shoulder pills cleared outside the slanted edges of `SETUP` and `ADVANCED`), inline on selected Toggle/Action/Text rows, inside the footer action buttons, and in the bottom-left prompt legend (`Move`, `Select`, `Back`/`Done`, `Reset`, `Save`, `Tabs`).
- **Back/Exit Guard:** Pressing East (`B`/Circle) exits text editing if active; otherwise, if there are unsaved changes, requires a second press within 3 seconds before closing.

---

## Custom Driver Name & Gamerpic Avatar Hooks (`src/profile/profile_hooks.cpp`)

The launcher exposes two profile settings backed by three `REX_HOOK_RAW` hooks in `nascar09.exe`:

| Setting | Default | Description |
| :--- | :---: | :--- |
| `nascar09.profile_name` | `""` | Custom in-game Xbox Live name (sanitized to max 15 printable ASCII characters, trimmed). Empty leaves the SDK default. |
| `nascar09.profile_avatar` | `""` | Path to a PNG, JPG, or BMP image (absolute or relative to the executable directory) replacing the default white gamerpic tile. |

### Hook Breakdown

1. **`sub_828C55D0` (`XamUserGetName`)** — Runs the original thunk, then for `user_index == 0` and non-empty `profile_name`, copies up to 15 ASCII characters (null-terminated) into the caller's buffer.
2. **`sub_828C8120` (`XamUserGetSigninInfo`)** — Runs the original thunk, then for `user_index == 0` and non-empty `profile_name`, writes the sanitized name into `X_USER_SIGNIN_INFO::name[16]` at verified offset `+24`.
3. **`sub_828C5678` (`XUserReadGamerPictureByKey` / `XamReadTileToTexture` wrapper)** — Called from `sub_823FC000` with target format `D3DFMT_LIN_A8R8G8B8` (`0x18280086`, `64×64`). After the original call, decodes `profile_avatar` via Windows Imaging Component (WIC), center-square crops and scales it with Fant interpolation to `dst_w × dst_h` (clamped `height <= 256`), caches the converted buffer in memory until the path or dimensions change, and writes big-endian `0xAARRGGBB` pixels to guest memory via `REX_STORE_U32`.

> [!NOTE]
> **Save Folder Compatibility:** These hooks intentionally do **not** alter ReXGlue's internal save-directory profile name, so existing `PROFILE-Save` data and custom Paint Booth cars stay intact when changing your display name or avatar.

Startup and shutdown telemetry is logged under `[PROF]` (`profile_name`, `profile_avatar`, `name_overrides`, `signin_overrides`, `avatar_overrides`, and `avatar_failures`).
