// nascar09_launcher - Configuration, Round-Trip TOML Persistence, Dump Validation & DXGI Probe

#include "launcher_config.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>

namespace n09l {
namespace {

constexpr const char* kRequiredDumpFiles[] = {
    "default.xex",
    "qkl_boot.ast",
    "qkl_fe2ig.ast",
    "qkl_interface.ast",
    "qkl_misc.ast",
    "qkl_stream.ast",
    "storages.ast",
};

std::string Trim(std::string s) {
  const auto is_ws = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  size_t a = 0;
  while (a < s.size() && is_ws(static_cast<unsigned char>(s[a]))) ++a;
  size_t b = s.size();
  while (b > a && is_ws(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

std::string ToLower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string StripTomlComment(const std::string& line) {
  bool in_dq = false;
  bool in_sq = false;
  bool esc = false;
  for (size_t i = 0; i < line.size(); ++i) {
    char c = line[i];
    if (in_dq) {
      if (esc) {
        esc = false;
      } else if (c == '\\') {
        esc = true;
      } else if (c == '"') {
        in_dq = false;
      }
    } else if (in_sq) {
      if (c == '\'') in_sq = false;
    } else {
      if (c == '"') in_dq = true;
      else if (c == '\'') in_sq = true;
      else if (c == '#') return line.substr(0, i);
    }
  }
  return line;
}

std::string ParseTomlString(const std::string& raw) {
  std::string s = Trim(raw);
  if (s.size() >= 2 && s.front() == '\'' && s.back() == '\'') {
    return s.substr(1, s.size() - 2);
  }
  if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
    std::string out;
    out.reserve(s.size() - 2);
    for (size_t i = 1; i + 1 < s.size(); ++i) {
      if (s[i] == '\\' && i + 2 < s.size()) {
        char next = s[++i];
        switch (next) {
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          default: out.push_back(next); break;
        }
      } else {
        out.push_back(s[i]);
      }
    }
    return out;
  }
  return s;
}

std::string QuoteTomlString(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (char c : s) {
    switch (c) {
      case '\\': out += "\\\\"; break;
      case '"':  out += "\\\""; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:   out.push_back(c); break;
    }
  }
  out.push_back('"');
  return out;
}

bool ParseBool(const std::string& raw, bool fallback) {
  const std::string l = ToLower(Trim(raw));
  if (l == "true" || l == "1") return true;
  if (l == "false" || l == "0") return false;
  return fallback;
}

int ParseInt(const std::string& raw, int fallback) {
  try {
    return std::stoi(Trim(raw));
  } catch (...) {
    return fallback;
  }
}

double ParseDouble(const std::string& raw, double fallback) {
  try {
    return std::stod(Trim(raw));
  } catch (...) {
    return fallback;
  }
}

std::string FmtDouble(double v) {
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(3) << v;
  std::string s = oss.str();
  while (s.size() > 1 && s.back() == '0' && s[s.size() - 2] != '.') s.pop_back();
  return s;
}

uint32_t CountXpsoRecords(const std::filesystem::path& path, uint32_t rec_sz) {
  std::error_code ec;
  const auto sz = std::filesystem::file_size(path, ec);
  if (ec || sz < 12) return 0;
  return static_cast<uint32_t>((sz - 12) / rec_sz);
}

uint32_t CountXshShaders(const std::filesystem::path& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f.is_open()) return 0;
  uint8_t hdr[8];
  if (!f.read(reinterpret_cast<char*>(hdr), 8)) return 0;
  uint32_t magic = static_cast<uint32_t>(hdr[0]) | (static_cast<uint32_t>(hdr[1]) << 8) |
                   (static_cast<uint32_t>(hdr[2]) << 16) | (static_cast<uint32_t>(hdr[3]) << 24);
  if (magic != 0x48534558u) return 0;
  uint32_t count = 0;
  while (true) {
    uint8_t shdr[12];
    if (!f.read(reinterpret_cast<char*>(shdr), 12)) break;
    uint32_t flags = static_cast<uint32_t>(shdr[8]) | (static_cast<uint32_t>(shdr[9]) << 8) |
                     (static_cast<uint32_t>(shdr[10]) << 16) |
                     (static_cast<uint32_t>(shdr[11]) << 24);
    uint32_t dw = flags & 0x7FFFFFFFu;
    if (dw > 0xFFFFu) break;
    f.seekg(static_cast<std::streamoff>(dw) * 4, std::ios::cur);
    if (!f.good()) break;
    ++count;
  }
  return count;
}

bool AtomicWriteFile(const std::filesystem::path& dst, const std::string& content,
                     std::string& error_out) {
  const std::filesystem::path tmp = dst.wstring() + L".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      error_out = "Failed to open temporary file for writing.";
      return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    if (!out.good()) {
      error_out = "I/O error writing configuration file.";
      return false;
    }
  }
  if (!MoveFileExW(tmp.c_str(), dst.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    error_out = "Failed to replace configuration file.";
    return false;
  }
  return true;
}

}  // namespace

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return {};
  const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (len <= 0) return {};
  std::wstring w(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), len);
  return w;
}

std::string WideToUtf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                      nullptr, nullptr);
  if (len <= 0) return {};
  std::string s(static_cast<size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), len, nullptr,
                      nullptr);
  return s;
}

std::string SanitizeGamertag(const std::string& raw) {
  std::string out;
  out.reserve(16);
  for (char ch : raw) {
    unsigned char c = static_cast<unsigned char>(ch);
    if (c >= 0x20u && c <= 0x7Eu) out.push_back(static_cast<char>(c));
  }
  out = Trim(out);
  if (out.size() > 15u) out.resize(15u);
  return out;
}

std::filesystem::path GetExeDir() {
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0) return {};
    if (len < buf.size() - 1) {
      buf.resize(len);
      return std::filesystem::path(buf).parent_path();
    }
    buf.resize(buf.size() * 2);
  }
}

std::filesystem::path GetTomlPath(const std::filesystem::path& exe_dir) {
  return exe_dir / "nascar09.toml";
}

std::filesystem::path GetIniPath(const std::filesystem::path& exe_dir) {
  return exe_dir / "nascar09_launcher.ini";
}

std::filesystem::path ResolveEffectiveUserRoot(const LauncherConfig& cfg,
                                               const std::filesystem::path& exe_dir) {
  if (!cfg.user_root.empty()) {
    return std::filesystem::path(Utf8ToWide(cfg.user_root));
  }
  return exe_dir / "user";
}

void ResetAllToDefaults(LauncherConfig& cfg, bool keep_paths) {
  const std::string gr = cfg.game_root;
  const std::string ur = cfg.user_root;
  const std::string ov = cfg.game_vfs_overlay;
  const bool col = cfg.close_on_launch;
  const auto extra = cfg.extra_toml;
  cfg = LauncherConfig{};
  if (keep_paths) {
    cfg.game_root = gr;
    cfg.user_root = ur;
    cfg.game_vfs_overlay = ov;
    cfg.close_on_launch = col;
  }
  cfg.extra_toml = extra;
}

void ResetTabToDefaults(LauncherConfig& cfg, int tab_index) {
  const LauncherConfig def;
  switch (tab_index) {
    case 0:  // Setup (keep game_root so user doesn't lose dump path accidentally)
      cfg.user_root = def.user_root;
      cfg.game_vfs_overlay = def.game_vfs_overlay;
      cfg.close_on_launch = def.close_on_launch;
      break;
    case 1:  // Graphics
      cfg.gpu_driver = def.gpu_driver;
      cfg.d3d12_rt_path = def.d3d12_rt_path;
      cfg.vulkan_rt_path = def.vulkan_rt_path;
      cfg.window_mode = def.window_mode;
      cfg.window_width = def.window_width;
      cfg.window_height = def.window_height;
      cfg.monitor = def.monitor;
      cfg.aspect_ratio = def.aspect_ratio;
      cfg.resolution_scale = def.resolution_scale;
      cfg.native_2x_msaa = def.native_2x_msaa;
      cfg.anisotropic_override = def.anisotropic_override;
      cfg.render_fps = def.render_fps;
      cfg.ui_60fps = def.ui_60fps;
      cfg.vsync = def.vsync;
      cfg.allow_tearing = def.allow_tearing;
      cfg.frame_limit = def.frame_limit;
      cfg.readback_resolve = def.readback_resolve;
      cfg.targeted_hdr_readback = def.targeted_hdr_readback;
      cfg.hdr_lum_stabilize = def.hdr_lum_stabilize;
      cfg.swap_post_effect = def.swap_post_effect;
      cfg.vertex_math = def.vertex_math;
      cfg.texture_fetch = def.texture_fetch;
      cfg.async_shader_compilation = def.async_shader_compilation;
      break;
    case 2:  // Controls
      cfg.input_preset = def.input_preset;
      cfg.force_wheel_mode = def.force_wheel_mode;
      cfg.steering_linearity = def.steering_linearity;
      cfg.steering_deadzone = def.steering_deadzone;
      cfg.steering_saturation = def.steering_saturation;
      cfg.steering_sensitivity = def.steering_sensitivity;
      cfg.steering_gain = def.steering_gain;
      cfg.steering_damping = def.steering_damping;
      cfg.throttle_linearity = def.throttle_linearity;
      cfg.throttle_deadzone = def.throttle_deadzone;
      cfg.throttle_saturation = def.throttle_saturation;
      cfg.throttle_sensitivity = def.throttle_sensitivity;
      cfg.throttle_damping = def.throttle_damping;
      cfg.brake_linearity = def.brake_linearity;
      cfg.brake_deadzone = def.brake_deadzone;
      cfg.brake_saturation = def.brake_saturation;
      cfg.brake_sensitivity = def.brake_sensitivity;
      cfg.brake_damping = def.brake_damping;
      cfg.vibration = def.vibration;
      cfg.vibration_scale = def.vibration_scale;
      cfg.background_input = def.background_input;
      cfg.shared_pads = def.shared_pads;
      cfg.mnk_mode = def.mnk_mode;
      break;
    case 3:  // AI
      cfg.ai_preset = def.ai_preset;
      cfg.ai_rubber_banding = def.ai_rubber_banding;
      cfg.ai_bugfixes = def.ai_bugfixes;
      cfg.ai_racecraft = def.ai_racecraft;
      cfg.ai_controls = def.ai_controls;
      cfg.ai_fair_physics = def.ai_fair_physics;
      cfg.ai_strategy = def.ai_strategy;
      break;
    case 4:  // Audio
      cfg.apu_gain = def.apu_gain;
      cfg.apu_mute = def.apu_mute;
      cfg.apu_mute_unfocused = def.apu_mute_unfocused;
      cfg.apu_force_stereo = def.apu_force_stereo;
      cfg.apu_center = def.apu_center;
      cfg.apu_surround = def.apu_surround;
      cfg.apu_lfe = def.apu_lfe;
      cfg.apu_peak_limit = def.apu_peak_limit;
      cfg.apu_max_queued_frames = def.apu_max_queued_frames;
      break;
    case 5:  // Profile
      cfg.profile_name = def.profile_name;
      cfg.profile_avatar = def.profile_avatar;
      cfg.user_language = def.user_language;
      cfg.user_country = def.user_country;
      break;
    case 6:  // Advanced
      cfg.native_crt_math = def.native_crt_math;
      cfg.native_inflate = def.native_inflate;
      cfg.native_vp6 = def.native_vp6;
      cfg.native_rwac_dsp = def.native_rwac_dsp;
      cfg.spin_pauses = def.spin_pauses;
      cfg.smart_frame_wait = def.smart_frame_wait;
      cfg.native_threading = def.native_threading;
      cfg.native_job_sync = def.native_job_sync;
      cfg.apt_quit_menu = def.apt_quit_menu;
      cfg.shader_precompile = def.shader_precompile;
      cfg.cursor_timeout = def.cursor_timeout;
      cfg.log_level = def.log_level;
      cfg.log_console = def.log_console;
      cfg.perf_gpu_timing = def.perf_gpu_timing;
      break;
    default:
      break;
  }
}

bool LoadConfig(LauncherConfig& cfg, const std::filesystem::path& exe_dir) {
  cfg = LauncherConfig{};
  bool loaded_toml = false;

  // Read launcher-only preferences (nascar09_launcher.ini)
  {
    std::ifstream ini(GetIniPath(exe_dir));
    std::string line;
    while (std::getline(ini, line)) {
      line = Trim(line);
      if (line.empty() || line[0] == '#' || line[0] == ';') continue;
      size_t eq = line.find('=');
      if (eq == std::string::npos) continue;
      std::string k = ToLower(Trim(line.substr(0, eq)));
      std::string v = Trim(line.substr(eq + 1));
      if (k == "close_on_launch") cfg.close_on_launch = ParseBool(v, true);
      else if (k == "last_game_root" && cfg.game_root.empty()) cfg.game_root = v;
    }
  }

  // Read nascar09.toml
  std::ifstream f(GetTomlPath(exe_dir));
  if (!f.is_open()) {
    return false;
  }
  loaded_toml = true;

  bool ui_fullscreen = true;
  bool ui_fullscreen_exclusive = false;
  bool has_ui_fs = false;
  bool has_ui_fse = false;

  std::string section;
  std::string line;
  while (std::getline(f, line)) {
    std::string clean = Trim(StripTomlComment(line));
    if (clean.empty()) continue;
    if (clean.front() == '[' && clean.back() == ']') {
      section = ToLower(Trim(clean.substr(1, clean.size() - 2)));
      continue;
    }
    size_t eq = clean.find('=');
    if (eq == std::string::npos) continue;
    std::string key = ToLower(Trim(clean.substr(0, eq)));
    std::string raw_val = Trim(clean.substr(eq + 1));

    bool handled = true;
    if (section == "app") {
      if (key == "user_root") cfg.user_root = ParseTomlString(raw_val);
      else handled = false;
    } else if (section == "title") {
      if (key == "game_root") cfg.game_root = ParseTomlString(raw_val);
      else if (key == "game_vfs_overlay") cfg.game_vfs_overlay = ParseTomlString(raw_val);
      else handled = false;
    } else if (section == "gpu") {
      if (key == "driver") cfg.gpu_driver = ToLower(ParseTomlString(raw_val));
      else if (key == "vsync") cfg.vsync = ParseBool(raw_val, cfg.vsync);
      else if (key == "frame_limit") cfg.frame_limit = ParseDouble(raw_val, cfg.frame_limit);
      else if (key == "resolution_scale_x") cfg.resolution_scale = std::clamp(ParseInt(raw_val, 1), 1, 3);
      else if (key == "resolution_scale_y") { /* mirrored with x */ }
      else if (key == "anisotropic_override") cfg.anisotropic_override = std::clamp(ParseInt(raw_val, 5), 0, 5);
      else handled = false;
    } else if (section == "gpu.d3d12") {
      if (key == "render_target_path") {
        std::string v = ToLower(ParseTomlString(raw_val));
        if (v == "rtv" || v == "rov") cfg.d3d12_rt_path = v;
      } else if (key == "allow_tearing") cfg.allow_tearing = ParseBool(raw_val, cfg.allow_tearing);
      else handled = false;
    } else if (section == "gpu.vulkan") {
      if (key == "render_target_path") {
        std::string v = ToLower(ParseTomlString(raw_val));
        if (v == "fbo" || v == "fsi") cfg.vulkan_rt_path = v;
      } else handled = false;
    } else if (section == "gpu.xenos") {
      if (key == "native_2x_msaa") cfg.native_2x_msaa = ParseBool(raw_val, cfg.native_2x_msaa);
      else if (key == "readback_resolve") cfg.readback_resolve = ToLower(ParseTomlString(raw_val));
      else if (key == "swap_post_effect") cfg.swap_post_effect = ToLower(ParseTomlString(raw_val));
      else if (key == "vertex_math") cfg.vertex_math = ToLower(ParseTomlString(raw_val));
      else if (key == "texture_fetch") cfg.texture_fetch = ToLower(ParseTomlString(raw_val));
      else if (key == "async_shader_compilation") cfg.async_shader_compilation = ParseBool(raw_val, cfg.async_shader_compilation);
      else handled = false;
    } else if (section == "ui") {
      if (key == "fullscreen") { ui_fullscreen = ParseBool(raw_val, true); has_ui_fs = true; }
      else if (key == "fullscreen_exclusive") { ui_fullscreen_exclusive = ParseBool(raw_val, false); has_ui_fse = true; }
      else if (key == "window_width") cfg.window_width = std::max(0, ParseInt(raw_val, cfg.window_width));
      else if (key == "window_height") cfg.window_height = std::max(0, ParseInt(raw_val, cfg.window_height));
      else if (key == "monitor") cfg.monitor = std::max(0, ParseInt(raw_val, 0));
      else if (key == "cursor_timeout") cfg.cursor_timeout = std::max(0.0, ParseDouble(raw_val, 0.0));
      else if (key == "aspect_ratio") { /* derived from nascar09.aspect_ratio on save */ }
      else handled = false;
    } else if (section == "apu") {
      if (key == "gain") cfg.apu_gain = std::clamp(ParseDouble(raw_val, 1.0), 0.0, 2.0);
      else if (key == "mute") cfg.apu_mute = ParseBool(raw_val, false);
      else if (key == "mute_unfocused") cfg.apu_mute_unfocused = ParseBool(raw_val, false);
      else if (key == "force_stereo") cfg.apu_force_stereo = ParseBool(raw_val, false);
      else if (key == "center") cfg.apu_center = std::clamp(ParseDouble(raw_val, 1.0), 0.0, 2.0);
      else if (key == "surround") cfg.apu_surround = std::clamp(ParseDouble(raw_val, 1.0), 0.0, 2.0);
      else if (key == "lfe") cfg.apu_lfe = std::clamp(ParseDouble(raw_val, 1.0), 0.0, 2.0);
      else if (key == "peak_limit") cfg.apu_peak_limit = std::clamp(ParseDouble(raw_val, 0.0), 0.0, 1.0);
      else if (key == "max_queued_frames") cfg.apu_max_queued_frames = std::clamp(ParseInt(raw_val, 8), 4, 16);
      else handled = false;
    } else if (section == "hid") {
      if (key == "vibration") cfg.vibration = ParseBool(raw_val, true);
      else if (key == "background_input") cfg.background_input = ParseBool(raw_val, false);
      else if (key == "shared_pads") cfg.shared_pads = ParseBool(raw_val, false);
      else if (key == "mnk_mode") cfg.mnk_mode = ParseBool(raw_val, false);
      else handled = false;
    } else if (section == "kernel") {
      if (key == "user_language") cfg.user_language = std::clamp(ParseInt(raw_val, 1), 1, 12);
      else if (key == "user_country") cfg.user_country = std::max(1, ParseInt(raw_val, 103));
      else handled = false;
    } else if (section == "log") {
      if (key == "level") cfg.log_level = ToLower(ParseTomlString(raw_val));
      else if (key == "console") cfg.log_console = ParseBool(raw_val, false);
      else handled = false;
    } else if (section == "perf") {
      if (key == "gpu_timing") cfg.perf_gpu_timing = ParseBool(raw_val, false);
      else handled = false;
    } else if (section == "nascar09") {
      if (key == "ai_bugfixes") cfg.ai_bugfixes = ParseBool(raw_val, true);
      else if (key == "ai_controls") cfg.ai_controls = ParseBool(raw_val, true);
      else if (key == "ai_fair_physics") cfg.ai_fair_physics = ParseBool(raw_val, true);
      else if (key == "ai_preset") cfg.ai_preset = ToLower(ParseTomlString(raw_val));
      else if (key == "ai_racecraft") cfg.ai_racecraft = ParseBool(raw_val, true);
      else if (key == "ai_rubber_banding") cfg.ai_rubber_banding = ToLower(ParseTomlString(raw_val));
      else if (key == "ai_strategy") cfg.ai_strategy = ParseBool(raw_val, true);
      else if (key == "native_crt_math") cfg.native_crt_math = ParseBool(raw_val, true);
      else if (key == "native_inflate") cfg.native_inflate = ParseBool(raw_val, true);
      else if (key == "native_vp6") cfg.native_vp6 = ParseBool(raw_val, true);
      else if (key == "native_rwac_dsp") cfg.native_rwac_dsp = ParseBool(raw_val, true);
      else if (key == "spin_pauses") cfg.spin_pauses = ParseBool(raw_val, true);
      else if (key == "smart_frame_wait") cfg.smart_frame_wait = ParseBool(raw_val, true);
      else if (key == "native_threading") cfg.native_threading = ParseBool(raw_val, true);
      else if (key == "native_job_sync") cfg.native_job_sync = ParseBool(raw_val, true);
      else if (key == "hdr_lum_stabilize") cfg.hdr_lum_stabilize = ParseBool(raw_val, true);
      else if (key == "targeted_hdr_readback") cfg.targeted_hdr_readback = ParseBool(raw_val, true);
      else if (key == "shader_precompile") cfg.shader_precompile = ParseBool(raw_val, true);
      else if (key == "render_fps") cfg.render_fps = std::clamp(ParseInt(raw_val, 60), 0, 1000);
      else if (key == "ui_60fps") cfg.ui_60fps = ParseBool(raw_val, true);
      else if (key == "apt_quit_menu") cfg.apt_quit_menu = ParseBool(raw_val, true);
      else if (key == "aspect_ratio") cfg.aspect_ratio = ParseTomlString(raw_val);
      else if (key == "input_preset") cfg.input_preset = ToLower(ParseTomlString(raw_val));
      else if (key == "force_wheel_mode") cfg.force_wheel_mode = ParseBool(raw_val, false);
      else if (key == "steering_linearity") cfg.steering_linearity = ParseDouble(raw_val, 0.0);
      else if (key == "steering_deadzone") cfg.steering_deadzone = ParseDouble(raw_val, -1.0);
      else if (key == "steering_saturation") cfg.steering_saturation = ParseDouble(raw_val, 0.0);
      else if (key == "steering_sensitivity") cfg.steering_sensitivity = ParseDouble(raw_val, 0.0);
      else if (key == "steering_gain") cfg.steering_gain = ParseDouble(raw_val, 0.0);
      else if (key == "steering_damping") cfg.steering_damping = ParseDouble(raw_val, -1.0);
      else if (key == "throttle_linearity") cfg.throttle_linearity = ParseDouble(raw_val, 0.0);
      else if (key == "throttle_deadzone") cfg.throttle_deadzone = ParseDouble(raw_val, -1.0);
      else if (key == "throttle_saturation") cfg.throttle_saturation = ParseDouble(raw_val, 0.0);
      else if (key == "throttle_sensitivity") cfg.throttle_sensitivity = ParseDouble(raw_val, 0.0);
      else if (key == "throttle_damping") cfg.throttle_damping = ParseDouble(raw_val, -1.0);
      else if (key == "brake_linearity") cfg.brake_linearity = ParseDouble(raw_val, 0.0);
      else if (key == "brake_deadzone") cfg.brake_deadzone = ParseDouble(raw_val, -1.0);
      else if (key == "brake_saturation") cfg.brake_saturation = ParseDouble(raw_val, 0.0);
      else if (key == "brake_sensitivity") cfg.brake_sensitivity = ParseDouble(raw_val, 0.0);
      else if (key == "brake_damping") cfg.brake_damping = ParseDouble(raw_val, -1.0);
      else if (key == "vibration_scale") cfg.vibration_scale = ParseDouble(raw_val, -1.0);
      else if (key == "profile_name") cfg.profile_name = SanitizeGamertag(ParseTomlString(raw_val));
      else if (key == "profile_avatar") cfg.profile_avatar = ParseTomlString(raw_val);
      else handled = false;
    } else {
      handled = false;
    }

    if (!handled) {
      cfg.extra_toml[section][key] = raw_val;
    }
  }

  if (has_ui_fs || has_ui_fse) {
    if (!ui_fullscreen) cfg.window_mode = 2;
    else if (ui_fullscreen_exclusive) cfg.window_mode = 1;
    else cfg.window_mode = 0;
  }
  return loaded_toml;
}

bool SaveConfig(const LauncherConfig& cfg, const std::filesystem::path& exe_dir,
                std::string& error_out) {
  auto emit_extra = [&](std::ostringstream& os, const std::string& sec) {
    auto it = cfg.extra_toml.find(sec);
    if (it == cfg.extra_toml.end()) return;
    for (const auto& [k, v] : it->second) {
      os << k << " = " << v << "\n";
    }
  };

  std::ostringstream os;
  os << "# Generated by NASCAR 09 Recompilation Launcher\n\n";

  if (!cfg.user_root.empty() || cfg.extra_toml.contains("app")) {
    os << "[app]\n";
    if (!cfg.user_root.empty()) os << "user_root = " << QuoteTomlString(cfg.user_root) << "\n";
    emit_extra(os, "app");
    os << "\n";
  }

  if (!cfg.game_root.empty() || !cfg.game_vfs_overlay.empty() || cfg.extra_toml.contains("title")) {
    os << "[title]\n";
    if (!cfg.game_root.empty()) os << "game_root = " << QuoteTomlString(cfg.game_root) << "\n";
    if (!cfg.game_vfs_overlay.empty()) {
      os << "game_vfs_overlay = " << QuoteTomlString(cfg.game_vfs_overlay) << "\n";
    }
    emit_extra(os, "title");
    os << "\n";
  }

  os << "[gpu]\n";
  os << "anisotropic_override = " << cfg.anisotropic_override << "\n";
  if (cfg.gpu_driver != "any") os << "driver = " << QuoteTomlString(cfg.gpu_driver) << "\n";
  os << "frame_limit = " << FmtDouble(cfg.frame_limit) << "\n";
  os << "resolution_scale_x = " << cfg.resolution_scale << "\n";
  os << "resolution_scale_y = " << cfg.resolution_scale << "\n";
  os << "vsync = " << (cfg.vsync ? "true" : "false") << "\n";
  emit_extra(os, "gpu");
  os << "\n";

  os << "[gpu.d3d12]\n";
  os << "allow_tearing = " << (cfg.allow_tearing ? "true" : "false") << "\n";
  os << "render_target_path = " << QuoteTomlString(cfg.d3d12_rt_path) << "\n";
  emit_extra(os, "gpu.d3d12");
  os << "\n";

  os << "[gpu.vulkan]\n";
  os << "render_target_path = " << QuoteTomlString(cfg.vulkan_rt_path) << "\n";
  emit_extra(os, "gpu.vulkan");
  os << "\n";

  os << "[gpu.xenos]\n";
  os << "async_shader_compilation = " << (cfg.async_shader_compilation ? "true" : "false") << "\n";
  os << "native_2x_msaa = " << (cfg.native_2x_msaa ? "true" : "false") << "\n";
  os << "readback_resolve = " << QuoteTomlString(cfg.readback_resolve) << "\n";
  os << "swap_post_effect = " << QuoteTomlString(cfg.swap_post_effect) << "\n";
  os << "texture_fetch = " << QuoteTomlString(cfg.texture_fetch) << "\n";
  os << "vertex_math = " << QuoteTomlString(cfg.vertex_math) << "\n";
  emit_extra(os, "gpu.xenos");
  os << "\n";

  os << "[ui]\n";
  os << "aspect_ratio = " << QuoteTomlString("stretch") << "\n";
  os << "cursor_timeout = " << FmtDouble(cfg.cursor_timeout) << "\n";
  os << "fullscreen = " << (cfg.window_mode != 2 ? "true" : "false") << "\n";
  os << "fullscreen_exclusive = " << (cfg.window_mode == 1 ? "true" : "false") << "\n";
  os << "monitor = " << cfg.monitor << "\n";
  if (cfg.window_mode == 2 && cfg.window_width > 0 && cfg.window_height > 0) {
    os << "window_width = " << cfg.window_width << "\n";
    os << "window_height = " << cfg.window_height << "\n";
  }
  emit_extra(os, "ui");
  os << "\n";

  os << "[apu]\n";
  os << "center = " << FmtDouble(cfg.apu_center) << "\n";
  os << "force_stereo = " << (cfg.apu_force_stereo ? "true" : "false") << "\n";
  os << "gain = " << FmtDouble(cfg.apu_gain) << "\n";
  os << "lfe = " << FmtDouble(cfg.apu_lfe) << "\n";
  os << "max_queued_frames = " << cfg.apu_max_queued_frames << "\n";
  os << "mute = " << (cfg.apu_mute ? "true" : "false") << "\n";
  os << "mute_unfocused = " << (cfg.apu_mute_unfocused ? "true" : "false") << "\n";
  os << "peak_limit = " << FmtDouble(cfg.apu_peak_limit) << "\n";
  os << "surround = " << FmtDouble(cfg.apu_surround) << "\n";
  emit_extra(os, "apu");
  os << "\n";

  os << "[hid]\n";
  os << "background_input = " << (cfg.background_input ? "true" : "false") << "\n";
  os << "mnk_mode = " << (cfg.mnk_mode ? "true" : "false") << "\n";
  os << "shared_pads = " << (cfg.shared_pads ? "true" : "false") << "\n";
  os << "vibration = " << (cfg.vibration ? "true" : "false") << "\n";
  emit_extra(os, "hid");
  os << "\n";

  os << "[kernel]\n";
  os << "user_country = " << cfg.user_country << "\n";
  os << "user_language = " << cfg.user_language << "\n";
  emit_extra(os, "kernel");
  os << "\n";

  os << "[log]\n";
  os << "console = " << (cfg.log_console ? "true" : "false") << "\n";
  os << "level = " << QuoteTomlString(cfg.log_level) << "\n";
  emit_extra(os, "log");
  os << "\n";

  os << "[perf]\n";
  os << "gpu_timing = " << (cfg.perf_gpu_timing ? "true" : "false") << "\n";
  emit_extra(os, "perf");
  os << "\n";

  os << "[nascar09]\n";
  os << "ai_bugfixes = " << (cfg.ai_bugfixes ? "true" : "false") << "\n";
  os << "ai_controls = " << (cfg.ai_controls ? "true" : "false") << "\n";
  os << "ai_fair_physics = " << (cfg.ai_fair_physics ? "true" : "false") << "\n";
  os << "ai_preset = " << QuoteTomlString(cfg.ai_preset) << "\n";
  os << "ai_racecraft = " << (cfg.ai_racecraft ? "true" : "false") << "\n";
  os << "ai_rubber_banding = " << QuoteTomlString(cfg.ai_rubber_banding) << "\n";
  os << "ai_strategy = " << (cfg.ai_strategy ? "true" : "false") << "\n";
  os << "apt_quit_menu = " << (cfg.apt_quit_menu ? "true" : "false") << "\n";
  os << "aspect_ratio = " << QuoteTomlString(cfg.aspect_ratio) << "\n";
  os << "brake_damping = " << FmtDouble(cfg.brake_damping) << "\n";
  os << "brake_deadzone = " << FmtDouble(cfg.brake_deadzone) << "\n";
  os << "brake_linearity = " << FmtDouble(cfg.brake_linearity) << "\n";
  os << "brake_saturation = " << FmtDouble(cfg.brake_saturation) << "\n";
  os << "brake_sensitivity = " << FmtDouble(cfg.brake_sensitivity) << "\n";
  os << "force_wheel_mode = " << (cfg.force_wheel_mode ? "true" : "false") << "\n";
  os << "hdr_lum_stabilize = " << (cfg.hdr_lum_stabilize ? "true" : "false") << "\n";
  os << "input_preset = " << QuoteTomlString(cfg.input_preset) << "\n";
  os << "native_crt_math = " << (cfg.native_crt_math ? "true" : "false") << "\n";
  os << "native_inflate = " << (cfg.native_inflate ? "true" : "false") << "\n";
  os << "native_job_sync = " << (cfg.native_job_sync ? "true" : "false") << "\n";
  os << "native_rwac_dsp = " << (cfg.native_rwac_dsp ? "true" : "false") << "\n";
  os << "native_threading = " << (cfg.native_threading ? "true" : "false") << "\n";
  os << "native_vp6 = " << (cfg.native_vp6 ? "true" : "false") << "\n";
  os << "profile_avatar = " << QuoteTomlString(cfg.profile_avatar) << "\n";
  os << "profile_name = " << QuoteTomlString(SanitizeGamertag(cfg.profile_name)) << "\n";
  os << "render_fps = " << cfg.render_fps << "\n";
  os << "shader_precompile = " << (cfg.shader_precompile ? "true" : "false") << "\n";
  os << "smart_frame_wait = " << (cfg.smart_frame_wait ? "true" : "false") << "\n";
  os << "spin_pauses = " << (cfg.spin_pauses ? "true" : "false") << "\n";
  os << "steering_damping = " << FmtDouble(cfg.steering_damping) << "\n";
  os << "steering_deadzone = " << FmtDouble(cfg.steering_deadzone) << "\n";
  os << "steering_gain = " << FmtDouble(cfg.steering_gain) << "\n";
  os << "steering_linearity = " << FmtDouble(cfg.steering_linearity) << "\n";
  os << "steering_saturation = " << FmtDouble(cfg.steering_saturation) << "\n";
  os << "steering_sensitivity = " << FmtDouble(cfg.steering_sensitivity) << "\n";
  os << "targeted_hdr_readback = " << (cfg.targeted_hdr_readback ? "true" : "false") << "\n";
  os << "throttle_damping = " << FmtDouble(cfg.throttle_damping) << "\n";
  os << "throttle_deadzone = " << FmtDouble(cfg.throttle_deadzone) << "\n";
  os << "throttle_linearity = " << FmtDouble(cfg.throttle_linearity) << "\n";
  os << "throttle_saturation = " << FmtDouble(cfg.throttle_saturation) << "\n";
  os << "throttle_sensitivity = " << FmtDouble(cfg.throttle_sensitivity) << "\n";
  os << "ui_60fps = " << (cfg.ui_60fps ? "true" : "false") << "\n";
  os << "vibration_scale = " << FmtDouble(cfg.vibration_scale) << "\n";
  emit_extra(os, "nascar09");
  os << "\n";

  // Emit any completely unknown sections verbatim.
  static const std::set<std::string> kKnown = {
      "app", "title", "gpu", "gpu.d3d12", "gpu.vulkan", "gpu.xenos",
      "ui", "apu", "hid", "kernel", "log", "perf", "nascar09",
  };
  for (const auto& [sec, kvs] : cfg.extra_toml) {
    if (kKnown.contains(sec) || kvs.empty()) continue;
    if (!sec.empty()) os << "[" << sec << "]\n";
    for (const auto& [k, v] : kvs) os << k << " = " << v << "\n";
    os << "\n";
  }

  if (!AtomicWriteFile(GetTomlPath(exe_dir), os.str(), error_out)) {
    return false;
  }

  // Write launcher-only preferences separately so nascar09.toml stays pure ReXGlue config.
  std::ostringstream ini;
  ini << "close_on_launch=" << (cfg.close_on_launch ? "1" : "0") << "\n";
  if (!cfg.game_root.empty()) {
    ini << "last_game_root=" << cfg.game_root << "\n";
  }
  std::string ini_err;
  (void)AtomicWriteFile(GetIniPath(exe_dir), ini.str(), ini_err);
  return true;
}

DumpStatus ValidateGameDump(const std::string& game_root_utf8,
                            const std::filesystem::path& exe_dir,
                            const std::filesystem::path& user_root) {
  DumpStatus st;
  std::filesystem::path root = Utf8ToWide(game_root_utf8);
  std::error_code ec;
  bool all_ok = !root.empty() && std::filesystem::is_directory(root, ec) && !ec;
  for (const char* name : kRequiredDumpFiles) {
    DumpFileCheck c{name, false, 0};
    if (all_ok || (!root.empty())) {
      std::filesystem::path fp = root / name;
      std::error_code fec;
      if (std::filesystem::is_regular_file(fp, fec) && !fec) {
        c.size_bytes = std::filesystem::file_size(fp, fec);
        c.exists = (!fec && c.size_bytes > 0);
      }
    }
    if (!c.exists) all_ok = false;
    st.files.push_back(c);
  }
  st.valid = all_ok;

  std::filesystem::path recipe = exe_dir / "shaders" / "n09_xsh_recipe.bin";
  st.recipe_present = std::filesystem::is_regular_file(recipe, ec) && !ec;

  std::filesystem::path share = user_root / "cache" / "shaders" / "shareable";
  std::filesystem::path xsh = share / "45410845.xsh";
  if (std::filesystem::is_regular_file(xsh, ec) && !ec) {
    st.xsh_present = true;
    st.xsh_bytes = std::filesystem::file_size(xsh, ec);
    st.xsh_shader_count = CountXshShaders(xsh);
  }
  st.rtv_psos = CountXpsoRecords(share / "45410845.rtv.d3d12.xpso", 76);
  st.rov_psos = CountXpsoRecords(share / "45410845.rov.d3d12.xpso", 76);
  st.fbo_psos = CountXpsoRecords(share / "45410845.fbo.vk.xpso", 68);
  st.fsi_psos = CountXpsoRecords(share / "45410845.fsi.vk.xpso", 68);
  return st;
}

GpuInfo QueryPrimaryGpu() {
  GpuInfo info;
  IDXGIFactory4* factory = nullptr;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) {
    return info;
  }
  IDXGIAdapter1* adapter = nullptr;
  for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
    DXGI_ADAPTER_DESC1 desc{};
    if (SUCCEEDED(adapter->GetDesc1(&desc))) {
      if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
        info.name = desc.Description;
        info.vram_mb = static_cast<uint64_t>(desc.DedicatedVideoMemory / (1024ULL * 1024ULL));
        info.detected = true;
        adapter->Release();
        break;
      }
    }
    adapter->Release();
  }
  factory->Release();
  return info;
}

AxisEffective GetEffectiveAxis(const LauncherConfig& cfg, int axis) {
  AxisEffective steer{1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, false};
  AxisEffective throt{1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, false};
  AxisEffective brake{1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, false};

  const std::string& p = cfg.input_preset;
  if (p == "gamepad_precision") {
    steer = {1.35f, 0.05f, 1.00f, 1.05f, 1.00f, 0.25f, true};
    throt = {1.15f, 0.02f, 0.96f, 1.00f, 1.00f, 0.20f, true};
    brake = {1.25f, 0.02f, 0.96f, 1.00f, 1.00f, 0.20f, true};
  } else if (p == "gamepad_smooth") {
    steer = {2.00f, 0.06f, 1.00f, 1.00f, 0.95f, 0.60f, true};
    throt = {1.40f, 0.03f, 0.98f, 1.00f, 1.00f, 0.50f, true};
    brake = {1.50f, 0.03f, 0.98f, 1.00f, 1.00f, 0.50f, true};
  } else if (p == "wheel_270") {
    steer = {1.00f, 0.01f, 1.00f, 1.000f, 1.00f, 1.00f, true};
    throt = {1.00f, 0.01f, 0.98f, 1.000f, 1.00f, 1.00f, true};
    brake = {1.10f, 0.02f, 0.95f, 1.000f, 1.00f, 1.00f, true};
  } else if (p == "wheel_540") {
    steer = {1.00f, 0.01f, 1.00f, 2.000f, 1.00f, 1.00f, true};
    throt = {1.00f, 0.01f, 0.98f, 1.000f, 1.00f, 1.00f, true};
    brake = {1.10f, 0.02f, 0.95f, 1.000f, 1.00f, 1.00f, true};
  } else if (p == "wheel_900") {
    steer = {1.00f, 0.01f, 1.00f, 3.333f, 1.00f, 1.00f, true};
    throt = {1.00f, 0.01f, 0.98f, 1.000f, 1.00f, 1.00f, true};
    brake = {1.10f, 0.02f, 0.95f, 1.000f, 1.00f, 1.00f, true};
  }

  auto apply = [](AxisEffective& a, double lin, double dz, double sat, double gain, double sens,
                  double damp) {
    if (lin > 0.0) { a.linearity = static_cast<float>(lin); a.active = true; }
    if (dz >= 0.0) { a.deadzone = std::clamp(static_cast<float>(dz), 0.0f, 0.5f); a.active = true; }
    if (sat > 0.0) { a.saturation = std::clamp(static_cast<float>(sat), 0.1f, 1.0f); a.active = true; }
    if (gain > 0.0) { a.gain = static_cast<float>(gain); a.active = true; }
    if (sens > 0.0) { a.sensitivity = static_cast<float>(sens); a.active = true; }
    if (damp >= 0.0) { a.damping = std::clamp(static_cast<float>(damp), 0.0f, 1.0f); a.active = true; }
  };

  if (axis == 0) {
    apply(steer, cfg.steering_linearity, cfg.steering_deadzone, cfg.steering_saturation,
          cfg.steering_gain, cfg.steering_sensitivity, cfg.steering_damping);
    return steer;
  }
  if (axis == 1) {
    apply(throt, cfg.throttle_linearity, cfg.throttle_deadzone, cfg.throttle_saturation,
          0.0, cfg.throttle_sensitivity, cfg.throttle_damping);
    return throt;
  }
  apply(brake, cfg.brake_linearity, cfg.brake_deadzone, cfg.brake_saturation,
        0.0, cfg.brake_sensitivity, cfg.brake_damping);
  return brake;
}

float EvaluateDrivingCurve(const LauncherConfig& cfg, int axis, float raw_in) {
  const AxisEffective t = GetEffectiveAxis(cfg, axis);
  float v = std::clamp(raw_in, 0.0f, 1.0f);
  const float dz = std::clamp(t.deadzone, 0.0f, 0.5f);
  const float sat = std::clamp(t.saturation, dz + 0.05f, 1.0f);
  if (v <= dz) {
    v = 0.0f;
  } else {
    v = std::clamp((v - dz) / (sat - dz), 0.0f, 1.0f);
  }
  if (axis == 0) {
    v = std::clamp(v * t.gain, 0.0f, 1.0f);
  }
  if (t.linearity != 1.0f && v > 0.0f) {
    v = std::pow(v, t.linearity);
  }
  return std::clamp(v * t.sensitivity, 0.0f, 1.0f);
}

bool ClearShaderCache(const std::filesystem::path& user_root, std::string& msg_out) {
  std::filesystem::path share = user_root / "cache" / "shaders" / "shareable";
  std::error_code ec;
  if (!std::filesystem::exists(share, ec)) {
    msg_out = "Shader cache is already empty.";
    return true;
  }
  size_t removed = 0;
  for (const auto& entry : std::filesystem::directory_iterator(share, ec)) {
    if (entry.is_regular_file()) {
      std::error_code rec;
      if (std::filesystem::remove(entry.path(), rec) && !rec) ++removed;
    }
  }
  msg_out = "Cleared " + std::to_string(removed) + " cached shader file(s).";
  return true;
}

}  // namespace n09l
