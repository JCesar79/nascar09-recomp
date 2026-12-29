// nascar09_launcher - Standalone NASCAR 09 Setup & Settings Launcher (Win32 + Direct2D + SDL3)

#include "launcher_config.h"
#include "launcher_theme.h"
#include "launcher_widgets.h"
#include "../gpu/nvapi_profile.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <wincodec.h>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace n09l {
namespace {

constexpr const wchar_t* kTabNames[7] = {
    L"SETUP", L"GRAPHICS", L"CONTROLS", L"AI", L"AUDIO", L"PROFILE", L"ADVANCED",
};
constexpr int kTabCount = 7;
constexpr float kRowHeight = 42.0f;
constexpr float kSectionHeight = 32.0f;
constexpr float kHeaderH = 92.0f;
constexpr float kFooterH = 72.0f;

constexpr uint32_t kBtnSouth = 1u << 0;
constexpr uint32_t kBtnEast  = 1u << 1;
constexpr uint32_t kBtnWest  = 1u << 2;
constexpr uint32_t kBtnNorth = 1u << 3;
constexpr uint32_t kBtnLB    = 1u << 4;
constexpr uint32_t kBtnRB    = 1u << 5;
constexpr uint32_t kBtnStart = 1u << 6;
constexpr uint32_t kBtnUp    = 1u << 7;
constexpr uint32_t kBtnDown  = 1u << 8;
constexpr uint32_t kBtnLeft  = 1u << 9;
constexpr uint32_t kBtnRight = 1u << 10;

struct OpenGamepad {
  SDL_Gamepad* handle = nullptr;
  SDL_JoystickID id = 0;
  uint32_t prev_mask = 0;
};

theme::PadGlyphStyle MapSdlGlyphStyle(SDL_GamepadType t) noexcept {
  switch (t) {
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
      return theme::PadGlyphStyle::kPlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
      return theme::PadGlyphStyle::kNintendo;
    default:
      return theme::PadGlyphStyle::kXbox;
  }
}

uint32_t ReadGamepadMask(SDL_Gamepad* gp) noexcept {
  uint32_t m = 0;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_SOUTH))          m |= kBtnSouth;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_EAST))           m |= kBtnEast;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_WEST))           m |= kBtnWest;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_NORTH))          m |= kBtnNorth;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER))  m |= kBtnLB;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) m |= kBtnRB;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_START))          m |= kBtnStart;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_UP))        m |= kBtnUp;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_DOWN))      m |= kBtnDown;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_LEFT))      m |= kBtnLeft;
  if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_RIGHT))     m |= kBtnRight;
  return m;
}

std::wstring BrowseFolderDialog(HWND owner, const wchar_t* title) {
  std::wstring result;
  IFileOpenDialog* dlg = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&dlg)))) {
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(title);
    if (SUCCEEDED(dlg->Show(owner))) {
      IShellItem* item = nullptr;
      if (SUCCEEDED(dlg->GetResult(&item))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
          result = path;
          CoTaskMemFree(path);
        }
        item->Release();
      }
    }
    dlg->Release();
  }
  return result;
}

std::wstring BrowseImageDialog(HWND owner) {
  std::wstring result;
  IFileOpenDialog* dlg = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&dlg)))) {
    COMDLG_FILTERSPEC filters[2] = {
        {L"Images (*.png;*.jpg;*.jpeg;*.bmp)", L"*.png;*.jpg;*.jpeg;*.bmp"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, filters);
    dlg->SetTitle(L"Select Custom Gamerpic Avatar");
    if (SUCCEEDED(dlg->Show(owner))) {
      IShellItem* item = nullptr;
      if (SUCCEEDED(dlg->GetResult(&item))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
          result = path;
          CoTaskMemFree(path);
        }
        item->Release();
      }
    }
    dlg->Release();
  }
  return result;
}

ID2D1Bitmap* LoadWicAvatarBitmap(ID2D1RenderTarget* rt, const std::string& path_utf8,
                                 const std::filesystem::path& exe_dir) {
  if (!rt || path_utf8.empty()) return nullptr;
  std::filesystem::path p(Utf8ToWide(path_utf8));
  std::error_code ec;
  if (!p.is_absolute() && !exe_dir.empty()) {
    std::filesystem::path cand = exe_dir / p;
    if (std::filesystem::exists(cand, ec)) p = cand;
  }
  if (!std::filesystem::exists(p, ec)) return nullptr;

  IWICImagingFactory* factory = nullptr;
  IWICBitmapDecoder* decoder = nullptr;
  IWICBitmapFrameDecode* frame = nullptr;
  IWICBitmapClipper* clipper = nullptr;
  IWICBitmapScaler* scaler = nullptr;
  IWICFormatConverter* conv = nullptr;
  ID2D1Bitmap* bmp = nullptr;

  do {
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) break;
    if (FAILED(factory->CreateDecoderFromFilename(p.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, &decoder))) break;
    if (FAILED(decoder->GetFrame(0, &frame))) break;
    UINT sw = 0, sh = 0;
    if (FAILED(frame->GetSize(&sw, &sh)) || sw == 0 || sh == 0) break;
    UINT side = std::min(sw, sh);
    WICRect crop{static_cast<INT>((sw - side) / 2), static_cast<INT>((sh - side) / 2),
                 static_cast<INT>(side), static_cast<INT>(side)};
    if (FAILED(factory->CreateBitmapClipper(&clipper)) || FAILED(clipper->Initialize(frame, &crop))) break;
    if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(clipper, 128, 128, WICBitmapInterpolationModeFant))) break;
    if (FAILED(factory->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scaler, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) break;
    rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
  } while (false);

  if (conv) conv->Release();
  if (scaler) scaler->Release();
  if (clipper) clipper->Release();
  if (frame) frame->Release();
  if (decoder) decoder->Release();
  if (factory) factory->Release();
  return bmp;
}

class LauncherApp {
 public:
  HWND hwnd = nullptr;
  std::filesystem::path exe_dir;
  LauncherConfig cfg;
  DumpStatus dump;
  GpuInfo gpu;
  RenderContext rc;
  std::string loaded_avatar_path;

  int active_tab = 0;
  int selected_row = 1;  // index into rows (non-section)
  float scroll_y = 0.0f;
  float max_scroll = 0.0f;
  bool editing_text = false;
  bool dragging_slider = false;
  bool dirty = false;

  std::vector<SettingRow> rows;
  D2D1_RECT_F tab_rects[kTabCount]{};
  D2D1_RECT_F list_rect{};
  D2D1_RECT_F btn_save{};
  D2D1_RECT_F btn_reset{};
  D2D1_RECT_F btn_launch{};

  std::wstring toast;
  DWORD toast_expire = 0;
  bool toast_warn = false;

  LiveGamepadState pad{};
  std::vector<OpenGamepad> gamepads;
  SDL_JoystickID active_pad_id = 0;
  bool sdl_ready = false;
  DWORD nav_repeat_tick = 0;
  DWORD horiz_repeat_tick = 0;
  DWORD back_warn_tick = 0;
  float last_mouse_x = -1.0f;
  float last_mouse_y = -1.0f;

  IDWriteTextFormat* fmt_glyph = nullptr;
  IDWriteTextFormat* fmt_pill = nullptr;

  void OpenGamepadById(SDL_JoystickID id) {
    for (const auto& g : gamepads) {
      if (g.id == id) return;
    }
    SDL_Gamepad* gp = SDL_OpenGamepad(id);
    if (!gp) return;
    gamepads.push_back(OpenGamepad{gp, id, ReadGamepadMask(gp)});
    if (!pad.connected) {
      pad.connected = true;
      active_pad_id = id;
      pad.glyph_style = MapSdlGlyphStyle(SDL_GetGamepadType(gp));
      const char* nm = SDL_GetGamepadName(gp);
      pad.name = nm ? Utf8ToWide(nm) : L"Gamepad";
    }
  }

  void CloseGamepadById(SDL_JoystickID id) {
    for (auto it = gamepads.begin(); it != gamepads.end(); ++it) {
      if (it->id == id) {
        SDL_CloseGamepad(it->handle);
        gamepads.erase(it);
        break;
      }
    }
    if (gamepads.empty()) {
      pad.connected = false;
      pad.controller_mode = false;
      pad.name.clear();
      pad.lx = pad.lt = pad.rt = 0.0f;
      active_pad_id = 0;
    } else if (active_pad_id == id) {
      active_pad_id = gamepads.front().id;
      pad.glyph_style = MapSdlGlyphStyle(SDL_GetGamepadType(gamepads.front().handle));
      const char* nm = SDL_GetGamepadName(gamepads.front().handle);
      pad.name = nm ? Utf8ToWide(nm) : L"Gamepad";
    }
  }

  void InitSDLGamepad() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK)) return;
    sdl_ready = true;
    std::error_code ec;
    const auto db_path = exe_dir / "gamecontrollerdb.txt";
    if (std::filesystem::is_regular_file(db_path, ec)) {
      SDL_AddGamepadMappingsFromFile(db_path.string().c_str());
    }
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids) {
      for (int i = 0; i < count; ++i) OpenGamepadById(ids[i]);
      SDL_free(ids);
    }
  }

  void Init() {
    exe_dir = GetExeDir();
    LoadConfig(cfg, exe_dir);
    gpu = QueryPrimaryGpu();
    RefreshDump();
    RebuildRows();
    InitSDLGamepad();
  }

  void RefreshDump() {
    dump = ValidateGameDump(cfg.game_root, exe_dir, ResolveEffectiveUserRoot(cfg, exe_dir));
  }

  void ShowToast(const std::wstring& msg, bool warn = false, DWORD ms = 3200) {
    toast = msg;
    toast_warn = warn;
    toast_expire = GetTickCount() + ms;
  }

  void RebuildRows() {
    BuildTabRows(active_tab, cfg, rows, [this](int act_id) { HandleAction(act_id); });
    if (selected_row < 0 || selected_row >= static_cast<int>(rows.size()) ||
        rows[selected_row].kind == RowKind::kSection) {
      selected_row = FirstSelectableRow();
    }
    editing_text = false;
    dragging_slider = false;
  }

  int FirstSelectableRow() const {
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
      if (rows[i].kind != RowKind::kSection) return i;
    }
    return 0;
  }

  void MoveSelection(int dir) {
    if (rows.empty()) return;
    int idx = selected_row;
    for (int step = 0; step < static_cast<int>(rows.size()); ++step) {
      idx = (idx + dir + static_cast<int>(rows.size())) % static_cast<int>(rows.size());
      if (rows[idx].kind != RowKind::kSection) {
        selected_row = idx;
        editing_text = false;
        EnsureSelectedVisible();
        return;
      }
    }
  }

  void SwitchTab(int next_tab) {
    next_tab = (next_tab + kTabCount) % kTabCount;
    if (next_tab == active_tab) return;
    active_tab = next_tab;
    scroll_y = 0.0f;
    selected_row = 0;
    RebuildRows();
  }

  void EnsureSelectedVisible() {
    if (selected_row < 0 || selected_row >= static_cast<int>(rows.size())) return;
    float y = 0.0f;
    float sel_top = 0.0f, sel_bot = 0.0f;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
      float h = (rows[i].kind == RowKind::kSection) ? kSectionHeight : kRowHeight;
      if (i == selected_row) {
        sel_top = y;
        sel_bot = y + h;
        break;
      }
      y += h;
    }
    const float vis_h = std::max(1.0f, list_rect.bottom - list_rect.top);
    if (sel_top < scroll_y) scroll_y = sel_top;
    if (sel_bot > scroll_y + vis_h) scroll_y = sel_bot - vis_h;
    scroll_y = std::clamp(scroll_y, 0.0f, std::max(0.0f, max_scroll));
  }

  void HandleAction(int id) {
    switch (id) {
      case kActBrowseGameRoot: {
        std::wstring p = BrowseFolderDialog(hwnd, L"Select Extracted NASCAR 09 Game Files Folder");
        if (!p.empty()) {
          cfg.game_root = WideToUtf8(p);
          dirty = true;
          RefreshDump();
          ShowToast(dump.valid ? L"Valid NASCAR 09 game dump detected."
                               : L"Folder set (some required files are missing).",
                    !dump.valid);
        }
        break;
      }
      case kActBrowseUserRoot: {
        std::wstring p = BrowseFolderDialog(hwnd, L"Select Custom User Data Folder");
        if (!p.empty()) {
          cfg.user_root = WideToUtf8(p);
          dirty = true;
          RefreshDump();
        }
        break;
      }
      case kActBrowseOverlay: {
        std::wstring p = BrowseFolderDialog(hwnd, L"Select Mod / VFS Overlay Folder");
        if (!p.empty()) {
          cfg.game_vfs_overlay = WideToUtf8(p);
          dirty = true;
        }
        break;
      }
      case kActClearShaderCache: {
        std::string msg;
        ClearShaderCache(ResolveEffectiveUserRoot(cfg, exe_dir), msg);
        RefreshDump();
        ShowToast(Utf8ToWide(msg));
        break;
      }
      case kActOpenSaves: {
        auto p = ResolveEffectiveUserRoot(cfg, exe_dir);
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        ShellExecuteW(hwnd, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
      }
      case kActOpenLogs: {
        auto p = exe_dir / "logs";
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        ShellExecuteW(hwnd, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
      }
      case kActBrowseAvatar: {
        std::wstring p = BrowseImageDialog(hwnd);
        if (!p.empty()) {
          cfg.profile_avatar = WideToUtf8(p);
          dirty = true;
          ReloadAvatarBitmap();
          ShowToast(L"Custom avatar loaded.");
        }
        break;
      }
      case kActClearAvatar:
        cfg.profile_avatar.clear();
        dirty = true;
        ReloadAvatarBitmap();
        ShowToast(L"Avatar cleared.");
        break;
      case kActResetAll:
        ResetAllToDefaults(cfg, true);
        dirty = true;
        ReloadAvatarBitmap();
        RebuildRows();
        ShowToast(L"All settings reset to recommended defaults.");
        break;
      default:
        break;
    }
  }

  void DoSave() {
    std::string err;
    if (SaveConfig(cfg, exe_dir, err)) {
      dirty = false;
      ShowToast(L"Saved nascar09.toml");
    } else {
      ShowToast(Utf8ToWide(err), true);
    }
  }

  void DoResetTab() {
    ResetTabToDefaults(cfg, active_tab);
    dirty = true;
    ReloadAvatarBitmap();
    RebuildRows();
    ShowToast(std::wstring(kTabNames[active_tab]) + L" tab reset to defaults.");
  }

  void DoLaunch() {
    std::string err;
    if (!SaveConfig(cfg, exe_dir, err)) {
      ShowToast(Utf8ToWide(err), true);
      return;
    }
    dirty = false;
    RefreshDump();
    if (!dump.valid) {
      ShowToast(L"Cannot launch: select a valid NASCAR 09 game dump folder on SETUP.", true, 5000);
      SwitchTab(0);
      return;
    }

    const std::filesystem::path game_exe = exe_dir / "nascar09.exe";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(game_exe, ec)) {
      ShowToast(L"Cannot find nascar09.exe next to the launcher.", true, 5000);
      return;
    }

    std::wstring cmd = L"\"" + game_exe.wstring() + L"\" --game_data_root=\"" +
                       Utf8ToWide(cfg.game_root) + L"\" --config_file=\"" +
                       GetTomlPath(exe_dir).wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');

    (void)n09::EnsureNvidiaDrsProfile();

    if (CreateProcessW(game_exe.c_str(), cmd_buf.data(), nullptr, nullptr, FALSE, 0, nullptr,
                       exe_dir.c_str(), &si, &pi)) {
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
      if (cfg.close_on_launch) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
      } else {
        ShowToast(L"NASCAR 09 launched.");
      }
    } else {
      ShowToast(L"Failed to launch nascar09.exe (CreateProcess error).", true, 5000);
    }
  }

  void CreateResources() {
    if (!rc.d2d_factory) {
      D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &rc.d2d_factory);
    }
    if (!rc.dwrite) {
      DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                          reinterpret_cast<IUnknown**>(&rc.dwrite));
      auto mk_fmt = [&](IDWriteTextFormat** out, float size, DWRITE_FONT_WEIGHT w,
                        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (FAILED(rc.dwrite->CreateTextFormat(L"Bahnschrift", nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_SEMI_CONDENSED, size, L"en-us",
                                               out))) {
          rc.dwrite->CreateTextFormat(L"Segoe UI", nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", out);
        }
        if (*out) {
          (*out)->SetTextAlignment(align);
          (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
      };
      mk_fmt(&rc.fmt_title, 26.0f, DWRITE_FONT_WEIGHT_BOLD);
      mk_fmt(&rc.fmt_tab, 14.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
      mk_fmt(&rc.fmt_section, 13.0f, DWRITE_FONT_WEIGHT_BOLD);
      mk_fmt(&rc.fmt_row, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
      mk_fmt(&rc.fmt_value, 14.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
      mk_fmt(&rc.fmt_small, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
      mk_fmt(&rc.fmt_cta, 18.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
      mk_fmt(&fmt_glyph, 10.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
      mk_fmt(&fmt_pill, 8.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
      if (rc.fmt_small) rc.fmt_small->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    if (!rc.rt && hwnd) {
      RECT cr{};
      GetClientRect(hwnd, &cr);
      D2D1_SIZE_U sz = D2D1::SizeU(std::max<LONG>(1, cr.right), std::max<LONG>(1, cr.bottom));
      rc.d2d_factory->CreateHwndRenderTarget(
          D2D1::RenderTargetProperties(),
          D2D1::HwndRenderTargetProperties(hwnd, sz), &rc.rt);
      if (rc.rt) {
        rc.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        ReloadAvatarBitmap();
      }
    }
  }

  void DiscardRenderTarget() {
    if (rc.avatar_bitmap) { rc.avatar_bitmap->Release(); rc.avatar_bitmap = nullptr; }
    if (rc.rt) { rc.rt->Release(); rc.rt = nullptr; }
    loaded_avatar_path.clear();
  }

  void ReloadAvatarBitmap() {
    if (!rc.rt) return;
    if (loaded_avatar_path == cfg.profile_avatar) return;
    if (rc.avatar_bitmap) { rc.avatar_bitmap->Release(); rc.avatar_bitmap = nullptr; }
    loaded_avatar_path = cfg.profile_avatar;
    if (!cfg.profile_avatar.empty()) {
      rc.avatar_bitmap = LoadWicAvatarBitmap(rc.rt, cfg.profile_avatar, exe_dir);
    }
  }

  void ReleaseAll() {
    for (auto& g : gamepads) {
      if (g.handle) SDL_CloseGamepad(g.handle);
    }
    gamepads.clear();
    if (sdl_ready) {
      SDL_Quit();
      sdl_ready = false;
    }
    DiscardRenderTarget();
    if (fmt_glyph) { fmt_glyph->Release(); fmt_glyph = nullptr; }
    if (fmt_pill) { fmt_pill->Release(); fmt_pill = nullptr; }
    if (rc.fmt_title) rc.fmt_title->Release();
    if (rc.fmt_tab) rc.fmt_tab->Release();
    if (rc.fmt_section) rc.fmt_section->Release();
    if (rc.fmt_row) rc.fmt_row->Release();
    if (rc.fmt_value) rc.fmt_value->Release();
    if (rc.fmt_small) rc.fmt_small->Release();
    if (rc.fmt_cta) rc.fmt_cta->Release();
    if (rc.dwrite) rc.dwrite->Release();
    if (rc.d2d_factory) rc.d2d_factory->Release();
    rc = RenderContext{};
  }

  void PollGamepad() {
    if (!sdl_ready) return;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_EVENT_GAMEPAD_ADDED) {
        OpenGamepadById(ev.gdevice.which);
      } else if (ev.type == SDL_EVENT_GAMEPAD_REMOVED) {
        CloseGamepadById(ev.gdevice.which);
      }
    }

    pad.connected = !gamepads.empty();
    if (gamepads.empty()) return;

    const DWORD now = GetTickCount();
    const auto norm_stick = [](Sint16 v) noexcept {
      return std::clamp(static_cast<float>(v) / 32767.0f, -1.0f, 1.0f);
    };
    const auto norm_trig = [](Sint16 v) noexcept {
      return std::clamp(static_cast<float>(v) / 32767.0f, 0.0f, 1.0f);
    };

    bool updated_meters = false;
    for (size_t gi = 0; gi < gamepads.size(); ++gi) {
      OpenGamepad& g = gamepads[gi];
      if (!g.handle) continue;

      const float lx = norm_stick(SDL_GetGamepadAxis(g.handle, SDL_GAMEPAD_AXIS_LEFTX));
      const float ly = norm_stick(SDL_GetGamepadAxis(g.handle, SDL_GAMEPAD_AXIS_LEFTY));
      const float lt = norm_trig(SDL_GetGamepadAxis(g.handle, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
      const float rt = norm_trig(SDL_GetGamepadAxis(g.handle, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
      const uint32_t mask = ReadGamepadMask(g.handle);
      const uint32_t pressed = mask & ~g.prev_mask;
      g.prev_mask = mask;

      const bool has_activity = (pressed != 0) || (std::fabs(lx) > 0.35f) ||
                                (std::fabs(ly) > 0.35f) || (lt > 0.35f) || (rt > 0.35f);
      if (has_activity) {
        pad.controller_mode = true;
        if (active_pad_id != g.id) {
          active_pad_id = g.id;
          pad.glyph_style = MapSdlGlyphStyle(SDL_GetGamepadType(g.handle));
          const char* nm = SDL_GetGamepadName(g.handle);
          pad.name = nm ? Utf8ToWide(nm) : L"Gamepad";
        }
      }

      if (g.id == active_pad_id || (!updated_meters && gi == 0)) {
        pad.lx = lx;
        pad.lt = lt;
        pad.rt = rt;
        updated_meters = true;
      }

      if (!has_activity && !(mask & (kBtnUp | kBtnDown | kBtnLeft | kBtnRight))) continue;

      if (pressed & kBtnLB) SwitchTab(active_tab - 1);
      if (pressed & kBtnRB) SwitchTab(active_tab + 1);
      if (pressed & kBtnStart) {
        DoLaunch();
        return;
      }
      if (pressed & kBtnWest) DoResetTab();
      if (pressed & kBtnNorth) DoSave();
      if (pressed & kBtnSouth) {
        if (selected_row >= 0 && selected_row < static_cast<int>(rows.size())) {
          auto& r = rows[selected_row];
          if (r.kind == RowKind::kToggle || r.kind == RowKind::kCycler) {
            StepRow(r, 1);
            dirty = true;
          } else if (r.kind == RowKind::kAction && r.on_change) {
            r.on_change();
          } else if (r.kind == RowKind::kText) {
            editing_text = true;
          }
        }
      }
      if (pressed & kBtnEast) {
        if (editing_text) {
          editing_text = false;
          if (active_tab == 0) RefreshDump();
          if (active_tab == 5) ReloadAvatarBitmap();
        } else if (dirty) {
          if (now - back_warn_tick < 3000 && back_warn_tick != 0) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return;
          }
          back_warn_tick = now;
          ShowToast(L"Unsaved changes! Press Back/B again to exit.", true, 3000);
        } else {
          PostMessageW(hwnd, WM_CLOSE, 0, 0);
          return;
        }
      }

      // SDL3 LEFTY is negative = up, positive = down
      int vdir = 0;
      if ((mask & kBtnUp) || ly < -0.55f) vdir = -1;
      else if ((mask & kBtnDown) || ly > 0.55f) vdir = 1;
      if (vdir != 0) {
        const bool edge = (pressed & (kBtnUp | kBtnDown)) != 0;
        if (edge || now >= nav_repeat_tick) {
          MoveSelection(vdir);
          nav_repeat_tick = now + (edge ? 260 : 120);
        }
      }

      int hdir = 0;
      if ((mask & kBtnLeft) || lx < -0.55f) hdir = -1;
      else if ((mask & kBtnRight) || lx > 0.55f) hdir = 1;
      if (hdir != 0) {
        const bool edge = (pressed & (kBtnLeft | kBtnRight)) != 0;
        if (edge || now >= horiz_repeat_tick) {
          if (selected_row >= 0 && selected_row < static_cast<int>(rows.size())) {
            auto& r = rows[selected_row];
            if (r.kind == RowKind::kToggle || r.kind == RowKind::kCycler || r.kind == RowKind::kSlider) {
              StepRow(r, hdir);
              dirty = true;
            }
          }
          horiz_repeat_tick = now + (edge ? 240 : 75);
        }
      }
    }
  }

  void Render() {
    CreateResources();
    if (!rc.rt) return;

    rc.rt->BeginDraw();
    const D2D1_SIZE_F sz = rc.rt->GetSize();
    const float W = sz.width;
    const float H = sz.height;

    // 1. Carbon garage vertical gradient backdrop
    ID2D1GradientStopCollection* bg_stops = nullptr;
    D2D1_GRADIENT_STOP stops_bg[2] = {{0.0f, theme::kBgTop}, {1.0f, theme::kBgBottom}};
    rc.rt->CreateGradientStopCollection(stops_bg, 2, &bg_stops);
    ID2D1LinearGradientBrush* bg_brush = nullptr;
    rc.rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, H)),
        bg_stops, &bg_brush);
    rc.rt->FillRectangle(D2D1::RectF(0, 0, W, H), bg_brush);
    bg_brush->Release();
    bg_stops->Release();

    // Subtle crimson ambient top glow
    ID2D1GradientStopCollection* vig_stops = nullptr;
    D2D1_GRADIENT_STOP stops_v[2] = {{0.0f, theme::Hex(0x8A0D16, 0.28f)}, {1.0f, theme::Hex(0x000000, 0.0f)}};
    rc.rt->CreateGradientStopCollection(stops_v, 2, &vig_stops);
    ID2D1RadialGradientBrush* vig = nullptr;
    rc.rt->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(D2D1::Point2F(W * 0.18f, 36.0f), D2D1::Point2F(0, 0), W * 0.45f, 240.0f),
        vig_stops, &vig);
    rc.rt->FillRectangle(D2D1::RectF(0, 0, W, H), vig);
    vig->Release();
    vig_stops->Release();

    // Common brushes
    ID2D1SolidColorBrush* b_txt = nullptr;
    ID2D1SolidColorBrush* b_sub = nullptr;
    ID2D1SolidColorBrush* b_dim = nullptr;
    ID2D1SolidColorBrush* b_rim = nullptr;
    ID2D1SolidColorBrush* b_chrome = nullptr;
    ID2D1SolidColorBrush* b_red = nullptr;
    ID2D1SolidColorBrush* b_panel = nullptr;
    ID2D1SolidColorBrush* b_hex = nullptr;
    ID2D1SolidColorBrush* b_row_idle = nullptr;
    ID2D1SolidColorBrush* b_good = nullptr;
    ID2D1SolidColorBrush* b_warn = nullptr;
    ID2D1SolidColorBrush* b_bad = nullptr;
    rc.rt->CreateSolidColorBrush(theme::kTextPrimary, &b_txt);
    rc.rt->CreateSolidColorBrush(theme::kTextSecondary, &b_sub);
    rc.rt->CreateSolidColorBrush(theme::kTextDim, &b_dim);
    rc.rt->CreateSolidColorBrush(theme::kBorderDim, &b_rim);
    rc.rt->CreateSolidColorBrush(theme::kChrome, &b_chrome);
    rc.rt->CreateSolidColorBrush(theme::kCrimsonBright, &b_red);
    rc.rt->CreateSolidColorBrush(theme::kPanelBg, &b_panel);
    rc.rt->CreateSolidColorBrush(theme::Hex(0xFFFFFF, 0.035f), &b_hex);
    rc.rt->CreateSolidColorBrush(theme::kRowIdle, &b_row_idle);
    rc.rt->CreateSolidColorBrush(theme::kGood, &b_good);
    rc.rt->CreateSolidColorBrush(theme::kWarn, &b_warn);
    rc.rt->CreateSolidColorBrush(theme::kBad, &b_bad);

    // Crimson gloss linear brush helper
    auto make_crimson_gloss = [&](float y0, float y1) -> ID2D1LinearGradientBrush* {
      ID2D1GradientStopCollection* gs = nullptr;
      D2D1_GRADIENT_STOP st[3] = {
          {0.0f, theme::kCrimsonBright},
          {0.48f, theme::kCrimsonMid},
          {1.0f, theme::kCrimsonDark},
      };
      rc.rt->CreateGradientStopCollection(st, 3, &gs);
      ID2D1LinearGradientBrush* br = nullptr;
      rc.rt->CreateLinearGradientBrush(
          D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, y0), D2D1::Point2F(0, y1)), gs, &br);
      gs->Release();
      return br;
    };

    // 2. Top Header Brand Bar & Slanted NASCAR 09 Tabs
    rc.rt->FillRectangle(D2D1::RectF(0, 0, W, kHeaderH), b_panel);
    rc.rt->FillRectangle(D2D1::RectF(0, kHeaderH - 3.0f, W, kHeaderH), b_red);
    theme::DrawDiagonalHashes(rc.rt, b_red, 20.0f, 16.0f, 30.0f, 4, 9.0f, 3.2f, 10.0f);
    rc.rt->DrawText(L"NASCAR 09", 9, rc.fmt_title, D2D1::RectF(72, 10, 260, 46), b_txt);
    rc.rt->DrawText(L"STATIC RECOMPILATION // LAUNCHER", 32, rc.fmt_small,
                    D2D1::RectF(73, 40, 340, 58), b_sub);

    // Slanted Tabs
    const wchar_t* lb_lbl = L"LB";
    const wchar_t* rb_lbl = L"RB";
    const wchar_t* start_lbl = L"START";
    theme::GetShoulderLabels(pad.glyph_style, lb_lbl, rb_lbl, start_lbl);

    const float tab_w = pad.controller_mode
                            ? std::min(104.0f, (W - 420.0f) / kTabCount - 5.0f)
                            : std::min(112.0f, (W - 350.0f) / kTabCount - 5.0f);
    const float tab_h = 34.0f;
    const float tab_y = kHeaderH - tab_h - 8.0f;
    float tx = W - (kTabCount * (tab_w + 5.0f)) - (pad.controller_mode ? 64.0f : 28.0f);
    for (int i = 0; i < kTabCount; ++i) {
      D2D1_RECT_F tr = D2D1::RectF(tx, tab_y, tx + tab_w, tab_y + tab_h);
      tab_rects[i] = tr;
      if (i == active_tab) {
        auto* gloss = make_crimson_gloss(tr.top, tr.bottom);
        theme::FillSlantedRect(rc.rt, rc.d2d_factory, tr, theme::kTabSkew, gloss, b_chrome, 1.4f);
        gloss->Release();
      } else {
        theme::FillSlantedRect(rc.rt, rc.d2d_factory, tr, theme::kTabSkew, b_row_idle, b_rim, 1.0f);
      }
      rc.rt->DrawText(kTabNames[i], static_cast<UINT32>(wcslen(kTabNames[i])), rc.fmt_tab,
                      D2D1::RectF(tr.left + 6, tr.top, tr.right + 6, tr.bottom),
                      i == active_tab ? b_txt : b_sub);
      tx += tab_w + 5.0f;
    }
    if (pad.controller_mode) {
      const float pill_w = 22.0f;
      const float pill_y0 = tab_y + 9.0f;
      const float pill_y1 = tab_y + tab_h - 9.0f;
      const float lb_r = tab_rects[0].left - 6.0f;
      theme::DrawPillGlyph(rc.rt, fmt_pill, D2D1::RectF(lb_r - pill_w, pill_y0, lb_r, pill_y1), lb_lbl);
      const float rb_l = tab_rects[kTabCount - 1].right + theme::kTabSkew + 6.0f;
      theme::DrawPillGlyph(rc.rt, fmt_pill, D2D1::RectF(rb_l, pill_y0, rb_l + pill_w, pill_y1), rb_lbl);
    }

    // 3. Main Content Panel (Honeycomb mesh)
    const bool has_side = (active_tab == 0 || active_tab == 2 || active_tab == 3 || active_tab == 5);
    const float side_w = has_side ? std::min(340.0f, W * 0.30f) : 0.0f;
    const D2D1_RECT_F main_panel = D2D1::RectF(24.0f, kHeaderH + 16.0f,
                                               W - 24.0f - (has_side ? side_w + 14.0f : 0.0f),
                                               H - kFooterH - 16.0f);
    rc.rt->FillRectangle(main_panel, b_panel);
    theme::DrawHoneycombPattern(rc.rt, main_panel, 16.0f, b_hex);
    rc.rt->DrawRectangle(main_panel, b_rim, 1.0f);

    // Description strip at bottom of main panel (classic NASCAR 09!)
    const float desc_h = 54.0f;
    const D2D1_RECT_F desc_rect = D2D1::RectF(main_panel.left, main_panel.bottom - desc_h,
                                              main_panel.right, main_panel.bottom);
    auto* b_deep = new ID2D1SolidColorBrush*(nullptr);
    rc.rt->CreateSolidColorBrush(theme::kPanelBgDeep, b_deep);
    rc.rt->FillRectangle(desc_rect, *b_deep);
    rc.rt->DrawLine(D2D1::Point2F(desc_rect.left, desc_rect.top),
                    D2D1::Point2F(desc_rect.right, desc_rect.top), b_red, 2.0f);
    (*b_deep)->Release();
    delete b_deep;

    list_rect = D2D1::RectF(main_panel.left + 12.0f, main_panel.top + 10.0f,
                            main_panel.right - 12.0f, desc_rect.top - 10.0f);

    // Compute total scroll height
    float total_h = 0.0f;
    for (const auto& r : rows) total_h += (r.kind == RowKind::kSection) ? kSectionHeight : kRowHeight;
    max_scroll = std::max(0.0f, total_h - (list_rect.bottom - list_rect.top));
    scroll_y = std::clamp(scroll_y, 0.0f, max_scroll);

    rc.rt->PushAxisAlignedClip(list_rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    float ry = list_rect.top - scroll_y;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
      auto& r = rows[i];
      const float h = (r.kind == RowKind::kSection) ? kSectionHeight : kRowHeight;
      r.rect = D2D1::RectF(list_rect.left, ry, list_rect.right - (max_scroll > 0 ? 10.0f : 0.0f),
                           ry + h - 4.0f);
      if (r.rect.bottom >= list_rect.top - 4 && r.rect.top <= list_rect.bottom + 4) {
        if (r.kind == RowKind::kSection) {
          theme::DrawDiagonalHashes(rc.rt, b_red, r.rect.left + 2, r.rect.top + 8, 14.0f, 3, 6.0f, 2.0f, 5.0f);
          rc.rt->DrawText(r.label.c_str(), static_cast<UINT32>(r.label.size()), rc.fmt_section,
                          D2D1::RectF(r.rect.left + 28, r.rect.top, r.rect.right, r.rect.bottom), b_red);
          rc.rt->DrawLine(D2D1::Point2F(r.rect.left + 28, r.rect.bottom - 1),
                          D2D1::Point2F(r.rect.right, r.rect.bottom - 1), b_rim, 0.8f);
        } else {
          const bool sel = (i == selected_row);
          if (sel) {
            auto* gloss = make_crimson_gloss(r.rect.top, r.rect.bottom);
            rc.rt->FillRectangle(r.rect, gloss);
            gloss->Release();
            rc.rt->DrawRectangle(r.rect, b_chrome, 1.0f);
            theme::DrawChevron(rc.rt, rc.d2d_factory, r.rect.left + 14.0f,
                               (r.rect.top + r.rect.bottom) * 0.5f, 6.5f, b_txt);
          } else {
            rc.rt->FillRectangle(r.rect, b_row_idle);
          }

          const float mid_split = r.rect.left + (r.rect.right - r.rect.left) * 0.52f;
          rc.rt->DrawText(r.label.c_str(), static_cast<UINT32>(r.label.size()), rc.fmt_row,
                          D2D1::RectF(r.rect.left + 28.0f, r.rect.top, mid_split - 8.0f, r.rect.bottom),
                          sel ? b_txt : b_sub);

          r.ctrl_rect = D2D1::RectF(mid_split, r.rect.top + 5.0f, r.rect.right - 12.0f, r.rect.bottom - 5.0f);
          std::wstring val = FormatRowValue(r);

          if (r.kind == RowKind::kSlider) {
            D2D1_RECT_F track = D2D1::RectF(r.ctrl_rect.left, r.ctrl_rect.top + 11.0f,
                                            r.ctrl_rect.right - 78.0f, r.ctrl_rect.bottom - 11.0f);
            rc.rt->FillRectangle(track, b_rim);
            float norm = GetSliderNormalized(r);
            float fx = track.left + (track.right - track.left) * norm;
            rc.rt->FillRectangle(D2D1::RectF(track.left, track.top, fx, track.bottom),
                                 sel ? b_txt : b_red);
            rc.rt->FillRectangle(D2D1::RectF(fx - 3.0f, track.top - 4.0f, fx + 3.0f, track.bottom + 4.0f),
                                 b_chrome);
            rc.fmt_value->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            rc.rt->DrawText(val.c_str(), static_cast<UINT32>(val.size()), rc.fmt_value,
                            D2D1::RectF(track.right + 6.0f, r.ctrl_rect.top, r.ctrl_rect.right, r.ctrl_rect.bottom),
                            b_txt);
            rc.fmt_value->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
          } else if (r.kind == RowKind::kAction) {
            if (sel && pad.controller_mode) {
              theme::DrawFaceButtonGlyph(rc.rt, fmt_glyph, r.ctrl_rect.right - 154.0f,
                                         (r.ctrl_rect.top + r.ctrl_rect.bottom) * 0.5f, 9.0f,
                                         pad.glyph_style, theme::PadButton::kSouth);
            }
            theme::FillSlantedRect(rc.rt, rc.d2d_factory,
                                   D2D1::RectF(r.ctrl_rect.right - 138.0f, r.ctrl_rect.top + 1,
                                               r.ctrl_rect.right - 6.0f, r.ctrl_rect.bottom - 1),
                                   7.0f, sel ? b_txt : b_row_idle, b_chrome, 1.0f);
            rc.rt->DrawText(val.c_str(), static_cast<UINT32>(val.size()), rc.fmt_tab,
                            D2D1::RectF(r.ctrl_rect.right - 132.0f, r.ctrl_rect.top,
                                        r.ctrl_rect.right - 2.0f, r.ctrl_rect.bottom),
                            sel ? b_red : b_txt);
          } else if (r.kind == RowKind::kText) {
            ID2D1SolidColorBrush* box_br = nullptr;
            rc.rt->CreateSolidColorBrush(theme::kPanelBgDeep, &box_br);
            rc.rt->FillRectangle(r.ctrl_rect, box_br);
            box_br->Release();
            rc.rt->DrawRectangle(r.ctrl_rect, (sel && editing_text) ? b_txt : b_rim,
                                 (sel && editing_text) ? 1.6f : 1.0f);
            if (sel && editing_text && ((GetTickCount() / 500) & 1)) val.push_back(L'_');
            const float text_r_pad = (sel && pad.controller_mode) ? 28.0f : 8.0f;
            rc.fmt_value->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            rc.rt->DrawText(val.c_str(), static_cast<UINT32>(val.size()), rc.fmt_value,
                            D2D1::RectF(r.ctrl_rect.left + 8, r.ctrl_rect.top,
                                        r.ctrl_rect.right - text_r_pad, r.ctrl_rect.bottom),
                            b_txt);
            rc.fmt_value->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            if (sel && pad.controller_mode) {
              theme::DrawFaceButtonGlyph(
                  rc.rt, fmt_glyph, r.ctrl_rect.right - 15.0f,
                  (r.ctrl_rect.top + r.ctrl_rect.bottom) * 0.5f, 8.5f, pad.glyph_style,
                  editing_text ? theme::PadButton::kEast : theme::PadButton::kSouth);
            }
          } else {
            // Toggle or Cycler
            if (sel && pad.controller_mode && r.kind == RowKind::kToggle) {
              theme::DrawFaceButtonGlyph(rc.rt, fmt_glyph,
                                         (r.ctrl_rect.left + r.ctrl_rect.right) * 0.5f - 36.0f,
                                         (r.ctrl_rect.top + r.ctrl_rect.bottom) * 0.5f, 8.5f,
                                         pad.glyph_style, theme::PadButton::kSouth);
            }
            std::wstring decorated = (r.kind == RowKind::kCycler) ? (L"◄  " + val + L"  ►") : val;
            rc.rt->DrawText(decorated.c_str(), static_cast<UINT32>(decorated.size()), rc.fmt_value,
                            r.ctrl_rect,
                            (r.kind == RowKind::kToggle && r.bool_val)
                                ? (*r.bool_val ? b_good : b_sub)
                                : b_txt);
          }
        }
      }
      ry += h;
    }
    rc.rt->PopAxisAlignedClip();

    // Scrollbar indicator
    if (max_scroll > 0.0f) {
      float vis = list_rect.bottom - list_rect.top;
      float thumb_h = std::max(28.0f, vis * (vis / total_h));
      float thumb_y = list_rect.top + (vis - thumb_h) * (scroll_y / max_scroll);
      rc.rt->FillRectangle(D2D1::RectF(list_rect.right - 6, list_rect.top, list_rect.right - 1, list_rect.bottom), b_row_idle);
      rc.rt->FillRectangle(D2D1::RectF(list_rect.right - 6, thumb_y, list_rect.right - 1, thumb_y + thumb_h), b_red);
    }

    // Description text + VRAM warning if needed
    std::wstring desc = (selected_row >= 0 && selected_row < static_cast<int>(rows.size()))
                            ? rows[selected_row].description
                            : L"";
    bool vram_warn = (cfg.resolution_scale >= 3 && cfg.native_2x_msaa && gpu.detected && gpu.vram_mb <= 4608);
    if (active_tab == 1 && vram_warn) {
      desc = L"WARNING: 3x (4K) + Native 2x MSAA may stall on a 4 GB GPU. Disable Native 2x MSAA for 4K.";
    }
    rc.rt->DrawText(desc.c_str(), static_cast<UINT32>(desc.size()), rc.fmt_small,
                    D2D1::RectF(desc_rect.left + 14, desc_rect.top + 8, desc_rect.right - 14, desc_rect.bottom - 6),
                    (active_tab == 1 && vram_warn) ? b_warn : b_txt);

    // 4. Optional side panel
    if (has_side) {
      D2D1_RECT_F side_r = D2D1::RectF(main_panel.right + 14.0f, main_panel.top, W - 24.0f, main_panel.bottom);
      if (active_tab == 0) DrawSetupSidePanel(rc, side_r, cfg, dump, gpu);
      else if (active_tab == 2) DrawControlsSidePanel(rc, side_r, cfg, pad);
      else if (active_tab == 3) DrawAiSidePanel(rc, side_r, cfg);
      else if (active_tab == 5) DrawProfileSidePanel(rc, side_r, cfg);
    }

    // 5. Footer Action Bar
    D2D1_RECT_F footer = D2D1::RectF(0, H - kFooterH, W, H);
    rc.rt->FillRectangle(footer, b_panel);
    rc.rt->FillRectangle(D2D1::RectF(0, footer.top, W, footer.top + 2.0f), b_red);

    // Toast or live status pill on the left
    std::wstring status_line;
    ID2D1Brush* status_br = dump.valid ? b_good : b_warn;
    if (!toast.empty() && GetTickCount() < toast_expire) {
      status_line = toast;
      status_br = toast_warn ? b_warn : b_txt;
    } else {
      status_line = dump.valid ? L"DUMP READY" : L"SETUP REQUIRED";
      if (gpu.detected) {
        status_line += L"  |  " + gpu.name + L" (" + std::to_wstring(gpu.vram_mb) + L" MB)";
      }
      if (dirty) status_line += L"  |  UNSAVED CHANGES";
    }
    const float right_group_edge = pad.controller_mode ? (W - 532.0f) : (W - 490.0f);
    rc.rt->DrawText(status_line.c_str(), static_cast<UINT32>(status_line.size()), rc.fmt_row,
                    D2D1::RectF(24, footer.top + 8, right_group_edge, footer.top + 38), status_br);

    if (pad.controller_mode) {
      float hx = 24.0f;
      const float hy = footer.top + 52.0f;
      const float text_top = footer.top + 43.0f;
      const float text_bot = footer.bottom - 5.0f;
      auto draw_prompt = [&](theme::PadButton btn, const wchar_t* label, float lbl_w) {
        theme::DrawFaceButtonGlyph(rc.rt, fmt_glyph, hx + 8.5f, hy, 8.2f, pad.glyph_style, btn);
        hx += 21.0f;
        rc.rt->DrawText(label, static_cast<UINT32>(wcslen(label)), rc.fmt_small,
                        D2D1::RectF(hx, text_top, hx + lbl_w, text_bot), b_sub);
        hx += lbl_w + 6.0f;
      };
      draw_prompt(theme::PadButton::kDPad, L"Move", 36.0f);
      draw_prompt(theme::PadButton::kSouth, L"Select", 40.0f);
      draw_prompt(theme::PadButton::kEast, editing_text ? L"Done" : L"Back", 34.0f);
      draw_prompt(theme::PadButton::kWest, L"Reset", 38.0f);
      draw_prompt(theme::PadButton::kNorth, L"Save", 34.0f);
      theme::DrawPillGlyph(rc.rt, fmt_pill, D2D1::RectF(hx, hy - 7.5f, hx + 20.0f, hy + 7.5f), lb_lbl);
      hx += 22.0f;
      theme::DrawPillGlyph(rc.rt, fmt_pill, D2D1::RectF(hx, hy - 7.5f, hx + 20.0f, hy + 7.5f), rb_lbl);
      hx += 24.0f;
      rc.rt->DrawText(L"Tabs", 4, rc.fmt_small, D2D1::RectF(hx, text_top, hx + 34.0f, text_bot), b_sub);
    } else {
      const wchar_t* hints = L"Arrows: Navigate/Adjust   Enter: Toggle/Edit   Tab: Next Tab   Ctrl+S: Save";
      rc.rt->DrawText(hints, static_cast<UINT32>(wcslen(hints)), rc.fmt_small,
                      D2D1::RectF(24, footer.top + 44, right_group_edge, footer.bottom - 6), b_dim);
    }

    // Footer buttons (slanted!)
    if (pad.controller_mode) {
      btn_reset  = D2D1::RectF(W - 516, footer.top + 15, W - 388, footer.bottom - 15);
      btn_save   = D2D1::RectF(W - 376, footer.top + 15, W - 268, footer.bottom - 15);
      btn_launch = D2D1::RectF(W - 256, footer.top + 11, W - 28,  footer.bottom - 11);
    } else {
      btn_reset  = D2D1::RectF(W - 462, footer.top + 15, W - 344, footer.bottom - 15);
      btn_save   = D2D1::RectF(W - 332, footer.top + 15, W - 228, footer.bottom - 15);
      btn_launch = D2D1::RectF(W - 216, footer.top + 11, W - 28,  footer.bottom - 11);
    }

    theme::FillSlantedRect(rc.rt, rc.d2d_factory, btn_reset, theme::kBtnSkew, b_row_idle, b_rim, 1.0f);
    if (pad.controller_mode) {
      theme::DrawFaceButtonGlyph(rc.rt, fmt_glyph, btn_reset.left + 21.0f,
                                 (btn_reset.top + btn_reset.bottom) * 0.5f, 8.8f,
                                 pad.glyph_style, theme::PadButton::kWest);
      rc.rt->DrawText(L"RESET TAB", 9, rc.fmt_tab,
                      D2D1::RectF(btn_reset.left + 28, btn_reset.top, btn_reset.right + 4, btn_reset.bottom), b_sub);
    } else {
      rc.rt->DrawText(L"RESET TAB", 9, rc.fmt_tab,
                      D2D1::RectF(btn_reset.left + 6, btn_reset.top, btn_reset.right + 6, btn_reset.bottom), b_sub);
    }

    theme::FillSlantedRect(rc.rt, rc.d2d_factory, btn_save, theme::kBtnSkew, b_row_idle,
                           dirty ? b_warn : b_chrome, dirty ? 1.5f : 1.0f);
    if (pad.controller_mode) {
      theme::DrawFaceButtonGlyph(rc.rt, fmt_glyph, btn_save.left + 23.0f,
                                 (btn_save.top + btn_save.bottom) * 0.5f, 8.8f,
                                 pad.glyph_style, theme::PadButton::kNorth);
      rc.rt->DrawText(L"SAVE", 4, rc.fmt_tab,
                      D2D1::RectF(btn_save.left + 28, btn_save.top, btn_save.right + 4, btn_save.bottom),
                      dirty ? b_warn : b_txt);
    } else {
      rc.rt->DrawText(L"SAVE", 4, rc.fmt_tab,
                      D2D1::RectF(btn_save.left + 6, btn_save.top, btn_save.right + 6, btn_save.bottom),
                      dirty ? b_warn : b_txt);
    }

    auto* cta_gloss = make_crimson_gloss(btn_launch.top, btn_launch.bottom);
    theme::FillSlantedRect(rc.rt, rc.d2d_factory, btn_launch, theme::kBtnSkew, cta_gloss, b_chrome, 1.6f);
    cta_gloss->Release();
    if (pad.controller_mode) {
      const float pill_w = (pad.glyph_style == theme::PadGlyphStyle::kPlayStation) ? 54.0f
                           : (pad.glyph_style == theme::PadGlyphStyle::kNintendo)  ? 22.0f
                                                                                    : 44.0f;
      const float pill_cy = (btn_launch.top + btn_launch.bottom) * 0.5f;
      const float pill_l = btn_launch.left + 16.0f;
      theme::DrawPillGlyph(rc.rt, fmt_pill,
                           D2D1::RectF(pill_l, pill_cy - 10.0f, pill_l + pill_w, pill_cy + 10.0f),
                           start_lbl);
      rc.rt->DrawText(L"LAUNCH NASCAR 09", 16, rc.fmt_tab,
                      D2D1::RectF(pill_l + pill_w + 4.0f, btn_launch.top, btn_launch.right + 2.0f, btn_launch.bottom),
                      b_txt);
    } else {
      rc.rt->DrawText(L"LAUNCH NASCAR 09", 16, rc.fmt_cta,
                      D2D1::RectF(btn_launch.left + 6, btn_launch.top, btn_launch.right + 6, btn_launch.bottom), b_txt);
    }

    b_txt->Release(); b_sub->Release(); b_dim->Release(); b_rim->Release();
    b_chrome->Release(); b_red->Release(); b_panel->Release(); b_hex->Release();
    b_row_idle->Release(); b_good->Release(); b_warn->Release(); b_bad->Release();

    HRESULT hr = rc.rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
      DiscardRenderTarget();
    }
  }

  static bool HitRect(const D2D1_RECT_F& r, float x, float y, float skew = 0.0f) {
    return y >= r.top && y <= r.bottom && x >= r.left && x <= r.right + skew;
  }

  void OnMouseDown(float x, float y) {
    pad.controller_mode = false;
    editing_text = false;
    for (int i = 0; i < kTabCount; ++i) {
      if (HitRect(tab_rects[i], x, y, theme::kTabSkew)) {
        SwitchTab(i);
        return;
      }
    }
    if (HitRect(btn_reset, x, y, theme::kBtnSkew)) { DoResetTab(); return; }
    if (HitRect(btn_save, x, y, theme::kBtnSkew)) { DoSave(); return; }
    if (HitRect(btn_launch, x, y, theme::kBtnSkew)) { DoLaunch(); return; }

    if (HitRect(list_rect, x, y)) {
      for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        auto& r = rows[i];
        if (r.kind == RowKind::kSection) continue;
        if (HitRect(r.rect, x, y)) {
          selected_row = i;
          if (r.kind == RowKind::kToggle && HitRect(r.ctrl_rect, x, y)) {
            StepRow(r, 1); dirty = true;
          } else if (r.kind == RowKind::kCycler && HitRect(r.ctrl_rect, x, y)) {
            float mid = (r.ctrl_rect.left + r.ctrl_rect.right) * 0.5f;
            StepRow(r, x < mid ? -1 : 1);
            dirty = true;
          } else if (r.kind == RowKind::kSlider && HitRect(r.ctrl_rect, x, y)) {
            float track_l = r.ctrl_rect.left;
            float track_r = r.ctrl_rect.right - 78.0f;
            float t = (x - track_l) / std::max(1.0f, track_r - track_l);
            SetSliderFromNormalized(r, t);
            dragging_slider = true;
            dirty = true;
            SetCapture(hwnd);
          } else if (r.kind == RowKind::kText && HitRect(r.ctrl_rect, x, y)) {
            editing_text = true;
          } else if (r.kind == RowKind::kAction && r.on_change) {
            r.on_change();
          }
          return;
        }
      }
    }
  }

  void OnMouseMove(float x, float y) {
    if (!dragging_slider) {
      if (last_mouse_x >= 0.0f) {
        const float dx = x - last_mouse_x;
        const float dy = y - last_mouse_y;
        if (dx * dx + dy * dy > 256.0f) {
          pad.controller_mode = false;
          last_mouse_x = x;
          last_mouse_y = y;
        }
      } else {
        last_mouse_x = x;
        last_mouse_y = y;
      }
      return;
    }
    if (selected_row < 0 || selected_row >= static_cast<int>(rows.size())) return;
    auto& r = rows[selected_row];
    if (r.kind != RowKind::kSlider) return;
    float track_l = r.ctrl_rect.left;
    float track_r = r.ctrl_rect.right - 78.0f;
    SetSliderFromNormalized(r, (x - track_l) / std::max(1.0f, track_r - track_l));
    dirty = true;
  }

  void OnKeyDown(WPARAM vk) {
    pad.controller_mode = false;
    if (editing_text && selected_row >= 0 && selected_row < static_cast<int>(rows.size()) &&
        rows[selected_row].kind == RowKind::kText && rows[selected_row].str_val) {
      auto& s = *rows[selected_row].str_val;
      if (vk == VK_ESCAPE || vk == VK_RETURN) {
        editing_text = false;
        if (active_tab == 0) RefreshDump();
        if (active_tab == 5) ReloadAvatarBitmap();
      } else if (vk == VK_BACK && !s.empty()) {
        s.pop_back();
        dirty = true;
      } else if (vk == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        if (OpenClipboard(hwnd)) {
          if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const wchar_t* ws = static_cast<const wchar_t*>(GlobalLock(h))) {
              std::string paste = WideToUtf8(ws);
              for (char ch : paste) {
                unsigned char c = static_cast<unsigned char>(ch);
                if (c >= 0x20u && c <= 0x7Eu && s.size() < rows[selected_row].max_chars) {
                  s.push_back(static_cast<char>(c));
                }
              }
              dirty = true;
              GlobalUnlock(h);
            }
          }
          CloseClipboard();
        }
      }
      return;
    }

    if ((vk == 'S') && (GetKeyState(VK_CONTROL) & 0x8000)) { DoSave(); return; }
    switch (vk) {
      case VK_UP: MoveSelection(-1); break;
      case VK_DOWN: MoveSelection(1); break;
      case VK_LEFT:
        if (selected_row >= 0 && selected_row < static_cast<int>(rows.size())) {
          StepRow(rows[selected_row], -1); dirty = true;
        }
        break;
      case VK_RIGHT:
        if (selected_row >= 0 && selected_row < static_cast<int>(rows.size())) {
          StepRow(rows[selected_row], 1); dirty = true;
        }
        break;
      case VK_TAB:
        SwitchTab(active_tab + ((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1));
        break;
      case VK_RETURN:
      case VK_SPACE:
        if (selected_row >= 0 && selected_row < static_cast<int>(rows.size())) {
          auto& r = rows[selected_row];
          if (r.kind == RowKind::kToggle || r.kind == RowKind::kCycler) { StepRow(r, 1); dirty = true; }
          else if (r.kind == RowKind::kAction && r.on_change) r.on_change();
          else if (r.kind == RowKind::kText) editing_text = true;
        }
        break;
      case VK_ESCAPE:
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        break;
      default:
        break;
    }
  }

  void OnChar(wchar_t ch) {
    if (!editing_text || selected_row < 0 || selected_row >= static_cast<int>(rows.size())) return;
    auto& r = rows[selected_row];
    if (r.kind != RowKind::kText || !r.str_val) return;
    if (ch >= 0x20 && ch <= 0x7E && r.str_val->size() < r.max_chars) {
      r.str_val->push_back(static_cast<char>(ch));
      dirty = true;
    }
  }
};

LauncherApp* g_app = nullptr;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE:
      SetTimer(hwnd, 1, 16, nullptr);
      return 0;
    case WM_TIMER:
      if (g_app) {
        g_app->PollGamepad();
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_SIZE:
      if (g_app && g_app->rc.rt) {
        g_app->rc.rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
      }
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
      mmi->ptMinTrackSize.x = 1020;
      mmi->ptMinTrackSize.y = 660;
      return 0;
    }
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      BeginPaint(hwnd, &ps);
      if (g_app) g_app->Render();
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_LBUTTONDOWN:
      if (g_app) g_app->OnMouseDown(static_cast<float>(GET_X_LPARAM(lp)),
                                    static_cast<float>(GET_Y_LPARAM(lp)));
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_MOUSEMOVE:
      if (g_app) g_app->OnMouseMove(static_cast<float>(GET_X_LPARAM(lp)),
                                    static_cast<float>(GET_Y_LPARAM(lp)));
      return 0;
    case WM_LBUTTONUP:
      if (g_app && g_app->dragging_slider) {
        g_app->dragging_slider = false;
        ReleaseCapture();
      }
      return 0;
    case WM_MOUSEWHEEL:
      if (g_app) {
        float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / 120.0f;
        g_app->scroll_y = std::clamp(g_app->scroll_y - delta * 46.0f, 0.0f, g_app->max_scroll);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_KEYDOWN:
      if (g_app) g_app->OnKeyDown(wp);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_CHAR:
      if (g_app) g_app->OnChar(static_cast<wchar_t>(wp));
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd, 1);
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProcW(hwnd, msg, wp, lp);
  }
}

}  // namespace
}  // namespace n09l

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR cmd_line, int show) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

  n09l::LauncherApp app;
  app.Init();

  // Headless verification mode (--check-config)
  if (cmd_line && wcsstr(cmd_line, L"--check-config") != nullptr) {
    CoUninitialize();
    return app.dump.valid ? 0 : 2;
  }

  n09l::g_app = &app;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = n09l::WndProc;
  wc.hInstance = hInst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"NASCAR09LauncherWnd";
  RegisterClassExW(&wc);

  const int init_w = 1180;
  const int init_h = 740;
  const int sx = (GetSystemMetrics(SM_CXSCREEN) - init_w) / 2;
  const int sy = (GetSystemMetrics(SM_CYSCREEN) - init_h) / 2;

  app.hwnd = CreateWindowExW(0, wc.lpszClassName, L"NASCAR 09 — Setup & Settings Launcher",
                             WS_OVERLAPPEDWINDOW, sx, sy, init_w, init_h, nullptr, nullptr, hInst,
                             nullptr);
  if (!app.hwnd) {
    CoUninitialize();
    return 1;
  }

  // Request dark immersive titlebar on Windows 10/11
  BOOL dark = TRUE;
  DwmSetWindowAttribute(app.hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));

  ShowWindow(app.hwnd, show);
  UpdateWindow(app.hwnd);

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  app.ReleaseAll();
  n09l::g_app = nullptr;
  CoUninitialize();
  return 0;
}
