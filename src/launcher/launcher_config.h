// nascar09_launcher - Configuration, Round-Trip TOML Persistence, Dump Validation & DXGI Probe

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace n09l {

struct LauncherConfig {
  // 1. Setup
  std::string game_root;
  std::string user_root;
  std::string game_vfs_overlay;
  bool close_on_launch = true;

  // 2. Graphics
  std::string gpu_driver = "any";       // any, d3d12, vulkan
  std::string d3d12_rt_path = "rtv";    // rtv, rov
  std::string vulkan_rt_path = "fbo";   // fbo, fsi
  int window_mode = 0;                  // 0=Borderless Fullscreen, 1=Exclusive Fullscreen, 2=Windowed
  int window_width = 1280;
  int window_height = 720;
  int monitor = 0;
  std::string aspect_ratio = "auto";    // auto, 16:9, 16:10, 21:9, 32:9, 4:3, 3:2, 5:4
  int resolution_scale = 1;             // 1, 2, 3
  bool native_2x_msaa = true;
  int anisotropic_override = 5;         // 0=default, 1..5 -> 1x..16x
  int render_fps = 60;                  // 0=unlocked, 30, 60, 120, 144, 240
  bool ui_60fps = true;
  bool vsync = true;
  bool allow_tearing = true;
  double frame_limit = 0.0;
  std::string readback_resolve = "full";  // full, fast, some, none
  bool targeted_hdr_readback = true;
  bool hdr_lum_stabilize = true;
  std::string swap_post_effect = "none";  // none, fxaa, fxaa_extreme, cas, fsr
  std::string vertex_math = "fast";       // fast, precise
  std::string texture_fetch = "fast";     // fast, precise
  bool async_shader_compilation = true;

  // 3. Controls
  std::string input_preset = "gamepad_smooth";
  bool force_wheel_mode = false;
  double steering_linearity = 0.0;
  double steering_deadzone = -1.0;
  double steering_saturation = 0.0;
  double steering_sensitivity = 0.0;
  double steering_gain = 0.0;
  double steering_damping = -1.0;
  double throttle_linearity = 0.0;
  double throttle_deadzone = -1.0;
  double throttle_saturation = 0.0;
  double throttle_sensitivity = 0.0;
  double throttle_damping = -1.0;
  double brake_linearity = 0.0;
  double brake_deadzone = -1.0;
  double brake_saturation = 0.0;
  double brake_sensitivity = 0.0;
  double brake_damping = -1.0;
  bool vibration = true;
  double vibration_scale = -1.0;
  bool background_input = false;
  bool shared_pads = false;
  bool mnk_mode = false;

  // 4. AI
  std::string ai_preset = "enhanced";      // enhanced, simulation, stock
  std::string ai_rubber_banding = "off";   // off, mild, stock
  bool ai_bugfixes = true;
  bool ai_racecraft = true;
  bool ai_controls = true;
  bool ai_fair_physics = true;
  bool ai_strategy = true;

  // 5. Audio
  double apu_gain = 1.0;
  bool apu_mute = false;
  bool apu_mute_unfocused = false;
  bool apu_force_stereo = false;
  double apu_center = 1.0;
  double apu_surround = 1.0;
  double apu_lfe = 1.0;
  double apu_peak_limit = 0.0;
  int apu_max_queued_frames = 8;

  // 6. Profile
  std::string profile_name;
  std::string profile_avatar;
  int user_language = 1;
  int user_country = 103;

  // 7. Advanced
  bool native_crt_math = true;
  bool native_inflate = true;
  bool native_vp6 = true;
  bool native_rwac_dsp = true;
  bool spin_pauses = true;
  bool smart_frame_wait = true;
  bool native_threading = true;
  bool native_job_sync = true;
  bool apt_quit_menu = true;
  bool shader_precompile = true;
  double cursor_timeout = 0.0;
  std::string log_level = "info";
  bool log_console = false;
  bool perf_gpu_timing = false;

  // Preserved unknown TOML entries: section -> (key -> raw TOML value literal)
  std::map<std::string, std::map<std::string, std::string>> extra_toml;
};

struct DumpFileCheck {
  const char* name;
  bool exists = false;
  uint64_t size_bytes = 0;
};

struct DumpStatus {
  bool valid = false;
  std::vector<DumpFileCheck> files;
  bool recipe_present = false;
  bool xsh_present = false;
  uint64_t xsh_bytes = 0;
  uint32_t xsh_shader_count = 0;
  uint32_t rtv_psos = 0;
  uint32_t rov_psos = 0;
  uint32_t fbo_psos = 0;
  uint32_t fsi_psos = 0;
};

struct GpuInfo {
  std::wstring name = L"Unknown GPU";
  uint64_t vram_mb = 0;
  bool detected = false;
};

struct AxisEffective {
  float linearity = 1.0f;
  float deadzone = 0.0f;
  float saturation = 1.0f;
  float gain = 1.0f;
  float sensitivity = 1.0f;
  float damping = 1.0f;
  bool active = false;
};

std::filesystem::path GetExeDir();
std::filesystem::path GetTomlPath(const std::filesystem::path& exe_dir);
std::filesystem::path GetIniPath(const std::filesystem::path& exe_dir);
std::filesystem::path ResolveEffectiveUserRoot(const LauncherConfig& cfg,
                                               const std::filesystem::path& exe_dir);

void ResetAllToDefaults(LauncherConfig& cfg, bool keep_paths = true);
void ResetTabToDefaults(LauncherConfig& cfg, int tab_index);

bool LoadConfig(LauncherConfig& cfg, const std::filesystem::path& exe_dir);
bool SaveConfig(const LauncherConfig& cfg, const std::filesystem::path& exe_dir,
                std::string& error_out);

DumpStatus ValidateGameDump(const std::string& game_root_utf8,
                            const std::filesystem::path& exe_dir,
                            const std::filesystem::path& user_root);
GpuInfo QueryPrimaryGpu();

AxisEffective GetEffectiveAxis(const LauncherConfig& cfg, int axis);  // 0=steer, 1=throttle, 2=brake
float EvaluateDrivingCurve(const LauncherConfig& cfg, int axis, float raw_in);

std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& w);
std::string SanitizeGamertag(const std::string& raw);
bool ClearShaderCache(const std::filesystem::path& user_root, std::string& msg_out);

}  // namespace n09l
