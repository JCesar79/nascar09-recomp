// nascar09_launcher - NASCAR 09 Styled Direct2D Widgets & Tab Model

#include "launcher_widgets.h"
#include "launcher_theme.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace n09l {
namespace {

ID2D1SolidColorBrush* MakeBrush(ID2D1RenderTarget* rt, const D2D1_COLOR_F& c) {
  ID2D1SolidColorBrush* b = nullptr;
  rt->CreateSolidColorBrush(c, &b);
  return b;
}

std::wstring FmtFloat(double v, int prec = 2) {
  std::wostringstream oss;
  oss << std::fixed << std::setprecision(prec) << v;
  std::wstring s = oss.str();
  if (prec > 0) {
    while (s.size() > 1 && s.back() == L'0' && s[s.size() - 2] != L'.') s.pop_back();
    if (s.back() == L'.') s.pop_back();
  }
  return s;
}

std::wstring FmtSize(uint64_t bytes) {
  if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
    return FmtFloat(static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0), 2) + L" GB";
  }
  if (bytes >= 1024ULL * 1024ULL) {
    return FmtFloat(static_cast<double>(bytes) / (1024.0 * 1024.0), 1) + L" MB";
  }
  return FmtFloat(static_cast<double>(bytes) / 1024.0, 0) + L" KB";
}

SettingRow Section(const wchar_t* title) {
  SettingRow r;
  r.kind = RowKind::kSection;
  r.label = title;
  return r;
}

SettingRow Toggle(const wchar_t* label, const wchar_t* desc, bool* ptr,
                  std::function<void()> on_change = {}) {
  SettingRow r;
  r.kind = RowKind::kToggle;
  r.label = label;
  r.description = desc;
  r.bool_val = ptr;
  r.on_change = std::move(on_change);
  return r;
}

SettingRow CyclerStr(const wchar_t* label, const wchar_t* desc, std::string* ptr,
                     std::vector<ChoiceOption> choices, std::function<void()> on_change = {}) {
  SettingRow r;
  r.kind = RowKind::kCycler;
  r.label = label;
  r.description = desc;
  r.str_val = ptr;
  r.choices = std::move(choices);
  r.on_change = std::move(on_change);
  return r;
}

SettingRow CyclerInt(const wchar_t* label, const wchar_t* desc, int* ptr,
                     std::vector<std::pair<int, std::wstring>> items,
                     std::function<void()> on_change = {}) {
  SettingRow r;
  r.kind = RowKind::kCycler;
  r.label = label;
  r.description = desc;
  r.int_val = ptr;
  for (auto& [iv, lbl] : items) {
    r.int_choices.push_back(iv);
    r.choices.push_back({"", std::move(lbl)});
  }
  r.on_change = std::move(on_change);
  return r;
}

SettingRow SliderDbl(const wchar_t* label, const wchar_t* desc, double* ptr, double mn, double mx,
                     double step, bool pct = false, bool preset_neg = false,
                     bool preset_zero = false, const wchar_t* unit = L"") {
  SettingRow r;
  r.kind = RowKind::kSlider;
  r.label = label;
  r.description = desc;
  r.dbl_val = ptr;
  r.min_val = mn;
  r.max_val = mx;
  r.step = step;
  r.show_percent = pct;
  r.show_preset_when_neg = preset_neg;
  r.show_preset_when_zero = preset_zero;
  r.unit = unit;
  return r;
}

SettingRow SliderInt(const wchar_t* label, const wchar_t* desc, int* ptr, int mn, int mx, int step,
                     bool unlocked_zero = false, const wchar_t* unit = L"") {
  SettingRow r;
  r.kind = RowKind::kSlider;
  r.label = label;
  r.description = desc;
  r.int_val = ptr;
  r.is_int_slider = true;
  r.min_val = static_cast<double>(mn);
  r.max_val = static_cast<double>(mx);
  r.step = static_cast<double>(step);
  r.show_unlocked_when_zero = unlocked_zero;
  r.unit = unit;
  return r;
}

SettingRow TextRow(const wchar_t* label, const wchar_t* desc, std::string* ptr, size_t max_chars,
                   bool gamertag = false) {
  SettingRow r;
  r.kind = RowKind::kText;
  r.label = label;
  r.description = desc;
  r.str_val = ptr;
  r.max_chars = max_chars;
  r.ascii_gamertag = gamertag;
  return r;
}

SettingRow ActionRow(const wchar_t* label, const wchar_t* desc, const wchar_t* btn_lbl,
                     std::function<void()> cb) {
  SettingRow r;
  r.kind = RowKind::kAction;
  r.label = label;
  r.description = desc;
  r.action_label = btn_lbl;
  r.on_change = std::move(cb);
  return r;
}

}  // namespace

void BuildTabRows(int tab_index, LauncherConfig& cfg, std::vector<SettingRow>& rows,
                  std::function<void(int)> act) {
  rows.clear();
  switch (tab_index) {
    case 0:  // SETUP
      rows.push_back(Section(L"GAME FILES"));
      rows.push_back(TextRow(L"Game Data Folder",
                             L"Path to your extracted Xbox 360 NASCAR 09 game files (containing default.xex and .ast archives).",
                             &cfg.game_root, 260));
      rows.push_back(ActionRow(L"Browse Game Folder",
                               L"Open a native folder picker to select your extracted NASCAR 09 dump.",
                               L"BROWSE...", [act] { act(kActBrowseGameRoot); }));

      rows.push_back(Section(L"OPTIONAL PATHS"));
      rows.push_back(TextRow(L"User Data Folder",
                             L"Custom folder for saves, shader caches, and telemetry. Leave blank for default ./user.",
                             &cfg.user_root, 260));
      rows.push_back(ActionRow(L"Browse User Folder",
                               L"Choose a custom save/cache directory (leave blank for ./user).",
                               L"BROWSE...", [act] { act(kActBrowseUserRoot); }));
      rows.push_back(TextRow(L"Mod / VFS Overlay",
                             L"Optional folder or package overlaid on top of game files (for mods). Leave blank if unused.",
                             &cfg.game_vfs_overlay, 260));
      rows.push_back(ActionRow(L"Browse Overlay Folder",
                               L"Pick a mod overlay directory, or clear to use unmodded game files.",
                               L"BROWSE...", [act] { act(kActBrowseOverlay); }));

      rows.push_back(Section(L"LAUNCHER & UTILITIES"));
      rows.push_back(Toggle(L"Close Launcher on Launch",
                            L"Automatically close this launcher after spawning NASCAR 09. Disable to keep it open.",
                            &cfg.close_on_launch));
      rows.push_back(ActionRow(L"Pre-Compiled Shader Cache",
                               L"Clears user/cache/shaders/shareable/. Rebuilds automatically on next launch if enabled.",
                               L"CLEAR CACHE", [act] { act(kActClearShaderCache); }));
      rows.push_back(ActionRow(L"Open Saves Folder",
                               L"Opens your NASCAR 09 save directory in Windows Explorer.",
                               L"OPEN SAVES", [act] { act(kActOpenSaves); }));
      rows.push_back(ActionRow(L"Open Logs Folder",
                               L"Opens the game runtime logs directory in Windows Explorer.",
                               L"OPEN LOGS", [act] { act(kActOpenLogs); }));
      break;

    case 1:  // GRAPHICS
      rows.push_back(Section(L"BACKEND & RENDERING"));
      rows.push_back(CyclerStr(L"GPU Backend",
                               L"Select Direct3D 12 (recommended on Windows) or Vulkan. Auto lets ReXGlue choose.",
                               &cfg.gpu_driver,
                               {{"any", L"Auto"}, {"d3d12", L"Direct3D 12"}, {"vulkan", L"Vulkan"}}));
      rows.push_back(CyclerStr(L"D3D12 Target Path",
                               L"RTV is faster and more compatible; ROV uses Rasterizer Ordered Views for exact EDRAM.",
                               &cfg.d3d12_rt_path,
                               {{"rtv", L"RTV (Fast)"}, {"rov", L"ROV (Exact)"}}));
      rows.push_back(CyclerStr(L"Vulkan Target Path",
                               L"FBO uses standard framebuffers; FSI uses Fragment Shader Interlock for exact EDRAM.",
                               &cfg.vulkan_rt_path,
                               {{"fbo", L"FBO (Fast)"}, {"fsi", L"FSI (Exact)"}}));
      rows.push_back(CyclerInt(L"Resolution Scale",
                               L"Internal render scale: 1x (720p), 2x (1440p), or 3x (4K). 3x with 2x MSAA needs >4 GB VRAM.",
                               &cfg.resolution_scale,
                               {{1, L"1x (720p)"}, {2, L"2x (1440p)"}, {3, L"3x (4K)"}}));
      rows.push_back(Toggle(L"Native 2x MSAA",
                            L"Enables hardware 2x MSAA matching Xbox 360 EDRAM. Turn off for 3x (4K) on 4 GB GPUs.",
                            &cfg.native_2x_msaa));
      rows.push_back(CyclerInt(L"Anisotropic Filtering",
                               L"Sharpens track surface, grass, and wall textures at shallow racing angles.",
                               &cfg.anisotropic_override,
                               {{0, L"Default"}, {1, L"1x"}, {2, L"2x"}, {3, L"4x"}, {4, L"8x"}, {5, L"16x"}}));
      rows.push_back(CyclerStr(L"Post-Processing Filter",
                               L"Optional final presentation filter applied when scaling to your monitor.",
                               &cfg.swap_post_effect,
                               {{"none", L"None"},
                                {"fxaa", L"FXAA"},
                                {"fxaa_extreme", L"FXAA Extreme"},
                                {"cas", L"CAS Sharpen"},
                                {"fsr", L"FSR Upscale"}}));

      rows.push_back(Section(L"DISPLAY & FRAMERATE"));
      rows.push_back(CyclerInt(L"Window Mode",
                               L"Borderless Fullscreen offers instant Alt-Tab; Exclusive allows direct display modes.",
                               &cfg.window_mode,
                               {{0, L"Borderless"}, {1, L"Exclusive Fullscreen"}, {2, L"Windowed"}}));
      rows.push_back(CyclerInt(L"Window Width",
                               L"Window width used when Window Mode is set to Windowed.",
                               &cfg.window_width,
                               {{1280, L"1280"}, {1600, L"1600"}, {1920, L"1920"}, {2560, L"2560"}, {3440, L"3440"}, {3840, L"3840"}}));
      rows.push_back(CyclerInt(L"Window Height",
                               L"Window height used when Window Mode is set to Windowed.",
                               &cfg.window_height,
                               {{720, L"720"}, {900, L"900"}, {1080, L"1080"}, {1440, L"1440"}, {2160, L"2160"}}));
      rows.push_back(SliderInt(L"Display Monitor",
                               L"Target monitor index (0 = primary display).",
                               &cfg.monitor, 0, 4, 1));
      rows.push_back(CyclerStr(L"Hor+ Aspect Ratio",
                               L"Widens 3D field of view and scales EA Apt HUD cleanly for ultrawide or 4:3 displays.",
                               &cfg.aspect_ratio,
                               {{"auto", L"Auto"},
                                {"16:9", L"16:9"},
                                {"16:10", L"16:10"},
                                {"21:9", L"21:9 Ultrawide"},
                                {"32:9", L"32:9 Superwide"},
                                {"4:3", L"4:3"},
                                {"3:2", L"3:2"},
                                {"5:4", L"5:4"}}));
      rows.push_back(CyclerInt(L"Render FPS Target",
                               L"Decoupled interpolated render rate while keeping physics at retail 30 Hz.",
                               &cfg.render_fps,
                               {{30, L"30 (Retail)"}, {60, L"60 FPS"}, {90, L"90 FPS"}, {120, L"120 FPS"}, {144, L"144 FPS"}, {0, L"Unlocked"}}));
      rows.push_back(Toggle(L"60 Hz EA Apt UI",
                            L"Smooths menus, ticker, and HUD updates to 60 Hz when Render FPS is above 30.",
                            &cfg.ui_60fps));
      rows.push_back(Toggle(L"V-Sync",
                            L"Eliminates screen tearing at the cost of slightly higher input latency.",
                            &cfg.vsync));
      rows.push_back(Toggle(L"Allow Tearing (VRR)",
                            L"Enables DXGI tearing flag for Variable Refresh Rate / low-latency presentation.",
                            &cfg.allow_tearing));
      rows.push_back(SliderInt(L"Host Frame Limit",
                               L"Optional hard FPS cap applied by the graphics presenter (0 = unlimited).",
                               reinterpret_cast<int*>(0), 0, 0, 1));
      // Replace dummy row with proper double slider:
      rows.pop_back();
      rows.push_back(SliderDbl(L"Host Frame Limit",
                               L"Optional hard FPS cap applied by the graphics presenter (0 = unlimited).",
                               &cfg.frame_limit, 0.0, 240.0, 15.0, false, false, false, L" FPS"));

      rows.push_back(Section(L"ADAPTIVE HDR & ACCURACY"));
      rows.push_back(CyclerStr(L"Resolve Readback",
                               L"Full enables retail Xbox 360 adaptive HDR lighting (best paired with Targeted HDR).",
                               &cfg.readback_resolve,
                               {{"full", L"Full (Retail HDR)"}, {"fast", L"Fast"}, {"some", L"Some"}, {"none", L"None"}}));
      rows.push_back(Toggle(L"Targeted HDR Readback",
                            L"Restricts readback strictly to the R32_FLOAT HDR luminance buffer for full speed.",
                            &cfg.targeted_hdr_readback));
      rows.push_back(Toggle(L"HDR Luminance Stabilizer",
                            L"Applies AVX2 log-luminance reduction and 3-frame median filter to eliminate flicker.",
                            &cfg.hdr_lum_stabilize));
      rows.push_back(CyclerStr(L"Vertex Math Accuracy",
                               L"Fast uses native float math; Precise matches Xbox 360 edge-case IEEE rounding.",
                               &cfg.vertex_math, {{"fast", L"Fast"}, {"precise", L"Precise"}}));
      rows.push_back(CyclerStr(L"Texture Fetch Accuracy",
                               L"Fast is recommended; Precise matches subtle Xbox 360 filter coordinate rounding.",
                               &cfg.texture_fetch, {{"fast", L"Fast"}, {"precise", L"Precise"}}));
      rows.push_back(Toggle(L"Async Shader Compilation",
                            L"Compiles newly encountered pipelines on background threads to reduce stutter.",
                            &cfg.async_shader_compilation));
      break;

    case 2:  // CONTROLS
      rows.push_back(Section(L"PRESET & DEVICE"));
      rows.push_back(CyclerStr(L"Input Preset",
                               L"Native driving pipeline preset. Individual axis sliders override the selected preset.",
                               &cfg.input_preset,
                               {{"default", L"Retail Default"},
                                {"gamepad_smooth", L"Gamepad Smooth"},
                                {"gamepad_precision", L"Gamepad Precision"},
                                {"wheel_270", L"Wheel 270 deg"},
                                {"wheel_540", L"Wheel 540 deg"},
                                {"wheel_900", L"Wheel 900 deg"}}));
      rows.push_back(Toggle(L"Force Wheel Mode",
                            L"Reports XINPUT_DEVSUBTYPE_WHEEL (0x02) and uses NASCAR 09's native wheel branch.",
                            &cfg.force_wheel_mode));
      rows.push_back(Toggle(L"Controller Vibration",
                            L"Enables force/rumble feedback via SDL3 HID.",
                            &cfg.vibration));
      rows.push_back(SliderDbl(L"Vibration Intensity",
                               L"Multiplier for controller rumble strength (-1 = preset default 100%, 0 = off).",
                               &cfg.vibration_scale, -0.05, 2.0, 0.05, true, true));
      rows.push_back(Toggle(L"Background Input",
                            L"Continue reading controller input while the game window is unfocused.",
                            &cfg.background_input));
      rows.push_back(Toggle(L"Shared Gamepads",
                            L"Allow multiple connected gamepads to share player 1.",
                            &cfg.shared_pads));
      rows.push_back(Toggle(L"Mouse & Keyboard Mode",
                            L"Enable ReXGlue's mouse-and-keyboard virtual controller mapping.",
                            &cfg.mnk_mode));

      rows.push_back(Section(L"STEERING AXIS"));
      rows.push_back(SliderDbl(L"Steering Linearity",
                               L"Curve exponent: 1.0 = linear, >1.0 = gentler center for ovals (0 = preset).",
                               &cfg.steering_linearity, 0.0, 3.5, 0.05, false, false, true));
      rows.push_back(SliderDbl(L"Steering Deadzone",
                               L"Inner stick/wheel deadzone fraction (-1 = preset default).",
                               &cfg.steering_deadzone, -0.02, 0.35, 0.01, true, true));
      rows.push_back(SliderDbl(L"Steering Saturation",
                               L"Outer deflection where full lock is reached (0 = preset default).",
                               &cfg.steering_saturation, 0.0, 1.0, 0.02, true, false, true));
      rows.push_back(SliderDbl(L"Steering Sensitivity",
                               L"Overall output turn-in multiplier (0 = preset default).",
                               &cfg.steering_sensitivity, 0.0, 2.5, 0.05, false, false, true));
      rows.push_back(SliderDbl(L"Wheel Rotation Gain",
                               L"Pre-curve gain for racing wheels (e.g. 3.33x for 900 deg; 0 = preset).",
                               &cfg.steering_gain, 0.0, 4.5, 0.05, false, false, true));
      rows.push_back(SliderDbl(L"Steering Damper Blend",
                               L"0% = instant direct steering, 100% = full retail speed damper (-1 = preset).",
                               &cfg.steering_damping, -0.05, 1.0, 0.05, true, true));

      rows.push_back(Section(L"THROTTLE AXIS"));
      rows.push_back(SliderDbl(L"Throttle Linearity",
                               L"Curve exponent for gas pedal/trigger modulation (0 = preset).",
                               &cfg.throttle_linearity, 0.0, 3.5, 0.05, false, false, true));
      rows.push_back(SliderDbl(L"Throttle Deadzone",
                               L"Inner gas trigger deadzone (-1 = preset default).",
                               &cfg.throttle_deadzone, -0.02, 0.35, 0.01, true, true));
      rows.push_back(SliderDbl(L"Throttle Saturation",
                               L"Trigger pull reaching 100% throttle (0 = preset default).",
                               &cfg.throttle_saturation, 0.0, 1.0, 0.02, true, false, true));
      rows.push_back(SliderDbl(L"Throttle Sensitivity",
                               L"Throttle response multiplier (0 = preset default).",
                               &cfg.throttle_sensitivity, 0.0, 2.5, 0.05, false, false, true));
      rows.push_back(SliderDbl(L"Throttle Damper Blend",
                               L"0% = instant gas response, 100% = retail damper (-1 = preset).",
                               &cfg.throttle_damping, -0.05, 1.0, 0.05, true, true));

      rows.push_back(Section(L"BRAKE AXIS"));
      rows.push_back(SliderDbl(L"Brake Linearity",
                               L"Curve exponent for trail-braking feel (0 = preset).",
                               &cfg.brake_linearity, 0.0, 3.5, 0.05, false, false, true));
      rows.push_back(SliderDbl(L"Brake Deadzone",
                               L"Inner brake trigger/pedal deadzone (-1 = preset default).",
                               &cfg.brake_deadzone, -0.02, 0.35, 0.01, true, true));
      rows.push_back(SliderDbl(L"Brake Saturation",
                               L"Pedal/trigger travel reaching 100% brake (0 = preset default).",
                               &cfg.brake_saturation, 0.0, 1.0, 0.02, true, false, true));
      rows.push_back(SliderDbl(L"Brake Sensitivity",
                               L"Brake pressure multiplier (0 = preset default).",
                               &cfg.brake_sensitivity, 0.0, 2.5, 0.05, false, false, true));
      rows.push_back(SliderDbl(L"Brake Damper Blend",
                               L"0% = instant braking, 100% = retail damper (-1 = preset).",
                               &cfg.brake_damping, -0.05, 1.0, 0.05, true, true));
      break;

    case 3:  // AI
      rows.push_back(Section(L"AI OVERHAUL PRESET"));
      rows.push_back(CyclerStr(L"AI Preset",
                               L"Enhanced enables all 5 AI overhaul phases; Simulation adds stricter fair physics, 3x tire wear & sharper mistakes; Stock restores retail Xbox 360 AI.",
                               &cfg.ai_preset,
                               {{"enhanced", L"Enhanced"},
                                {"simulation", L"Simulation"},
                                {"stock", L"Stock (Retail)"}}));
      rows.push_back(CyclerStr(L"Rubber-Banding (SpeedComp)",
                               L"Controls EA's SpeedComp field-wide rubber-banding: Off = true pace, Mild = gentle +-2.5% pack keeping, Stock = retail slingshot.",
                               &cfg.ai_rubber_banding,
                               {{"off", L"Off (True Pace)"},
                                {"mild", L"Mild (+-2.5%)"},
                                {"stock", L"Stock (Retail)"}}));

      rows.push_back(Section(L"AI OVERHAUL PHASES"));
      rows.push_back(Toggle(L"Phase 1: Bug Fixes & Threat Scan",
                            L"Fixes outside-pass sign/lane bugs, 43-car 2D scanning, >179 mph waypoints, quarter-panel awareness, and blind merges.",
                            &cfg.ai_bugfixes));
      rows.push_back(Toggle(L"Phase 2: Racecraft & Drafting",
                            L"Revives FASTEST_LINE groove blending, wires driver ratings (Courtesy/Reputation/Fitness/Intimidation/Status), Speedway drafting, subtle aero tight & slipstream parity.",
                            &cfg.ai_racecraft));
      rows.push_back(Toggle(L"Phase 3: Controls, Caution & Spins",
                            L"Eliminates brake+throttle drag, smooths overspeed cliffs (preserving retail TC/ABS & steering), fixes caution/pit spacing & >100m catch-up, and holds unsafe spin rejoins.",
                            &cfg.ai_controls));
      rows.push_back(Toggle(L"Phase 4: Fair Physics & Tire Wear",
                            L"Enables realistic AI tire wear falloff (2x/55% Enhanced, 3x/45% Simulation) and compresses excessive high-difficulty AI grip/torque cheats.",
                            &cfg.ai_fair_physics));
      rows.push_back(Toggle(L"Phase 5: Pit Strategy & Mistakes",
                            L"Fixes last-lap tire pits & unconditional full-tank stops, enables 2-tire/splash stops, staggered pit cycles, split cautions, live qualifying rating & balanced loose-car mistakes.",
                            &cfg.ai_strategy));
      break;

    case 4:  // AUDIO
      rows.push_back(Section(L"OUTPUT & MIXING"));
      rows.push_back(SliderDbl(L"Master Volume",
                               L"Overall audio output gain (100% = retail level).",
                               &cfg.apu_gain, 0.0, 2.0, 0.05, true));
      rows.push_back(Toggle(L"Mute Audio",
                            L"Silences all game audio output.",
                            &cfg.apu_mute));
      rows.push_back(Toggle(L"Mute When Unfocused",
                            L"Automatically mutes game audio when Alt-Tabbed to another window.",
                            &cfg.apu_mute_unfocused));
      rows.push_back(Toggle(L"Force Stereo",
                            L"Downmixes 5.1 surround audio to 2-channel stereo.",
                            &cfg.apu_force_stereo));

      rows.push_back(Section(L"SURROUND CHANNELS & LATENCY"));
      rows.push_back(SliderDbl(L"Center Channel Gain",
                               L"Controls spotter/commentary center channel volume.",
                               &cfg.apu_center, 0.0, 2.0, 0.05, true));
      rows.push_back(SliderDbl(L"Surround Channel Gain",
                               L"Controls ambient crowd/car surround channel volume.",
                               &cfg.apu_surround, 0.0, 2.0, 0.05, true));
      rows.push_back(SliderDbl(L"LFE / Subwoofer Gain",
                               L"Controls low-frequency engine rumble channel volume.",
                               &cfg.apu_lfe, 0.0, 2.0, 0.05, true));
      rows.push_back(SliderDbl(L"Peak Limiter",
                               L"Optional soft peak limiter ceiling (0% = disabled).",
                               &cfg.apu_peak_limit, 0.0, 1.0, 0.05, true));
      rows.push_back(SliderInt(L"Audio Buffer Frames",
                               L"Queued SDL3 audio frames (lower = less latency, higher = safer against crackle).",
                               &cfg.apu_max_queued_frames, 4, 16, 1, false, L" frames"));
      break;

    case 5:  // PROFILE
      rows.push_back(Section(L"DRIVER IDENTITY"));
      rows.push_back(TextRow(L"Driver / Gamertag",
                             L"Custom in-game Xbox Live name (max 15 ASCII chars). Keeps existing save folders intact.",
                             &cfg.profile_name, 15, true));
      rows.push_back(TextRow(L"Avatar Image Path",
                             L"PNG/JPG/BMP image center-cropped to 64x64 to replace the white Xbox gamerpic tile.",
                             &cfg.profile_avatar, 260));
      rows.push_back(ActionRow(L"Choose Avatar Image",
                               L"Pick a custom PNG, JPG, or BMP gamerpic image from disk.",
                               L"BROWSE...", [act] { act(kActBrowseAvatar); }));
      rows.push_back(ActionRow(L"Reset Avatar",
                               L"Clears the custom avatar path (restores default Xbox tile behavior).",
                               L"CLEAR AVATAR", [act] { act(kActClearAvatar); }));

      rows.push_back(Section(L"REGION & LANGUAGE"));
      rows.push_back(CyclerInt(L"Console Language",
                               L"Xbox 360 dashboard language reported to NASCAR 09.",
                               &cfg.user_language,
                               {{1, L"English"},
                                {2, L"Japanese"},
                                {3, L"German"},
                                {4, L"French"},
                                {5, L"Spanish"},
                                {6, L"Italian"},
                                {7, L"Korean"},
                                {9, L"Portuguese"}}));
      rows.push_back(CyclerInt(L"Console Country",
                               L"Xbox 360 region code reported to the title.",
                               &cfg.user_country,
                               {{103, L"United States"},
                                {19, L"Canada"},
                                {102, L"United Kingdom"},
                                {12, L"Brazil"},
                                {31, L"France"},
                                {33, L"Germany"},
                                {52, L"Japan"},
                                {64, L"Mexico"},
                                {89, L"Spain"}}));
      break;

    case 6:  // ADVANCED
      rows.push_back(Section(L"NATIVE x86-64 LIFTS"));
      rows.push_back(Toggle(L"Native CRT / Math / Matrix",
                            L"Replaces hot leaf CRT, string, math, and 3x4 affine matrix routines with AVX2/FMA.",
                            &cfg.native_crt_math));
      rows.push_back(Toggle(L"Native RefPack & Zlib",
                            L"Accelerates EA RefPack/QFS and zlib/libpng asset decompression.",
                            &cfg.native_inflate));
      rows.push_back(Toggle(L"Native VP6 Video Decoder",
                            L"Decodes 720p/368p EA VP6 FMVs natively for smooth intro and menu videos.",
                            &cfg.native_vp6));
      rows.push_back(Toggle(L"Native RWAC Audio DSP",
                            L"AVX2/FMA RenderWare Audio Core DSP, IMDCT, IIR, and reverb kernels.",
                            &cfg.native_rwac_dsp));

      rows.push_back(Section(L"THREADING & FRAME PACING"));
      rows.push_back(Toggle(L"Spin-Loop _mm_pause",
                            L"Reduces power and contention in PowerPC spin loops and GPU fence waits.",
                            &cfg.spin_pauses));
      rows.push_back(Toggle(L"High-Res Frame Wait Timer",
                            L"Uses Windows waitable timers for accurate low-CPU frame pacing.",
                            &cfg.smart_frame_wait));
      rows.push_back(Toggle(L"Native Threading & QPC Clock",
                            L"Fast EA::Thread mutexes, adaptive yields, monotonic QPC clock, OnLoad priority.",
                            &cfg.native_threading));
      rows.push_back(Toggle(L"WaitOnAddress Job Manager",
                            L"Parks worker threads on Win32 WaitOnAddress instead of busy-polling.",
                            &cfg.native_job_sync));

      rows.push_back(Section(L"PC QOL & DIAGNOSTICS"));
      rows.push_back(Toggle(L"Quit to Desktop Menu Hook",
                            L"Relabels Main Menu Xbox LIVE Marketplace to Quit to Desktop for clean exit.",
                            &cfg.apt_quit_menu));
      rows.push_back(Toggle(L"Startup Shader Pre-Compile",
                            L"Reconstructs 45410845.xsh locally and merges RTV/ROV/FBO/FSI .xpso manifests.",
                            &cfg.shader_precompile));
      rows.push_back(SliderDbl(L"Mouse Cursor Timeout",
                               L"Seconds before auto-hiding the cursor in fullscreen (0 = never hide).",
                               &cfg.cursor_timeout, 0.0, 10.0, 0.5, false, false, false, L" s"));
      rows.push_back(CyclerStr(L"Log Level",
                               L"Verbosity written to logs/nascar09_*.log.",
                               &cfg.log_level,
                               {{"error", L"Error"}, {"warn", L"Warn"}, {"info", L"Info"}, {"debug", L"Debug"}}));
      rows.push_back(Toggle(L"Show Log Console",
                            L"Displays the stdout logging console alongside the game window.",
                            &cfg.log_console));
      rows.push_back(Toggle(L"GPU Timing Counters",
                            L"Enables extra ReXGlue GPU timing instrumentation for profiling.",
                            &cfg.perf_gpu_timing));
      rows.push_back(ActionRow(L"Factory Reset Settings",
                               L"Resets all graphics, controls, AI, audio, profile, and advanced options to recommended defaults.",
                               L"RESET ALL", [act] { act(kActResetAll); }));
      break;
    default:
      break;
  }
}

std::wstring FormatRowValue(const SettingRow& row) {
  switch (row.kind) {
    case RowKind::kToggle:
      return (row.bool_val && *row.bool_val) ? L"ON" : L"OFF";
    case RowKind::kCycler: {
      if (row.str_val) {
        for (const auto& c : row.choices) {
          if (c.value == *row.str_val) return c.label;
        }
        return Utf8ToWide(*row.str_val);
      }
      if (row.int_val) {
        for (size_t i = 0; i < row.int_choices.size(); ++i) {
          if (row.int_choices[i] == *row.int_val) return row.choices[i].label;
        }
        return std::to_wstring(*row.int_val);
      }
      return L"";
    }
    case RowKind::kSlider: {
      if (row.is_int_slider && row.int_val) {
        if (row.show_unlocked_when_zero && *row.int_val == 0) return L"Unlocked";
        return std::to_wstring(*row.int_val) + row.unit;
      }
      if (row.dbl_val) {
        const double v = *row.dbl_val;
        if (row.show_preset_when_neg && v < 0.0) return L"Preset";
        if (row.show_preset_when_zero && v <= 0.0) return L"Preset";
        if (row.show_percent) return FmtFloat(v * 100.0, 0) + L"%";
        return FmtFloat(v, 2) + row.unit;
      }
      return L"";
    }
    case RowKind::kText: {
      if (!row.str_val || row.str_val->empty()) return L"(default / unset)";
      std::wstring w = Utf8ToWide(*row.str_val);
      if (w.size() > 28) w = L"..." + w.substr(w.size() - 25);
      return w;
    }
    case RowKind::kAction:
      return row.action_label;
    default:
      return L"";
  }
}

void StepRow(SettingRow& row, int dir) {
  if (row.kind == RowKind::kToggle && row.bool_val) {
    *row.bool_val = !(*row.bool_val);
    if (row.on_change) row.on_change();
  } else if (row.kind == RowKind::kCycler) {
    if (row.choices.empty()) return;
    const int n = static_cast<int>(row.choices.size());
    int idx = 0;
    if (row.str_val) {
      for (int i = 0; i < n; ++i) {
        if (row.choices[i].value == *row.str_val) { idx = i; break; }
      }
      idx = (idx + dir + n) % n;
      *row.str_val = row.choices[idx].value;
    } else if (row.int_val) {
      for (int i = 0; i < n; ++i) {
        if (row.int_choices[i] == *row.int_val) { idx = i; break; }
      }
      idx = (idx + dir + n) % n;
      *row.int_val = row.int_choices[idx];
    }
    if (row.on_change) row.on_change();
  } else if (row.kind == RowKind::kSlider) {
    if (row.is_int_slider && row.int_val) {
      int v = *row.int_val + dir * static_cast<int>(row.step);
      *row.int_val = std::clamp(v, static_cast<int>(row.min_val), static_cast<int>(row.max_val));
    } else if (row.dbl_val) {
      double v = *row.dbl_val + dir * row.step;
      if (row.show_preset_when_neg && v < 0.0) v = -1.0;
      else if (row.show_preset_when_neg && *row.dbl_val < 0.0 && dir > 0) v = 0.0;
      else if (row.show_preset_when_zero && v < 0.0) v = 0.0;
      else v = std::clamp(v, row.min_val, row.max_val);
      *row.dbl_val = std::round(v * 1000.0) / 1000.0;
    }
    if (row.on_change) row.on_change();
  }
}

float GetSliderNormalized(const SettingRow& row) {
  if (row.is_int_slider && row.int_val) {
    return static_cast<float>(
        std::clamp((*row.int_val - row.min_val) / (row.max_val - row.min_val), 0.0, 1.0));
  }
  if (row.dbl_val) {
    double v = *row.dbl_val;
    if (row.show_preset_when_neg && v < 0.0) return 0.0f;
    return static_cast<float>(std::clamp((v - row.min_val) / (row.max_val - row.min_val), 0.0, 1.0));
  }
  return 0.0f;
}

void SetSliderFromNormalized(SettingRow& row, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  const double raw = row.min_val + (row.max_val - row.min_val) * static_cast<double>(t);
  const double snapped = std::round(raw / row.step) * row.step;
  if (row.is_int_slider && row.int_val) {
    *row.int_val = std::clamp(static_cast<int>(std::round(snapped)),
                              static_cast<int>(row.min_val), static_cast<int>(row.max_val));
  } else if (row.dbl_val) {
    if (row.show_preset_when_neg && snapped < 0.0) {
      *row.dbl_val = -1.0;
    } else {
      *row.dbl_val = std::clamp(std::round(snapped * 1000.0) / 1000.0, row.min_val, row.max_val);
    }
  }
  if (row.on_change) row.on_change();
}

void DrawSetupSidePanel(const RenderContext& rc, const D2D1_RECT_F& r,
                        const LauncherConfig&, const DumpStatus& dump, const GpuInfo& gpu) {
  auto* b_card = MakeBrush(rc.rt, theme::kCardBg);
  auto* b_rim = MakeBrush(rc.rt, theme::kBorderDim);
  auto* b_red = MakeBrush(rc.rt, theme::kCrimsonBright);
  auto* b_txt = MakeBrush(rc.rt, theme::kTextPrimary);
  auto* b_sub = MakeBrush(rc.rt, theme::kTextSecondary);
  auto* b_good = MakeBrush(rc.rt, theme::kGood);
  auto* b_bad = MakeBrush(rc.rt, theme::kBad);
  auto* b_warn = MakeBrush(rc.rt, theme::kWarn);

  rc.rt->FillRectangle(r, b_card);
  rc.rt->DrawRectangle(r, b_rim, 1.0f);
  rc.rt->FillRectangle(D2D1::RectF(r.left, r.top, r.right, r.top + 3.0f), b_red);

  float y = r.top + 14.0f;
  const float lx = r.left + 14.0f;
  const float rx = r.right - 14.0f;

  rc.rt->DrawText(L"GAME DUMP CHECKLIST", 19, rc.fmt_section, D2D1::RectF(lx, y, rx, y + 22), b_txt);
  y += 26.0f;

  for (const auto& f : dump.files) {
    std::wstring name = Utf8ToWide(f.name);
    std::wstring right = f.exists ? FmtSize(f.size_bytes) : L"MISSING";
    rc.rt->DrawText(name.c_str(), static_cast<UINT32>(name.size()), rc.fmt_small,
                    D2D1::RectF(lx + 14, y, rx - 70, y + 20), f.exists ? b_txt : b_bad);
    rc.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(lx + 4, y + 9), 4, 4),
                       f.exists ? b_good : b_bad);
    D2D1_RECT_F rr = D2D1::RectF(rx - 80, y, rx, y + 20);
    rc.fmt_small->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    rc.rt->DrawText(right.c_str(), static_cast<UINT32>(right.size()), rc.fmt_small, rr,
                    f.exists ? b_sub : b_bad);
    rc.fmt_small->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    y += 22.0f;
  }

  y += 14.0f;
  rc.rt->DrawLine(D2D1::Point2F(lx, y), D2D1::Point2F(rx, y), b_rim, 1.0f);
  y += 14.0f;
  rc.rt->DrawText(L"SHADER PRE-COMPILE", 18, rc.fmt_section, D2D1::RectF(lx, y, rx, y + 22), b_txt);
  y += 26.0f;

  std::wstring recipe_txt = dump.recipe_present ? L"Manifest: Ready (n09_xsh_recipe.bin)"
                                                : L"Manifest: Not Found";
  rc.rt->DrawText(recipe_txt.c_str(), static_cast<UINT32>(recipe_txt.size()), rc.fmt_small,
                  D2D1::RectF(lx, y, rx, y + 20), dump.recipe_present ? b_good : b_warn);
  y += 22.0f;

  std::wstring xsh_txt = dump.xsh_present
                             ? (L"Cached Shaders: " + std::to_wstring(dump.xsh_shader_count) +
                                L" (" + FmtSize(dump.xsh_bytes) + L")")
                             : L"Cached Shaders: Will build on launch";
  rc.rt->DrawText(xsh_txt.c_str(), static_cast<UINT32>(xsh_txt.size()), rc.fmt_small,
                  D2D1::RectF(lx, y, rx, y + 20), dump.xsh_present ? b_txt : b_sub);
  y += 22.0f;

  std::wstring pso_txt = L"PSOs: RTV " + std::to_wstring(dump.rtv_psos) + L"  ROV " +
                         std::to_wstring(dump.rov_psos) + L"  FBO " +
                         std::to_wstring(dump.fbo_psos) + L"  FSI " +
                         std::to_wstring(dump.fsi_psos);
  rc.rt->DrawText(pso_txt.c_str(), static_cast<UINT32>(pso_txt.size()), rc.fmt_small,
                  D2D1::RectF(lx, y, rx, y + 20), b_sub);
  y += 30.0f;

  rc.rt->DrawLine(D2D1::Point2F(lx, y), D2D1::Point2F(rx, y), b_rim, 1.0f);
  y += 14.0f;
  rc.rt->DrawText(L"DETECTED HARDWARE", 17, rc.fmt_section, D2D1::RectF(lx, y, rx, y + 22), b_txt);
  y += 24.0f;
  std::wstring gpu_line = gpu.detected
                              ? (gpu.name + L" (" + std::to_wstring(gpu.vram_mb) + L" MB)")
                              : L"No hardware GPU detected";
  rc.rt->DrawText(gpu_line.c_str(), static_cast<UINT32>(gpu_line.size()), rc.fmt_small,
                  D2D1::RectF(lx, y, rx, y + 40), b_sub);

  b_card->Release(); b_rim->Release(); b_red->Release();
  b_txt->Release(); b_sub->Release(); b_good->Release(); b_bad->Release(); b_warn->Release();
}

void DrawControlsSidePanel(const RenderContext& rc, const D2D1_RECT_F& r,
                           const LauncherConfig& cfg, const LiveGamepadState& pad) {
  auto* b_card = MakeBrush(rc.rt, theme::kCardBg);
  auto* b_rim = MakeBrush(rc.rt, theme::kBorderDim);
  auto* b_grid = MakeBrush(rc.rt, theme::Hex(0x2D3340, 0.8f));
  auto* b_red = MakeBrush(rc.rt, theme::kCurveSteer);
  auto* b_grn = MakeBrush(rc.rt, theme::kCurveThrottle);
  auto* b_amb = MakeBrush(rc.rt, theme::kCurveBrake);
  auto* b_txt = MakeBrush(rc.rt, theme::kTextPrimary);
  auto* b_sub = MakeBrush(rc.rt, theme::kTextSecondary);

  rc.rt->FillRectangle(r, b_card);
  rc.rt->DrawRectangle(r, b_rim, 1.0f);
  rc.rt->FillRectangle(D2D1::RectF(r.left, r.top, r.right, r.top + 3.0f), b_red);

  const float lx = r.left + 16.0f;
  const float rx = r.right - 16.0f;
  float y = r.top + 14.0f;
  rc.rt->DrawText(L"RESPONSE CURVES", 15, rc.fmt_section, D2D1::RectF(lx, y, rx, y + 22), b_txt);
  y += 28.0f;

  // Square-ish graph area
  const float g_h = std::min(220.0f, (r.bottom - y) * 0.56f);
  const D2D1_RECT_F g = D2D1::RectF(lx, y, rx, y + g_h);
  auto* b_gbg = MakeBrush(rc.rt, theme::kPanelBgDeep);
  rc.rt->FillRectangle(g, b_gbg);
  b_gbg->Release();
  for (int i = 0; i <= 4; ++i) {
    const float t = i * 0.25f;
    const float gx = g.left + t * (g.right - g.left);
    const float gy = g.bottom - t * (g.bottom - g.top);
    rc.rt->DrawLine(D2D1::Point2F(gx, g.top), D2D1::Point2F(gx, g.bottom), b_grid, 1.0f);
    rc.rt->DrawLine(D2D1::Point2F(g.left, gy), D2D1::Point2F(g.right, gy), b_grid, 1.0f);
  }
  // Diagonal 1:1 reference line
  rc.rt->DrawLine(D2D1::Point2F(g.left, g.bottom), D2D1::Point2F(g.right, g.top), b_rim, 1.0f);

  auto draw_curve = [&](int axis, ID2D1Brush* brush) {
    constexpr int kSteps = 48;
    D2D1_POINT_2F prev{};
    for (int i = 0; i <= kSteps; ++i) {
      float rx_in = static_cast<float>(i) / kSteps;
      float ry_out = EvaluateDrivingCurve(cfg, axis, rx_in);
      D2D1_POINT_2F pt = D2D1::Point2F(g.left + rx_in * (g.right - g.left),
                                       g.bottom - ry_out * (g.bottom - g.top));
      if (i > 0) rc.rt->DrawLine(prev, pt, brush, 2.2f);
      prev = pt;
    }
  };
  draw_curve(1, b_grn);
  draw_curve(2, b_amb);
  draw_curve(0, b_red);

  // Live SDL3 gamepad dot markers
  if (pad.connected) {
    auto plot_dot = [&](int axis, float raw, ID2D1Brush* br) {
      float out = EvaluateDrivingCurve(cfg, axis, raw);
      float cx = g.left + raw * (g.right - g.left);
      float cy = g.bottom - out * (g.bottom - g.top);
      rc.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 4.5f, 4.5f), br);
    };
    plot_dot(0, std::fabs(pad.lx), b_red);
    plot_dot(1, pad.rt, b_grn);
    plot_dot(2, pad.lt, b_amb);
  }

  y = g.bottom + 14.0f;
  // Legend
  auto legend = [&](const wchar_t* name, ID2D1Brush* br, float x_off) {
    rc.rt->FillRectangle(D2D1::RectF(lx + x_off, y + 6, lx + x_off + 12, y + 9), br);
    rc.rt->DrawText(name, static_cast<UINT32>(wcslen(name)), rc.fmt_small,
                    D2D1::RectF(lx + x_off + 16, y, lx + x_off + 95, y + 20), b_sub);
  };
  legend(L"STEER", b_red, 0.0f);
  legend(L"GAS", b_grn, 78.0f);
  legend(L"BRAKE", b_amb, 142.0f);

  y += 28.0f;
  rc.rt->DrawLine(D2D1::Point2F(lx, y), D2D1::Point2F(rx, y), b_rim, 1.0f);
  y += 12.0f;

  // Live controller readout meters
  std::wstring pad_header;
  if (pad.connected) {
    pad_header = pad.name.empty() ? L"LIVE: CONTROLLER" : (L"LIVE: " + pad.name);
    if (pad_header.size() > 30) pad_header = pad_header.substr(0, 27) + L"...";
  } else {
    pad_header = L"LIVE CONTROLLER (NONE)";
  }
  rc.rt->DrawText(pad_header.c_str(), static_cast<UINT32>(pad_header.size()), rc.fmt_section,
                  D2D1::RectF(lx, y, rx, y + 20), pad.connected ? b_grn : b_sub);
  y += 26.0f;

  auto meter = [&](const wchar_t* lbl, float raw, int axis, ID2D1Brush* br) {
    float shaped = EvaluateDrivingCurve(cfg, axis, std::fabs(raw));
    rc.rt->DrawText(lbl, static_cast<UINT32>(wcslen(lbl)), rc.fmt_small,
                    D2D1::RectF(lx, y, lx + 56, y + 18), b_sub);
    D2D1_RECT_F bar = D2D1::RectF(lx + 58, y + 4, rx - 46, y + 14);
    rc.rt->FillRectangle(bar, b_grid);
    rc.rt->FillRectangle(D2D1::RectF(bar.left, bar.top,
                                     bar.left + (bar.right - bar.left) * shaped, bar.bottom),
                         br);
    std::wstring pct = std::to_wstring(static_cast<int>(std::round(shaped * 100.0f))) + L"%";
    rc.rt->DrawText(pct.c_str(), static_cast<UINT32>(pct.size()), rc.fmt_small,
                    D2D1::RectF(rx - 40, y, rx, y + 18), b_txt);
    y += 24.0f;
  };
  meter(L"STEER", pad.lx, 0, b_red);
  meter(L"GAS", pad.rt, 1, b_grn);
  meter(L"BRAKE", pad.lt, 2, b_amb);

  b_card->Release(); b_rim->Release(); b_grid->Release();
  b_red->Release(); b_grn->Release(); b_amb->Release();
  b_txt->Release(); b_sub->Release();
}

void DrawAiSidePanel(const RenderContext& rc, const D2D1_RECT_F& r,
                     const LauncherConfig& cfg) {
  auto* b_card = MakeBrush(rc.rt, theme::kCardBg);
  auto* b_rim = MakeBrush(rc.rt, theme::kBorderDim);
  auto* b_red = MakeBrush(rc.rt, theme::kCrimsonBright);
  auto* b_txt = MakeBrush(rc.rt, theme::kTextPrimary);
  auto* b_sub = MakeBrush(rc.rt, theme::kTextSecondary);
  auto* b_good = MakeBrush(rc.rt, theme::kGood);
  auto* b_warn = MakeBrush(rc.rt, theme::kWarn);
  auto* b_deep = MakeBrush(rc.rt, theme::kPanelBgDeep);

  rc.rt->FillRectangle(r, b_card);
  rc.rt->DrawRectangle(r, b_rim, 1.0f);
  rc.rt->FillRectangle(D2D1::RectF(r.left, r.top, r.right, r.top + 3.0f), b_red);

  const float lx = r.left + 16.0f;
  const float rx = r.right - 16.0f;
  float y = r.top + 14.0f;
  rc.rt->DrawText(L"AI OVERHAUL STATUS", 18, rc.fmt_section, D2D1::RectF(lx, y, rx, y + 22), b_txt);
  y += 30.0f;

  const bool is_stock = (cfg.ai_preset == "stock");
  const bool is_sim = (cfg.ai_preset == "simulation");
  std::wstring badge = is_stock ? L"STOCK RETAIL" : (is_sim ? L"SIMULATION" : L"ENHANCED");
  D2D1_RECT_F br = D2D1::RectF(lx, y, rx, y + 34.0f);
  rc.rt->FillRectangle(br, b_deep);
  rc.rt->DrawRectangle(br, is_stock ? b_warn : b_red, 1.2f);
  rc.rt->DrawText(badge.c_str(), static_cast<UINT32>(badge.size()), rc.fmt_tab, br,
                  is_stock ? b_warn : b_good);
  y += 46.0f;

  auto kv = [&](const wchar_t* k, const wchar_t* v, ID2D1Brush* vbr) {
    rc.rt->DrawText(k, static_cast<UINT32>(wcslen(k)), rc.fmt_small,
                    D2D1::RectF(lx, y, lx + 128, y + 20), b_sub);
    rc.fmt_small->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    rc.rt->DrawText(v, static_cast<UINT32>(wcslen(v)), rc.fmt_small,
                    D2D1::RectF(lx + 110, y, rx, y + 20), vbr);
    rc.fmt_small->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    y += 22.0f;
  };

  const wchar_t* rb_txt = (is_stock || cfg.ai_rubber_banding == "stock") ? L"STOCK"
                          : (cfg.ai_rubber_banding == "mild")            ? L"MILD (+-2.5%)"
                                                                         : L"OFF";
  ID2D1Brush* rb_br = (is_stock || cfg.ai_rubber_banding == "stock") ? b_warn : b_good;
  kv(L"SpeedComp", rb_txt, rb_br);

  const bool fair_on = !is_stock && cfg.ai_fair_physics;
  const wchar_t* wear_txt = !fair_on ? L"Retail / 68.75% Floor"
                          : is_sim   ? L"3x Rate / 45% Floor"
                                     : L"2x Rate / 55% Floor";
  kv(L"AI Tire Wear", wear_txt, fair_on ? b_good : b_sub);

  const wchar_t* diff_txt = !fair_on ? L"Retail Uncapped"
                          : is_sim   ? L"Fair Cap <= 1.03x"
                                     : L"Soft Cap <= 1.08x";
  kv(L"Difficulty Scaling", diff_txt, fair_on ? b_good : b_sub);

  y += 10.0f;
  rc.rt->DrawLine(D2D1::Point2F(lx, y), D2D1::Point2F(rx, y), b_rim, 1.0f);
  y += 14.0f;
  rc.rt->DrawText(L"ACTIVE MODULES", 14, rc.fmt_section, D2D1::RectF(lx, y, rx, y + 22), b_txt);
  y += 26.0f;

  auto phase_item = [&](const wchar_t* name, bool on) {
    rc.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(lx + 4, y + 8), 4, 4), on ? b_good : b_sub);
    rc.rt->DrawText(name, static_cast<UINT32>(wcslen(name)), rc.fmt_small,
                    D2D1::RectF(lx + 14, y, rx, y + 20), on ? b_txt : b_sub);
    y += 22.0f;
  };
  phase_item(L"Phase 1: Bug Fixes & Threat Scan", !is_stock && cfg.ai_bugfixes);
  phase_item(L"Phase 2: Racecraft & Drafting", !is_stock && cfg.ai_racecraft);
  phase_item(L"Phase 3: Controls, Caution & Spins", !is_stock && cfg.ai_controls);
  phase_item(L"Phase 4: Fair Physics & Tire Wear", fair_on);
  phase_item(L"Phase 5: Pit Strategy & Mistakes", !is_stock && cfg.ai_strategy);

  y += 14.0f;
  rc.rt->DrawLine(D2D1::Point2F(lx, y), D2D1::Point2F(rx, y), b_rim, 1.0f);
  y += 14.0f;
  const wchar_t* note =
      L"Retail steering (sub_821D2F00), pathing, and race starts remain untouched for stability. "
      L"Choosing Stock (Retail) bypasses all 36 AI overhaul hooks via tail-call for exact Xbox 360 parity.";
  rc.rt->DrawText(note, static_cast<UINT32>(wcslen(note)), rc.fmt_small,
                  D2D1::RectF(lx, y, rx, r.bottom - 16), b_sub);

  b_card->Release(); b_rim->Release(); b_red->Release();
  b_txt->Release(); b_sub->Release(); b_good->Release(); b_warn->Release(); b_deep->Release();
}

void DrawProfileSidePanel(const RenderContext& rc, const D2D1_RECT_F& r,
                          const LauncherConfig& cfg) {
  auto* b_card = MakeBrush(rc.rt, theme::kCardBg);
  auto* b_rim = MakeBrush(rc.rt, theme::kBorderDim);
  auto* b_red = MakeBrush(rc.rt, theme::kCrimsonBright);
  auto* b_chrome = MakeBrush(rc.rt, theme::kChrome);
  auto* b_txt = MakeBrush(rc.rt, theme::kTextPrimary);
  auto* b_sub = MakeBrush(rc.rt, theme::kTextSecondary);
  auto* b_deep = MakeBrush(rc.rt, theme::kPanelBgDeep);

  rc.rt->FillRectangle(r, b_card);
  rc.rt->DrawRectangle(r, b_rim, 1.0f);
  rc.rt->FillRectangle(D2D1::RectF(r.left, r.top, r.right, r.top + 3.0f), b_red);

  const float lx = r.left + 16.0f;
  const float rx = r.right - 16.0f;
  float y = r.top + 14.0f;
  rc.rt->DrawText(L"DRIVER CARD PREVIEW", 19, rc.fmt_section, D2D1::RectF(lx, y, rx, y + 22), b_txt);
  y += 32.0f;

  // Xbox 360 gamer-card inspired banner
  D2D1_RECT_F card = D2D1::RectF(lx, y, rx, y + 128.0f);
  rc.rt->FillRectangle(card, b_deep);
  rc.rt->DrawRectangle(card, b_chrome, 1.2f);
  rc.rt->FillRectangle(D2D1::RectF(card.left, card.top, card.right, card.top + 26.0f), b_red);
  rc.rt->DrawText(L"EA SPORTS // DRIVER PROFILE", 27, rc.fmt_small,
                  D2D1::RectF(card.left + 10, card.top + 4, card.right - 10, card.top + 24), b_txt);

  D2D1_RECT_F av = D2D1::RectF(card.left + 12, card.top + 38, card.left + 90, card.top + 116);
  if (rc.avatar_bitmap) {
    rc.rt->DrawBitmap(rc.avatar_bitmap, av, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
  } else {
    auto* b_white = MakeBrush(rc.rt, theme::Hex(0xDCE1EB));
    rc.rt->FillRectangle(av, b_white);
    b_white->Release();
    rc.rt->DrawText(L"64x64", 5, rc.fmt_small,
                    D2D1::RectF(av.left + 20, av.top + 30, av.right, av.bottom), b_deep);
  }
  rc.rt->DrawRectangle(av, b_chrome, 1.5f);

  std::string disp = SanitizeGamertag(cfg.profile_name);
  std::wstring wname = disp.empty() ? L"User" : Utf8ToWide(disp);
  rc.rt->DrawText(wname.c_str(), static_cast<UINT32>(wname.size()), rc.fmt_title,
                  D2D1::RectF(av.right + 14, card.top + 46, card.right - 10, card.top + 86), b_txt);
  rc.rt->DrawText(L"Save folder unchanged", 21, rc.fmt_small,
                  D2D1::RectF(av.right + 14, card.top + 86, card.right - 10, card.top + 108), b_sub);

  y = card.bottom + 20.0f;
  const wchar_t* note =
      L"Your custom PNG/JPG/BMP image is center-cropped to 64x64 and injected into NASCAR 09's "
      L"gamerpic tile (XamReadTileToTexture), replacing the default solid white avatar shown in "
      L"Edit Driver Info.\n\nYour driver name overrides XamUserGetName & XamUserGetSigninInfo "
      L"without altering existing PROFILE-Save or Paint Booth car folders.";
  rc.rt->DrawText(note, static_cast<UINT32>(wcslen(note)), rc.fmt_small,
                  D2D1::RectF(lx, y, rx, r.bottom - 16), b_sub);

  b_card->Release(); b_rim->Release(); b_red->Release();
  b_chrome->Release(); b_txt->Release(); b_sub->Release(); b_deep->Release();
}

}  // namespace n09l
