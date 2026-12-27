// nascar09_launcher - Authentic NASCAR 09 EA Sports / ESPN Garage Direct2D Theme

#pragma once

#include <d2d1.h>
#include <dwrite.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>

namespace n09l::theme {

// Core NASCAR 09 Palette (carbon-slate garage backdrop, chrome trims, crimson gloss highlight)
inline D2D1_COLOR_F Hex(uint32_t rgb, float a = 1.0f) noexcept {
  return D2D1::ColorF(((rgb >> 16) & 0xFFu) / 255.0f, ((rgb >> 8) & 0xFFu) / 255.0f,
                      (rgb & 0xFFu) / 255.0f, a);
}

inline const D2D1_COLOR_F kBgTop          = Hex(0x0B0D12);
inline const D2D1_COLOR_F kBgBottom       = Hex(0x161A23);
inline const D2D1_COLOR_F kPanelBg        = Hex(0x13161D, 0.94f);
inline const D2D1_COLOR_F kPanelBgDeep    = Hex(0x0D0F14, 0.96f);
inline const D2D1_COLOR_F kCardBg         = Hex(0x181C24, 0.90f);
inline const D2D1_COLOR_F kCrimsonBright  = Hex(0xE01A25);
inline const D2D1_COLOR_F kCrimsonMid     = Hex(0x9E0B14);
inline const D2D1_COLOR_F kCrimsonDark    = Hex(0x470408);
inline const D2D1_COLOR_F kCrimsonSpec    = Hex(0xFF5A60, 0.55f);
inline const D2D1_COLOR_F kChrome         = Hex(0xC9CED8);
inline const D2D1_COLOR_F kBorderDim      = Hex(0x3A404D, 0.85f);
inline const D2D1_COLOR_F kBorderLight    = Hex(0x70788A, 0.90f);
inline const D2D1_COLOR_F kTextPrimary    = Hex(0xF5F7FA);
inline const D2D1_COLOR_F kTextSecondary  = Hex(0xAEB6C5);
inline const D2D1_COLOR_F kTextDim        = Hex(0x6C7484);
inline const D2D1_COLOR_F kRowIdle        = Hex(0x1C2029, 0.72f);
inline const D2D1_COLOR_F kRowHover       = Hex(0x282E3A, 0.88f);
inline const D2D1_COLOR_F kGood           = Hex(0x32D27A);
inline const D2D1_COLOR_F kWarn           = Hex(0xF5B53B);
inline const D2D1_COLOR_F kBad            = Hex(0xF0444C);

inline const D2D1_COLOR_F kCurveSteer     = Hex(0xEE2B35);
inline const D2D1_COLOR_F kCurveThrottle  = Hex(0x34D880);
inline const D2D1_COLOR_F kCurveBrake     = Hex(0xF5B038);

// Signature NASCAR 09 slant offset (dx = -skew for top-right -> bottom-left lean)
constexpr float kTabSkew = 13.0f;
constexpr float kBtnSkew = 11.0f;

inline ID2D1PathGeometry* MakeSlantedRect(ID2D1Factory* factory, const D2D1_RECT_F& r, float skew) {
  if (!factory) return nullptr;
  ID2D1PathGeometry* geo = nullptr;
  if (FAILED(factory->CreatePathGeometry(&geo))) return nullptr;
  ID2D1GeometrySink* sink = nullptr;
  if (FAILED(geo->Open(&sink))) {
    geo->Release();
    return nullptr;
  }
  sink->BeginFigure(D2D1::Point2F(r.left + skew, r.top), D2D1_FIGURE_BEGIN_FILLED);
  sink->AddLine(D2D1::Point2F(r.right + skew, r.top));
  sink->AddLine(D2D1::Point2F(r.right, r.bottom));
  sink->AddLine(D2D1::Point2F(r.left, r.bottom));
  sink->EndFigure(D2D1_FIGURE_END_CLOSED);
  sink->Close();
  sink->Release();
  return geo;
}

inline void FillSlantedRect(ID2D1RenderTarget* rt, ID2D1Factory* factory, const D2D1_RECT_F& r,
                            float skew, ID2D1Brush* fill, ID2D1Brush* stroke = nullptr,
                            float stroke_w = 1.0f) {
  if (auto* geo = MakeSlantedRect(factory, r, skew)) {
    if (fill) rt->FillGeometry(geo, fill);
    if (stroke) rt->DrawGeometry(geo, stroke, stroke_w);
    geo->Release();
  }
}

inline void DrawDiagonalHashes(ID2D1RenderTarget* rt, ID2D1Brush* brush, float x, float y,
                               float height, int count, float spacing, float thickness,
                               float skew = 11.0f) {
  for (int i = 0; i < count; ++i) {
    const float bx = x + static_cast<float>(i) * spacing;
    rt->DrawLine(D2D1::Point2F(bx + skew, y), D2D1::Point2F(bx, y + height), brush, thickness);
  }
}

inline void DrawChevron(ID2D1RenderTarget* rt, ID2D1Factory* factory, float cx, float cy,
                        float size, ID2D1Brush* fill) {
  ID2D1PathGeometry* geo = nullptr;
  if (FAILED(factory->CreatePathGeometry(&geo))) return;
  ID2D1GeometrySink* sink = nullptr;
  if (SUCCEEDED(geo->Open(&sink))) {
    sink->BeginFigure(D2D1::Point2F(cx - size * 0.45f, cy - size * 0.65f),
                      D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(cx + size * 0.55f, cy));
    sink->AddLine(D2D1::Point2F(cx - size * 0.45f, cy + size * 0.65f));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    sink->Release();
    rt->FillGeometry(geo, fill);
  }
  geo->Release();
}

// Draws subtle hexagonal honeycomb mesh inside a panel (matching NASCAR 09's Display Settings panel)
inline void DrawHoneycombPattern(ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float radius,
                                 ID2D1Brush* brush) {
  const float hex_w = radius * 1.7320508f;
  const float row_h = radius * 1.5f;
  rt->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  int row = 0;
  for (float cy = r.top; cy < r.bottom + radius; cy += row_h, ++row) {
    const float x_off = (row & 1) ? (hex_w * 0.5f) : 0.0f;
    for (float cx = r.left - radius + x_off; cx < r.right + radius; cx += hex_w) {
      // Draw top-half 3 segments of each hex so shared edges aren't doubled.
      const D2D1_POINT_2F p0 = D2D1::Point2F(cx, cy - radius);
      const D2D1_POINT_2F p1 = D2D1::Point2F(cx + hex_w * 0.5f, cy - radius * 0.5f);
      const D2D1_POINT_2F p2 = D2D1::Point2F(cx + hex_w * 0.5f, cy + radius * 0.5f);
      const D2D1_POINT_2F p3 = D2D1::Point2F(cx, cy + radius);
      rt->DrawLine(p0, p1, brush, 0.75f);
      rt->DrawLine(p1, p2, brush, 0.75f);
      rt->DrawLine(p2, p3, brush, 0.75f);
    }
  }
  rt->PopAxisAlignedClip();
}

enum class PadGlyphStyle {
  kXbox,
  kPlayStation,
  kNintendo,
};

enum class PadButton {
  kSouth,
  kEast,
  kWest,
  kNorth,
  kLB,
  kRB,
  kStart,
  kDPad,
};

inline void GetShoulderLabels(PadGlyphStyle style, const wchar_t*& lb, const wchar_t*& rb,
                              const wchar_t*& start) noexcept {
  switch (style) {
    case PadGlyphStyle::kPlayStation:
      lb = L"L1";
      rb = L"R1";
      start = L"OPTIONS";
      break;
    case PadGlyphStyle::kNintendo:
      lb = L"L";
      rb = L"R";
      start = L"+";
      break;
    case PadGlyphStyle::kXbox:
    default:
      lb = L"LB";
      rb = L"RB";
      start = L"START";
      break;
  }
}

inline void DrawFaceButtonGlyph(ID2D1RenderTarget* rt, IDWriteTextFormat* fmt, float cx, float cy,
                                float radius, PadGlyphStyle style, PadButton btn) {
  if (!rt) return;

  if (btn == PadButton::kDPad) {
    ID2D1SolidColorBrush* b_fill = nullptr;
    ID2D1SolidColorBrush* b_rim = nullptr;
    rt->CreateSolidColorBrush(Hex(0x282E3A), &b_fill);
    rt->CreateSolidColorBrush(Hex(0xDCE2EE), &b_rim);
    const float w = radius * 0.62f;
    const float l = radius * 0.96f;
    D2D1_RECT_F hbar = D2D1::RectF(cx - l, cy - w * 0.5f, cx + l, cy + w * 0.5f);
    D2D1_RECT_F vbar = D2D1::RectF(cx - w * 0.5f, cy - l, cx + w * 0.5f, cy + l);
    rt->FillRoundedRectangle(D2D1::RoundedRect(hbar, 1.5f, 1.5f), b_fill);
    rt->FillRoundedRectangle(D2D1::RoundedRect(vbar, 1.5f, 1.5f), b_fill);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(hbar, 1.5f, 1.5f), b_rim, 1.0f);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(vbar, 1.5f, 1.5f), b_rim, 1.0f);
    b_fill->Release();
    b_rim->Release();
    return;
  }

  D2D1_COLOR_F fill_top = Hex(0x2E3440);
  D2D1_COLOR_F fill_bot = Hex(0x14171D);
  D2D1_COLOR_F rim_col = Hex(0xE0E4EC);
  D2D1_COLOR_F fg_col = Hex(0xFFFFFF);
  const wchar_t* lbl = nullptr;

  if (style == PadGlyphStyle::kPlayStation) {
    fill_top = Hex(0x252A34);
    fill_bot = Hex(0x101319);
    switch (btn) {
      case PadButton::kSouth: fg_col = Hex(0x3A7BF0); rim_col = Hex(0x528BF5, 0.85f); break;
      case PadButton::kEast:  fg_col = Hex(0xE04646); rim_col = Hex(0xE85C5C, 0.85f); break;
      case PadButton::kWest:  fg_col = Hex(0xD966B8); rim_col = Hex(0xE384C8, 0.85f); break;
      case PadButton::kNorth: fg_col = Hex(0x2CC98F); rim_col = Hex(0x4CD6A3, 0.85f); break;
      default: break;
    }
  } else if (style == PadGlyphStyle::kNintendo) {
    fill_top = Hex(0x2E3440);
    fill_bot = Hex(0x161920);
    switch (btn) {
      case PadButton::kSouth: lbl = L"B"; rim_col = Hex(0xE5B818, 0.90f); break;
      case PadButton::kEast:  lbl = L"A"; rim_col = Hex(0xE04646, 0.90f); break;
      case PadButton::kWest:  lbl = L"Y"; rim_col = Hex(0x32D27A, 0.90f); break;
      case PadButton::kNorth: lbl = L"X"; rim_col = Hex(0x3A7BF0, 0.90f); break;
      default: break;
    }
  } else {
    // Xbox glossy colored orbs
    switch (btn) {
      case PadButton::kSouth:
        lbl = L"A"; fill_top = Hex(0x3CE04E); fill_bot = Hex(0x167822); fg_col = Hex(0xFFFFFF); break;
      case PadButton::kEast:
        lbl = L"B"; fill_top = Hex(0xF53B40); fill_bot = Hex(0x8F1014); fg_col = Hex(0xFFFFFF); break;
      case PadButton::kWest:
        lbl = L"X"; fill_top = Hex(0x3B9AFF); fill_bot = Hex(0x0E4A99); fg_col = Hex(0xFFFFFF); break;
      case PadButton::kNorth:
        lbl = L"Y"; fill_top = Hex(0xFAD638); fill_bot = Hex(0x9E7806); fg_col = Hex(0x14161A); break;
      default: break;
    }
  }

  // Drop shadow
  ID2D1SolidColorBrush* b_shadow = nullptr;
  rt->CreateSolidColorBrush(Hex(0x000000, 0.55f), &b_shadow);
  rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 1.1f), radius + 0.6f, radius + 0.6f), b_shadow);
  b_shadow->Release();

  // Vertical glossy orb fill
  ID2D1GradientStopCollection* gs = nullptr;
  D2D1_GRADIENT_STOP stops[2] = {{0.0f, fill_top}, {1.0f, fill_bot}};
  rt->CreateGradientStopCollection(stops, 2, &gs);
  ID2D1LinearGradientBrush* b_fill = nullptr;
  rt->CreateLinearGradientBrush(
      D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, cy - radius),
                                          D2D1::Point2F(cx, cy + radius)),
      gs, &b_fill);
  gs->Release();
  rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), b_fill);
  b_fill->Release();

  // Top specular highlight
  ID2D1SolidColorBrush* b_spec = nullptr;
  rt->CreateSolidColorBrush(Hex(0xFFFFFF, 0.34f), &b_spec);
  rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - radius * 0.42f),
                                radius * 0.62f, radius * 0.30f),
                  b_spec);
  b_spec->Release();

  // Chrome / tint rim
  ID2D1SolidColorBrush* b_rim = nullptr;
  rt->CreateSolidColorBrush(rim_col, &b_rim);
  rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), b_rim, 1.15f);
  b_rim->Release();

  // Symbol or letter
  ID2D1SolidColorBrush* b_fg = nullptr;
  rt->CreateSolidColorBrush(fg_col, &b_fg);
  if (style == PadGlyphStyle::kPlayStation) {
    const float sw = std::max(1.5f, radius * 0.22f);
    const float s = radius * 0.50f;
    switch (btn) {
      case PadButton::kSouth:  // Cross
        rt->DrawLine(D2D1::Point2F(cx - s, cy - s), D2D1::Point2F(cx + s, cy + s), b_fg, sw);
        rt->DrawLine(D2D1::Point2F(cx + s, cy - s), D2D1::Point2F(cx - s, cy + s), b_fg, sw);
        break;
      case PadButton::kEast:  // Circle
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s, s), b_fg, sw);
        break;
      case PadButton::kWest:  // Square
        rt->DrawRectangle(D2D1::RectF(cx - s * 0.92f, cy - s * 0.92f,
                                      cx + s * 0.92f, cy + s * 0.92f),
                          b_fg, sw);
        break;
      case PadButton::kNorth: {  // Triangle
        const float ty_top = cy - s * 1.05f;
        const float ty_bot = cy + s * 0.78f;
        const float tx_half = s * 1.08f;
        rt->DrawLine(D2D1::Point2F(cx, ty_top), D2D1::Point2F(cx + tx_half, ty_bot), b_fg, sw);
        rt->DrawLine(D2D1::Point2F(cx + tx_half, ty_bot), D2D1::Point2F(cx - tx_half, ty_bot), b_fg, sw);
        rt->DrawLine(D2D1::Point2F(cx - tx_half, ty_bot), D2D1::Point2F(cx, ty_top), b_fg, sw);
        break;
      }
      default:
        break;
    }
  } else if (lbl && fmt) {
    const DWRITE_TEXT_ALIGNMENT old_ta = fmt->GetTextAlignment();
    const DWRITE_PARAGRAPH_ALIGNMENT old_pa = fmt->GetParagraphAlignment();
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    D2D1_RECT_F tr = D2D1::RectF(cx - radius - 2.0f, cy - radius - 1.0f,
                                 cx + radius + 2.0f, cy + radius + 1.0f);
    rt->DrawText(lbl, static_cast<UINT32>(wcslen(lbl)), fmt, tr, b_fg);
    fmt->SetTextAlignment(old_ta);
    fmt->SetParagraphAlignment(old_pa);
  }
  b_fg->Release();
}

inline void DrawPillGlyph(ID2D1RenderTarget* rt, IDWriteTextFormat* fmt, const D2D1_RECT_F& r,
                          const wchar_t* label) {
  if (!rt || !label) return;
  const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 4.0f, 4.0f);

  ID2D1SolidColorBrush* b_shadow = nullptr;
  rt->CreateSolidColorBrush(Hex(0x000000, 0.50f), &b_shadow);
  rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left, r.top + 1.0f, r.right, r.bottom + 1.0f), 4.0f, 4.0f),
                           b_shadow);
  b_shadow->Release();

  ID2D1GradientStopCollection* gs = nullptr;
  D2D1_GRADIENT_STOP stops[2] = {{0.0f, Hex(0x434B5C)}, {1.0f, Hex(0x1D212B)}};
  rt->CreateGradientStopCollection(stops, 2, &gs);
  ID2D1LinearGradientBrush* b_fill = nullptr;
  rt->CreateLinearGradientBrush(
      D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, r.top), D2D1::Point2F(0, r.bottom)),
      gs, &b_fill);
  gs->Release();
  rt->FillRoundedRectangle(rr, b_fill);
  b_fill->Release();

  ID2D1SolidColorBrush* b_rim = nullptr;
  rt->CreateSolidColorBrush(kChrome, &b_rim);
  rt->DrawRoundedRectangle(rr, b_rim, 1.1f);
  b_rim->Release();

  ID2D1SolidColorBrush* b_spec = nullptr;
  rt->CreateSolidColorBrush(Hex(0xFFFFFF, 0.25f), &b_spec);
  rt->DrawLine(D2D1::Point2F(r.left + 3.5f, r.top + 1.5f),
               D2D1::Point2F(r.right - 3.5f, r.top + 1.5f), b_spec, 1.0f);
  b_spec->Release();

  if (fmt) {
    const DWRITE_TEXT_ALIGNMENT old_ta = fmt->GetTextAlignment();
    const DWRITE_PARAGRAPH_ALIGNMENT old_pa = fmt->GetParagraphAlignment();
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    ID2D1SolidColorBrush* b_txt = nullptr;
    rt->CreateSolidColorBrush(kTextPrimary, &b_txt);
    rt->DrawText(label, static_cast<UINT32>(wcslen(label)), fmt, r, b_txt);
    b_txt->Release();
    fmt->SetTextAlignment(old_ta);
    fmt->SetParagraphAlignment(old_pa);
  }
}

}  // namespace n09l::theme
