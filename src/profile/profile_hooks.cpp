// nascar09 - Custom Driver Name & Gamerpic Avatar Hooks

#include "generated/default/nascar09_funcs.h"
#include "n09_settings.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <rex/logging/log_category.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#endif

namespace {

std::mutex g_profile_mutex;
std::string g_profile_name;
std::string g_profile_avatar;

// Cached decoded avatar (protected by g_profile_mutex).
std::string g_cached_avatar_path;
u32 g_cached_w = 0;
u32 g_cached_h = 0;
std::vector<u32> g_cached_argb;

std::atomic<u64> g_name_overrides{0};
std::atomic<u64> g_signin_overrides{0};
std::atomic<u64> g_avatar_overrides{0};
std::atomic<u64> g_avatar_failures{0};

std::string SanitizeGamertag(std::string_view raw) {
  std::string out;
  out.reserve(16);
  for (char ch : raw) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c >= 0x20u && c <= 0x7Eu) {
      out.push_back(static_cast<char>(c));
    }
  }
  const size_t first = out.find_first_not_of(' ');
  if (first == std::string::npos) {
    return {};
  }
  const size_t last = out.find_last_not_of(' ');
  out = out.substr(first, last - first + 1);
  if (out.size() > 15u) {
    out.resize(15u);
  }
  return out;
}

#if defined(_WIN32)
std::filesystem::path GetExeDir() {
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0) {
      return {};
    }
    if (len < buf.size() - 1) {
      buf.resize(len);
      return std::filesystem::path(buf).parent_path();
    }
    buf.resize(buf.size() * 2);
  }
}

std::filesystem::path ResolveAvatarPath(const std::string& raw_utf8) {
  if (raw_utf8.empty()) {
    return {};
  }
  std::filesystem::path p(std::u8string_view(
      reinterpret_cast<const char8_t*>(raw_utf8.data()), raw_utf8.size()));
  std::error_code ec;
  if (p.is_absolute()) {
    return std::filesystem::exists(p, ec) && !ec ? p : std::filesystem::path{};
  }
  const std::filesystem::path exe_dir = GetExeDir();
  if (!exe_dir.empty()) {
    const std::filesystem::path cand = exe_dir / p;
    if (std::filesystem::exists(cand, ec) && !ec) {
      return cand;
    }
  }
  if (std::filesystem::exists(p, ec) && !ec) {
    return p;
  }
  return {};
}

bool DecodeAvatarToARGB(const std::filesystem::path& path, u32 dst_w, u32 dst_h,
                        std::vector<u32>& out_argb) {
  out_argb.clear();
  if (path.empty() || dst_w == 0u || dst_h == 0u) {
    return false;
  }

  const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool need_uninit = SUCCEEDED(co_hr);

  IWICImagingFactory* factory = nullptr;
  IWICBitmapDecoder* decoder = nullptr;
  IWICBitmapFrameDecode* frame = nullptr;
  IWICBitmapClipper* clipper = nullptr;
  IWICBitmapScaler* scaler = nullptr;
  IWICFormatConverter* converter = nullptr;
  bool ok = false;

  do {
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) {
      break;
    }
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, &decoder))) {
      break;
    }
    if (FAILED(decoder->GetFrame(0, &frame))) {
      break;
    }

    UINT src_w = 0, src_h = 0;
    if (FAILED(frame->GetSize(&src_w, &src_h)) || src_w == 0 || src_h == 0) {
      break;
    }

    // Center-square crop before scaling.
    const UINT side = std::min(src_w, src_h);
    WICRect crop{};
    crop.X = static_cast<INT>((src_w - side) / 2);
    crop.Y = static_cast<INT>((src_h - side) / 2);
    crop.Width = static_cast<INT>(side);
    crop.Height = static_cast<INT>(side);

    if (FAILED(factory->CreateBitmapClipper(&clipper))) {
      break;
    }
    if (FAILED(clipper->Initialize(frame, &crop))) {
      break;
    }

    if (FAILED(factory->CreateBitmapScaler(&scaler))) {
      break;
    }
    if (FAILED(scaler->Initialize(clipper, dst_w, dst_h, WICBitmapInterpolationModeFant))) {
      break;
    }

    if (FAILED(factory->CreateFormatConverter(&converter))) {
      break;
    }
    if (FAILED(converter->Initialize(scaler, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
      break;
    }

    std::vector<u8> bgra(static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) * 4u);
    const UINT stride = dst_w * 4u;
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(bgra.size()), bgra.data()))) {
      break;
    }

    out_argb.resize(static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h));
    for (size_t i = 0; i < out_argb.size(); ++i) {
      const u32 b = bgra[i * 4u + 0u];
      const u32 g = bgra[i * 4u + 1u];
      const u32 r = bgra[i * 4u + 2u];
      const u32 a = bgra[i * 4u + 3u];
      // Host 0xAARRGGBB written with REX_STORE_U32 -> big-endian D3DFMT_LIN_A8R8G8B8.
      out_argb[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    ok = true;
  } while (false);

  if (converter) converter->Release();
  if (scaler) scaler->Release();
  if (clipper) clipper->Release();
  if (frame) frame->Release();
  if (decoder) decoder->Release();
  if (factory) factory->Release();
  if (need_uninit) CoUninitialize();

  return ok;
}
#endif

}  // namespace

namespace n09 {

void SetProfileName(std::string name) {
  std::lock_guard<std::mutex> lock(g_profile_mutex);
  g_profile_name = SanitizeGamertag(name);
}

std::string GetProfileName() {
  std::lock_guard<std::mutex> lock(g_profile_mutex);
  return g_profile_name;
}

void SetProfileAvatar(std::string path) {
  std::lock_guard<std::mutex> lock(g_profile_mutex);
  if (g_profile_avatar != path) {
    g_profile_avatar = std::move(path);
    g_cached_avatar_path.clear();
    g_cached_w = 0;
    g_cached_h = 0;
    g_cached_argb.clear();
  }
}

std::string GetProfileAvatar() {
  std::lock_guard<std::mutex> lock(g_profile_mutex);
  return g_profile_avatar;
}

void LogProfileStats() {
  const std::string name = GetProfileName();
  const std::string avatar = GetProfileAvatar();
  REXLOG_INFO(
      "[PROF] Stats: profile_name='{}' profile_avatar='{}' name_overrides={} signin_overrides={} "
      "avatar_overrides={} avatar_failures={}",
      name, avatar, g_name_overrides.load(std::memory_order_relaxed),
      g_signin_overrides.load(std::memory_order_relaxed),
      g_avatar_overrides.load(std::memory_order_relaxed),
      g_avatar_failures.load(std::memory_order_relaxed));
}

}  // namespace n09

// sub_828C55D0: XamUserGetName(user_index, buf, buf_len)
REX_HOOK_RAW(sub_828C55D0) {
  const u32 user_index = ctx.r3.u32;
  const u32 buf_va = ctx.r4.u32;
  const u32 buf_len = ctx.r5.u32;
  __imp__sub_828C55D0(ctx, base);
  if (user_index == 0u && ctx.r3.u32 == 0u && buf_va != 0u && buf_len > 1u) {
    const std::string name = n09::GetProfileName();
    if (!name.empty()) {
      const size_t n = std::min<size_t>(std::min<size_t>(buf_len - 1u, 15u), name.size());
      char* dst = reinterpret_cast<char*>(REX_RAW_ADDR(buf_va));
      std::memcpy(dst, name.data(), n);
      dst[n] = '\0';
      g_name_overrides.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

// sub_828C8120: XamUserGetSigninInfo wrapper (user_index, flags, X_USER_SIGNIN_INFO*)
// Verified X_USER_SIGNIN_INFO::name[16] offset = 24 bytes.
REX_HOOK_RAW(sub_828C8120) {
  const u32 user_index = ctx.r3.u32;
  const u32 info_va = ctx.r5.u32;
  __imp__sub_828C8120(ctx, base);
  if (user_index == 0u && ctx.r3.u32 == 0u && info_va != 0u) {
    const std::string name = n09::GetProfileName();
    if (!name.empty()) {
      const size_t n = std::min<size_t>(15u, name.size());
      char* dst = reinterpret_cast<char*>(REX_RAW_ADDR(info_va + 24u));
      std::memset(dst, 0, 16u);
      std::memcpy(dst, name.data(), n);
      g_signin_overrides.fetch_add(1, std::memory_order_relaxed);
    }
  }
}

// sub_828C5678: XUserReadGamerPictureByKey / XamReadTileToTexture wrapper
// Args from sub_823FC000: r3=key, r4=user_index, r5=pBits, r6=pitch, r7=height, r8=overlapped
// Target texture format in sub_823FC000: D3DFMT_LIN_A8R8G8B8 (0x18280086), 64x64.
REX_HOOK_RAW(sub_828C5678) {
  const u32 user_index = ctx.r4.u32;
  const u32 pbits = ctx.r5.u32;
  const u32 pitch = ctx.r6.u32;
  const u32 height = ctx.r7.u32;
  __imp__sub_828C5678(ctx, base);

#if defined(_WIN32)
  if (user_index == 0u && pbits != 0u && pitch >= 4u && height > 0u && height <= 256u) {
    const u32 dst_w = std::min<u32>(pitch / 4u, height);
    const u32 dst_h = height;

    std::vector<u32> argb;
    std::string avatar_str;
    bool have_pixels = false;
    {
      std::lock_guard<std::mutex> lock(g_profile_mutex);
      avatar_str = g_profile_avatar;
      if (avatar_str.empty()) {
        return;
      }
      if (g_cached_avatar_path == avatar_str && g_cached_w == dst_w && g_cached_h == dst_h &&
          g_cached_argb.size() == static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h)) {
        argb = g_cached_argb;
        have_pixels = true;
      } else {
        const std::filesystem::path resolved = ResolveAvatarPath(avatar_str);
        if (DecodeAvatarToARGB(resolved, dst_w, dst_h, argb)) {
          g_cached_avatar_path = avatar_str;
          g_cached_w = dst_w;
          g_cached_h = dst_h;
          g_cached_argb = argb;
          have_pixels = true;
        }
      }
    }

    if (have_pixels) {
      for (u32 y = 0u; y < dst_h; ++y) {
        const u32 row_va = pbits + y * pitch;
        const size_t row_off = static_cast<size_t>(y) * static_cast<size_t>(dst_w);
        for (u32 x = 0u; x < dst_w; ++x) {
          REX_STORE_U32(row_va + x * 4u, argb[row_off + x]);
        }
      }
      const u64 cnt = g_avatar_overrides.fetch_add(1, std::memory_order_relaxed) + 1u;
      if (cnt <= 4u) {
        REXLOG_INFO("[PROF] Applied custom gamerpic avatar '{}' ({}x{}, pitch={})", avatar_str,
                    dst_w, dst_h, pitch);
      }
    } else {
      const u64 fails = g_avatar_failures.fetch_add(1, std::memory_order_relaxed) + 1u;
      if (fails <= 4u) {
        REXLOG_WARN("[PROF] Failed to load custom gamerpic avatar '{}'", avatar_str);
      }
    }
  }
#endif
}
