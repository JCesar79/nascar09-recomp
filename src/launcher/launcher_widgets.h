// nascar09_launcher - NASCAR 09 Styled Direct2D Widgets & Tab Model

#pragma once

#include "launcher_config.h"
#include "launcher_theme.h"

#include <d2d1.h>
#include <dwrite.h>

#include <functional>
#include <string>
#include <vector>

namespace n09l {

enum class RowKind {
  kSection,
  kToggle,
  kCycler,
  kSlider,
  kText,
  kAction,
};

struct ChoiceOption {
  std::string value;
  std::wstring label;
};

struct SettingRow {
  RowKind kind = RowKind::kSection;
  std::wstring label;
  std::wstring description;
  std::wstring action_label;

  // Pointers into LauncherConfig (non-owning; valid while tab is drawn)
  bool* bool_val = nullptr;
  int* int_val = nullptr;
  double* dbl_val = nullptr;
  std::string* str_val = nullptr;

  // Cycler options (writes to str_val or int_val)
  std::vector<ChoiceOption> choices;
  std::vector<int> int_choices;

  // Slider parameters (for dbl_val or int_val)
  double min_val = 0.0;
  double max_val = 1.0;
  double step = 0.05;
  bool is_int_slider = false;
  std::wstring unit;
  bool show_preset_when_neg = false;   // -1 displays "Preset"
  bool show_preset_when_zero = false;  // 0 displays "Preset"
  bool show_percent = false;           // multiplies display by 100 + "%"
  bool show_unlocked_when_zero = false;

  // Text input limits
  size_t max_chars = 260;
  bool ascii_gamertag = false;

  // Optional callback invoked on change or button press
  std::function<void()> on_change;

  // Runtime layout cache
  D2D1_RECT_F rect{};
  D2D1_RECT_F ctrl_rect{};
};

struct LiveGamepadState {
  bool connected = false;
  bool controller_mode = false;
  theme::PadGlyphStyle glyph_style = theme::PadGlyphStyle::kXbox;
  std::wstring name;
  float lx = 0.0f;  // -1..1
  float lt = 0.0f;  // 0..1
  float rt = 0.0f;  // 0..1
};

struct RenderContext {
  ID2D1Factory* d2d_factory = nullptr;
  ID2D1HwndRenderTarget* rt = nullptr;
  IDWriteFactory* dwrite = nullptr;
  IDWriteTextFormat* fmt_title = nullptr;
  IDWriteTextFormat* fmt_tab = nullptr;
  IDWriteTextFormat* fmt_section = nullptr;
  IDWriteTextFormat* fmt_row = nullptr;
  IDWriteTextFormat* fmt_value = nullptr;
  IDWriteTextFormat* fmt_small = nullptr;
  IDWriteTextFormat* fmt_cta = nullptr;
  ID2D1Bitmap* avatar_bitmap = nullptr;
};

void BuildTabRows(int tab_index, LauncherConfig& cfg, std::vector<SettingRow>& out_rows,
                  std::function<void(int)> action_cb);

std::wstring FormatRowValue(const SettingRow& row);
void StepRow(SettingRow& row, int dir);
void SetSliderFromNormalized(SettingRow& row, float t);
float GetSliderNormalized(const SettingRow& row);

void DrawSetupSidePanel(const RenderContext& rc, const D2D1_RECT_F& panel_r,
                        const LauncherConfig& cfg, const DumpStatus& dump, const GpuInfo& gpu);
void DrawControlsSidePanel(const RenderContext& rc, const D2D1_RECT_F& panel_r,
                           const LauncherConfig& cfg, const LiveGamepadState& pad);
void DrawAiSidePanel(const RenderContext& rc, const D2D1_RECT_F& panel_r,
                     const LauncherConfig& cfg);
void DrawProfileSidePanel(const RenderContext& rc, const D2D1_RECT_F& panel_r,
                          const LauncherConfig& cfg);

// Action IDs fired by kAction rows in BuildTabRows
enum ActionId : int {
  kActBrowseGameRoot = 1,
  kActBrowseUserRoot = 2,
  kActBrowseOverlay = 3,
  kActClearShaderCache = 4,
  kActOpenSaves = 5,
  kActOpenLogs = 6,
  kActBrowseAvatar = 7,
  kActClearAvatar = 8,
  kActResetAll = 9,
  kActClearOverlay = 10,
  kActClearUserRoot = 11,
};

}  // namespace n09l
