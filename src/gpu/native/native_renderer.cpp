// nascar09 - Phase 5B-2A: Native Plume Renderer (D3D12 + Vulkan)

#include "gpu/native/native_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <sstream>

#include <rex/logging/log_category.h>

#include "gpu/native/native_driver.h"
#include "gpu/native/xenos_formats.h"
#include "gpu/native/xenos_untile.h"

#ifdef N09_HAS_SHADER_CACHE
#include "shared_constants.h"
#include "present_blit_embed.h"
#include "exact_fast_embed.h"
#endif

namespace n09::gpu {
namespace {

// Verified NASCAR 09 XDK D3D9 device struct offsets (same as old plume_d3d12.cpp).
constexpr rex::u32 kDevTexFetchBase = 1152u;
constexpr rex::u32 kDevVsConst = 1920u;
constexpr rex::u32 kDevPsConst = 6016u;
constexpr rex::u32 kDevVsBools = 10112u;
constexpr rex::u32 kDevPsBools = 10128u;
constexpr rex::u32 kDevRbSurfaceInfo = 10368u;
constexpr rex::u32 kDevRbColorInfo = 10372u;
constexpr rex::u32 kDevRbDepthInfo = 10376u;
constexpr rex::u32 kDevRbColorInfo1 = 10380u;
constexpr rex::u32 kDevRbColorInfo2 = 10384u;
constexpr rex::u32 kDevRbColorInfo3 = 10388u;
constexpr rex::u32 kDevRbColorMask = 10460u;
constexpr rex::u32 kDevRbStencilRefMask = 10496u;
constexpr rex::u32 kDevRbAlphaRef = 10500u;
constexpr rex::u32 kDevRbDepthCtrl = 10548u;
constexpr rex::u32 kDevRbBlendCtrl0 = 10552u;
constexpr rex::u32 kDevRbColorCtrl = 10556u;
constexpr rex::u32 kDevPaScModeCntl = 10568u;
constexpr rex::u32 kDevRbBlendCtrl1 = 10584u;
constexpr rex::u32 kDevRbBlendCtrl2 = 10588u;
constexpr rex::u32 kDevRbBlendCtrl3 = 10592u;
constexpr rex::u32 kDevVdecl = 11820u;
constexpr rex::u32 kDevScissorEnable = 11856u;
constexpr rex::u32 kDevIb = 12436u;
constexpr rex::u32 kDevRt0 = 12440u;
constexpr rex::u32 kDevRt1 = 12444u;
constexpr rex::u32 kDevRt2 = 12448u;
constexpr rex::u32 kDevRt3 = 12452u;
constexpr rex::u32 kDevDs = 12456u;
constexpr rex::u32 kDevVb0 = 12460u;
constexpr rex::u32 kDevStride0 = 12528u;
constexpr rex::u32 kDevTex0 = 12544u;
constexpr rex::u32 kDevVpX = 12648u;
constexpr rex::u32 kDevVpY = 12652u;
constexpr rex::u32 kDevVpW = 12656u;
constexpr rex::u32 kDevVpH = 12660u;
constexpr rex::u32 kDevVpMinZ = 12664u;
constexpr rex::u32 kDevVpMaxZ = 12668u;
constexpr rex::u32 kDevScissorRect = 12676u;
constexpr rex::u32 kDevPs = 12692u;
constexpr rex::u32 kDevVs = 12696u;
constexpr rex::u32 kDevActiveCmdBuf = 13516u;

std::atomic<NativeRenderer*> g_active_renderer{nullptr};

std::mutex g_dirty_tex_mutex;
std::unordered_map<rex::u32, rex::u64> g_dirty_tex_gen;
std::atomic<rex::u32> g_dirty_log_cnt{0};

rex::u64 QueryDirtyTexGen(rex::u32 phys_key) noexcept {
  std::lock_guard lock(g_dirty_tex_mutex);
  auto it = g_dirty_tex_gen.find(phys_key);
  return (it != g_dirty_tex_gen.end()) ? it->second : 0ull;
}

inline bool IsValidGuestPtr(rex::u32 va) noexcept {
  return va >= 0x10000u;
}

inline rex::u32 LoadBE32(const rex::u8* base, rex::u32 va) noexcept {
  rex::u32 raw = 0;
  std::memcpy(&raw, base + va, sizeof(raw));
  return rex::byte_swap(raw);
}

inline rex::u16 LoadBE16(const rex::u8* base, rex::u32 va) noexcept {
  rex::u16 raw = 0;
  std::memcpy(&raw, base + va, sizeof(raw));
  return rex::byte_swap(raw);
}

inline rex::u8 LoadBE8(const rex::u8* base, rex::u32 va) noexcept {
  return base[va];
}

inline float LoadBEF32(const rex::u8* base, rex::u32 va) noexcept {
  const rex::u32 bits = LoadBE32(base, va);
  float f = 0.0f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}

inline rex::u64 AlignUpU64(rex::u64 v, rex::u64 a) noexcept {
  return (v + (a - 1ull)) & ~(a - 1ull);
}

inline rex::u32 AlignUpU32(rex::u32 v, rex::u32 a) noexcept {
  return (v + (a - 1u)) & ~(a - 1u);
}

inline rex::u64 HashMix64(rex::u64 h, rex::u64 v) noexcept {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  return h;
}

// Exact location table matching config/nascar09_shader_layout.toml.
// Returns false if (usage, usage_index) has no slot in the layout.
bool MapVertexInputLocation(rex::u8 usage, rex::u8 index, rex::u32& out_loc) noexcept {
  switch (usage) {
    case 0:  // POSITION
      if (index <= 1u) {
        out_loc = index;
        return true;
      }
      if (index >= 2u && index <= 6u) {
        out_loc = 11u + (index - 2u);
        return true;
      }
      return false;
    case 1:  // BLENDWEIGHT
      if (index == 0u) {
        out_loc = 2u;
        return true;
      }
      return false;
    case 2:  // BLENDINDICES
      if (index == 0u) {
        out_loc = 3u;
        return true;
      }
      return false;
    case 3:  // NORMAL
      if (index == 0u) {
        out_loc = 4u;
        return true;
      }
      return false;
    case 6:  // TANGENT
      if (index == 0u) {
        out_loc = 5u;
        return true;
      }
      return false;
    case 7:  // BINORMAL
      if (index == 0u) {
        out_loc = 6u;
        return true;
      }
      return false;
    case 5:  // TEXCOORD
      if (index == 0u) {
        out_loc = 7u;
        return true;
      }
      if (index == 2u) {
        out_loc = 8u;
        return true;
      }
      if (index == 3u) {
        out_loc = 9u;
        return true;
      }
      return false;
    case 10:  // COLOR
      if (index == 0u) {
        out_loc = 10u;
        return true;
      }
      return false;
    default:
      return false;
  }
}

plume::RenderComparisonFunction MapXenosCompare(rex::u32 c) noexcept {
  switch (c & 7u) {
    case 0u: return plume::RenderComparisonFunction::NEVER;
    case 1u: return plume::RenderComparisonFunction::LESS;
    case 2u: return plume::RenderComparisonFunction::EQUAL;
    case 3u: return plume::RenderComparisonFunction::LESS_EQUAL;
    case 4u: return plume::RenderComparisonFunction::GREATER;
    case 5u: return plume::RenderComparisonFunction::NOT_EQUAL;
    case 6u: return plume::RenderComparisonFunction::GREATER_EQUAL;
    default: return plume::RenderComparisonFunction::ALWAYS;
  }
}

plume::RenderStencilOp MapXenosStencilOp(rex::u32 op) noexcept {
  switch (op & 7u) {
    case 0u: return plume::RenderStencilOp::KEEP;
    case 1u: return plume::RenderStencilOp::ZERO;
    case 2u: return plume::RenderStencilOp::REPLACE;
    case 3u: return plume::RenderStencilOp::INCREMENT_AND_CLAMP;
    case 4u: return plume::RenderStencilOp::DECREMENT_AND_CLAMP;
    case 5u: return plume::RenderStencilOp::INVERT;
    case 6u: return plume::RenderStencilOp::INCREMENT_AND_WRAP;
    default: return plume::RenderStencilOp::DECREMENT_AND_WRAP;
  }
}

plume::RenderBlend MapXenosBlendFactor(rex::u32 f) noexcept {
  switch (f & 0x1Fu) {
    case 0u:  return plume::RenderBlend::ZERO;
    case 1u:  return plume::RenderBlend::ONE;
    case 4u:  return plume::RenderBlend::SRC_COLOR;
    case 5u:  return plume::RenderBlend::INV_SRC_COLOR;
    case 6u:  return plume::RenderBlend::SRC_ALPHA;
    case 7u:  return plume::RenderBlend::INV_SRC_ALPHA;
    case 8u:  return plume::RenderBlend::DEST_COLOR;
    case 9u:  return plume::RenderBlend::INV_DEST_COLOR;
    case 10u: return plume::RenderBlend::DEST_ALPHA;
    case 11u: return plume::RenderBlend::INV_DEST_ALPHA;
    case 12u: return plume::RenderBlend::BLEND_FACTOR;
    case 13u: return plume::RenderBlend::INV_BLEND_FACTOR;
    case 16u: return plume::RenderBlend::SRC_ALPHA_SAT;
    default:  return plume::RenderBlend::ONE;
  }
}

plume::RenderBlendOperation MapXenosBlendOp(rex::u32 op) noexcept {
  switch (op & 7u) {
    case 0u: return plume::RenderBlendOperation::ADD;
    case 1u: return plume::RenderBlendOperation::SUBTRACT;
    case 2u: return plume::RenderBlendOperation::MIN;
    case 3u: return plume::RenderBlendOperation::MAX;
    case 4u: return plume::RenderBlendOperation::REV_SUBTRACT;
    default: return plume::RenderBlendOperation::ADD;
  }
}

plume::RenderTextureAddressMode MapXenosClamp(rex::u32 m) noexcept {
  switch (m & 7u) {
    case 0u: return plume::RenderTextureAddressMode::WRAP;
    case 1u: return plume::RenderTextureAddressMode::MIRROR;
    case 2u: return plume::RenderTextureAddressMode::CLAMP;
    case 3u: return plume::RenderTextureAddressMode::MIRROR_ONCE;
    case 4u:
    case 5u:
    case 6u: return plume::RenderTextureAddressMode::BORDER;
    default: return plume::RenderTextureAddressMode::CLAMP;
  }
}

rex::u64 FingerprintGuestBytes(const rex::u8* data, size_t size) noexcept {
  rex::u64 h = 0xCBF29CE484222325ull;
  if (size < 8u) {
    for (size_t i = 0; i < size; ++i) {
      h = (h ^ data[i]) * 0x100000001B3ull;
    }
    return h ^ static_cast<rex::u64>(size);
  }
  const size_t max_off = size - 8u;
  constexpr size_t kSamples = 64u;
  for (size_t i = 0; i < kSamples; ++i) {
    const size_t off = (i * max_off) / (kSamples - 1u);
    rex::u64 v = 0;
    std::memcpy(&v, data + off, 8u);
    h = (h ^ v) * 0x100000001B3ull;
  }
  return h ^ static_cast<rex::u64>(size);
}

rex::u64 HashFullGuestBytes(const rex::u8* data, size_t size) noexcept {
  rex::u64 h = 0xCBF29CE484222325ull ^ static_cast<rex::u64>(size);
  const size_t nwords = size / 8u;
  for (size_t i = 0; i < nwords; ++i) {
    rex::u64 w = 0;
    std::memcpy(&w, data + i * 8u, 8u);
    h = (h ^ w) * 0x100000001B3ull;
    h ^= (h >> 33);
  }
  for (size_t i = nwords * 8u; i < size; ++i) {
    h = (h ^ data[i]) * 0x100000001B3ull;
  }
  return h;
}

plume::RenderFormat MapXenosColorRtFormat(rex::u32 cf) noexcept {
  switch (cf & 0xFu) {
    case 0u:  // k_8_8_8_8 (matches offscreen_color_ & present_color_)
      return plume::RenderFormat::R8G8B8A8_UNORM;
    case 1u:  // k_8_8_8_8_GAMMA
      return plume::RenderFormat::R8G8B8A8_UNORM_SRGB;
    case 2u:  // k_2_10_10_10
    case 3u:  // k_2_10_10_10_FLOAT
    case 5u:  // k_16_16_16_16
    case 7u:  // k_16_16_16_16_FLOAT
    case 10u:
    case 12u:
      return plume::RenderFormat::R16G16B16A16_FLOAT;
    case 4u:  // k_16_16
    case 15u: // k_32_32_FLOAT
      return plume::RenderFormat::R32G32_FLOAT;
    case 6u:  // k_16_16_FLOAT
      return plume::RenderFormat::R16G16_FLOAT;
    case 14u: // k_32_FLOAT
      return plume::RenderFormat::R32_FLOAT;
    default:
      return plume::RenderFormat::R8G8B8A8_UNORM;
  }
}

void SwapVertexData(rex::u8* dst, const rex::u8* src, rex::u32 vertex_count, rex::u32 stride,
                    rex::u32 stream_idx, const std::vector<xenos::XenosDeclElement>& elems,
                    const std::vector<xenos::DecodedVertexFormat>& fmts) {
  std::memcpy(dst, src, static_cast<size_t>(vertex_count) * stride);
  for (rex::u32 v = 0; v < vertex_count; ++v) {
    rex::u8* vptr = dst + static_cast<size_t>(v) * stride;
    for (size_t i = 0; i < elems.size(); ++i) {
      const auto& el = elems[i];
      if (el.stream != stream_idx) {
        continue;
      }
      const auto& fm = fmts[i];
      if (el.offset + fm.byte_size > stride) {
        continue;
      }
      rex::u8* p = vptr + el.offset;
      if (fm.swap_unit == 4u) {
        for (rex::u32 off = 0; off + 4u <= fm.byte_size; off += 4u) {
          rex::u32 w = 0;
          std::memcpy(&w, p + off, 4u);
          w = rex::byte_swap(w);
          std::memcpy(p + off, &w, 4u);
        }
      } else if (fm.swap_unit == 2u) {
        for (rex::u32 off = 0; off + 2u <= fm.byte_size; off += 2u) {
          rex::u16 w = 0;
          std::memcpy(&w, p + off, 2u);
          w = rex::byte_swap(w);
          std::memcpy(p + off, &w, 2u);
        }
      }
    }
  }
}

inline void UnpackElementToFloat(const rex::u8* src_swapped, rex::u8* dst,
                                 const xenos::DecodedVertexFormat& fm) noexcept {
  float out[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  switch (fm.unpack_kind) {
    case 1: {  // UBYTE4 (after 8-in-32 swap: x=[0], y=[1], z=[2], w=[3])
      out[0] = static_cast<float>(src_swapped[0]);
      out[1] = static_cast<float>(src_swapped[1]);
      out[2] = static_cast<float>(src_swapped[2]);
      out[3] = static_cast<float>(src_swapped[3]);
      std::memcpy(dst, out, 16u);
      return;
    }
    case 2: {  // BYTE4
      out[0] = static_cast<float>(static_cast<int8_t>(src_swapped[0]));
      out[1] = static_cast<float>(static_cast<int8_t>(src_swapped[1]));
      out[2] = static_cast<float>(static_cast<int8_t>(src_swapped[2]));
      out[3] = static_cast<float>(static_cast<int8_t>(src_swapped[3]));
      std::memcpy(dst, out, 16u);
      return;
    }
    case 3: {  // SHORT2
      int16_t s[2]{};
      std::memcpy(s, src_swapped, 4u);
      out[0] = static_cast<float>(s[0]);
      out[1] = static_cast<float>(s[1]);
      std::memcpy(dst, out, 8u);
      return;
    }
    case 4: {  // SHORT4
      int16_t s[4]{};
      std::memcpy(s, src_swapped, 8u);
      out[0] = static_cast<float>(s[0]);
      out[1] = static_cast<float>(s[1]);
      out[2] = static_cast<float>(s[2]);
      out[3] = static_cast<float>(s[3]);
      std::memcpy(dst, out, 16u);
      return;
    }
    case 5: {  // DEC3N signed 2_10_10_10
      rex::u32 v = 0;
      std::memcpy(&v, src_swapped, 4u);
      const int32_t sx = static_cast<int32_t>(v << 22) >> 22;
      const int32_t sy = static_cast<int32_t>(v << 12) >> 22;
      const int32_t sz = static_cast<int32_t>(v << 2) >> 22;
      out[0] = std::max(-1.0f, static_cast<float>(sx) / 511.0f);
      out[1] = std::max(-1.0f, static_cast<float>(sy) / 511.0f);
      out[2] = std::max(-1.0f, static_cast<float>(sz) / 511.0f);
      out[3] = 1.0f;
      std::memcpy(dst, out, 16u);
      return;
    }
    case 6: {  // UDEC3 unsigned 2_10_10_10
      rex::u32 v = 0;
      std::memcpy(&v, src_swapped, 4u);
      out[0] = static_cast<float>(v & 0x3FFu);
      out[1] = static_cast<float>((v >> 10) & 0x3FFu);
      out[2] = static_cast<float>((v >> 20) & 0x3FFu);
      out[3] = 1.0f;
      std::memcpy(dst, out, 16u);
      return;
    }
    case 7: {  // HEND3N / DHEN3N signed 10_11_11 (X[9:0], Y[20:10], Z[31:21])
      rex::u32 v = 0;
      std::memcpy(&v, src_swapped, 4u);
      const int32_t sx = static_cast<int32_t>(v << 22) >> 22;
      const int32_t sy = static_cast<int32_t>(v << 11) >> 21;
      const int32_t sz = static_cast<int32_t>(v) >> 21;
      out[0] = std::max(-1.0f, static_cast<float>(sx) / 511.0f);
      out[1] = std::max(-1.0f, static_cast<float>(sy) / 1023.0f);
      out[2] = std::max(-1.0f, static_cast<float>(sz) / 1023.0f);
      out[3] = 1.0f;
      std::memcpy(dst, out, 16u);
      return;
    }
    case 8: {  // 11_11_10 signed (X[10:0], Y[21:11], Z[31:22])
      rex::u32 v = 0;
      std::memcpy(&v, src_swapped, 4u);
      const int32_t sx = static_cast<int32_t>(v << 21) >> 21;
      const int32_t sy = static_cast<int32_t>(v << 10) >> 21;
      const int32_t sz = static_cast<int32_t>(v) >> 22;
      out[0] = std::max(-1.0f, static_cast<float>(sx) / 1023.0f);
      out[1] = std::max(-1.0f, static_cast<float>(sy) / 1023.0f);
      out[2] = std::max(-1.0f, static_cast<float>(sz) / 511.0f);
      out[3] = 1.0f;
      std::memcpy(dst, out, 16u);
      return;
    }
    default:
      std::memcpy(dst, src_swapped, fm.byte_size);
      return;
  }
}

void ExpandRectListVertex(const rex::u8* v0, const rex::u8* v1, const rex::u8* v2, rex::u8* v3,
                          rex::u32 stride, rex::u32 stream_idx,
                          const std::vector<plume::RenderInputElement>& ie) {
  std::memcpy(v3, v2, stride);
  for (const auto& el : ie) {
    if (el.slotIndex != stream_idx) {
      continue;
    }
    rex::u32 nfloats = 0;
    switch (el.format) {
      case plume::RenderFormat::R32_FLOAT: nfloats = 1; break;
      case plume::RenderFormat::R32G32_FLOAT: nfloats = 2; break;
      case plume::RenderFormat::R32G32B32_FLOAT: nfloats = 3; break;
      case plume::RenderFormat::R32G32B32A32_FLOAT: nfloats = 4; break;
      default: break;
    }
    if (nfloats == 0 || el.alignedByteOffset + nfloats * 4u > stride) {
      continue;
    }
    for (rex::u32 c = 0; c < nfloats; ++c) {
      const rex::u32 off = el.alignedByteOffset + c * 4u;
      float f0 = 0.0f, f1 = 0.0f, f2 = 0.0f;
      std::memcpy(&f0, v0 + off, 4u);
      std::memcpy(&f1, v1 + off, 4u);
      std::memcpy(&f2, v2 + off, 4u);
      const float f3 = f1 + f2 - f0;
      std::memcpy(v3 + off, &f3, 4u);
    }
  }
}

void UnpackSpecialTex2D(const rex::u8* src, rex::u32 row_pitch, rex::u8* dst, rex::u32 width,
                        rex::u32 height, rex::u32 data_format) {
  if (data_format == 15u) {  // GPUTEXTUREFORMAT_4_4_4_4 -> R8G8B8A8_UNORM
    for (rex::u32 y = 0; y < height; ++y) {
      const rex::u16* srow = reinterpret_cast<const rex::u16*>(src + static_cast<size_t>(y) * row_pitch);
      rex::u8* drow = dst + static_cast<size_t>(y) * row_pitch;
      // Iterate backwards in case src == dst.
      for (int32_t x = static_cast<int32_t>(width) - 1; x >= 0; --x) {
        const rex::u16 p = srow[x];
        const rex::u8 r = static_cast<rex::u8>(((p >> 0) & 0xFu) * 17u);
        const rex::u8 g = static_cast<rex::u8>(((p >> 4) & 0xFu) * 17u);
        const rex::u8 b = static_cast<rex::u8>(((p >> 8) & 0xFu) * 17u);
        const rex::u8 a = static_cast<rex::u8>(((p >> 12) & 0xFu) * 17u);
        drow[x * 4 + 0] = r;
        drow[x * 4 + 1] = g;
        drow[x * 4 + 2] = b;
        drow[x * 4 + 3] = a;
      }
    }
  }
}

#ifdef N09_HAS_SHADER_CACHE
using blit_shaders::kPsDxil;
using blit_shaders::kPsSpirv;
using blit_shaders::kVsDxil;
using blit_shaders::kVsSpirv;
#endif

}  // namespace

void MarkGuestTextureDirty(rex::u32 guest_va) noexcept {
  if (guest_va < 0x10000u) {
    return;
  }
  const rex::u32 phys_key = guest_va & 0x1FFFF000u;
  rex::u64 new_gen = 0;
  {
    std::lock_guard lock(g_dirty_tex_mutex);
    new_gen = ++g_dirty_tex_gen[phys_key];
  }
  const rex::u32 c = g_dirty_log_cnt.fetch_add(1, std::memory_order_relaxed);
  if (c < 3u) {
    REXLOG_INFO("[NATIVE-REN] MarkGuestTextureDirty #{}: va=0x{:08X} phys_key=0x{:08X} gen={}",
                c + 1u, guest_va, phys_key, new_gen);
  }
}

NativeRenderer* GetActiveNativeRenderer() noexcept {
  return g_active_renderer.load(std::memory_order_acquire);
}

void SetActiveNativeRenderer(NativeRenderer* renderer) noexcept {
  g_active_renderer.store(renderer, std::memory_order_release);
}

bool NativeRenderer::PsoKey::operator==(const PsoKey& o) const noexcept {
  if (vs_hash != o.vs_hash || ps_hash != o.ps_hash || vdecl_hash != o.vdecl_hash ||
      rb_depth != o.rb_depth || rb_stencil_refmask != o.rb_stencil_refmask ||
      color_mask != o.color_mask || cull_face != o.cull_face || topology != o.topology ||
      rt_count != o.rt_count || ds_format != o.ds_format || has_ps != o.has_ps) {
    return false;
  }
  for (rex::u32 i = 0; i < 4u; ++i) {
    if (rb_blend[i] != o.rb_blend[i] || rt_formats[i] != o.rt_formats[i]) {
      return false;
    }
  }
  return true;
}

size_t NativeRenderer::PsoKeyHash::operator()(const PsoKey& k) const noexcept {
  rex::u64 h = 0xCBF29CE484222325ull;
  h = HashMix64(h, k.vs_hash);
  h = HashMix64(h, k.ps_hash);
  h = HashMix64(h, k.vdecl_hash);
  h = HashMix64(h, (static_cast<rex::u64>(k.rb_depth) << 32) | k.rb_stencil_refmask);
  for (rex::u32 i = 0; i < 4u; ++i) {
    h = HashMix64(h, (static_cast<rex::u64>(k.rb_blend[i]) << 16) |
                         static_cast<rex::u64>(k.rt_formats[i]));
  }
  h = HashMix64(h, (static_cast<rex::u64>(k.color_mask) << 32) | k.cull_face);
  h = HashMix64(h, (static_cast<rex::u64>(k.topology) << 16) | (static_cast<rex::u64>(k.rt_count) << 12) |
                       static_cast<rex::u64>(k.ds_format) | (k.has_ps ? 0x80000000ull : 0ull));
  return static_cast<size_t>(h);
}

bool NativeRenderer::SamplerKey::operator==(const SamplerKey& o) const noexcept {
  return min_filter == o.min_filter && mag_filter == o.mag_filter && mip_filter == o.mip_filter &&
         clamp_x == o.clamp_x && clamp_y == o.clamp_y && clamp_z == o.clamp_z &&
         border == o.border;
}

size_t NativeRenderer::SamplerKeyHash::operator()(const SamplerKey& k) const noexcept {
  rex::u64 h = k.min_filter | (k.mag_filter << 2) | (k.mip_filter << 4) | (k.clamp_x << 6) |
               (k.clamp_y << 9) | (k.clamp_z << 12) | (k.border << 15);
  return std::hash<rex::u64>{}(h);
}

NativeRenderer::~NativeRenderer() {
  Shutdown();
}

bool NativeRenderer::Initialize(plume::RenderDevice* device, plume::RenderCommandQueue* queue,
                                std::mutex* queue_mutex, bool is_vulkan) {
  std::lock_guard lock(mutex_);
  Shutdown();

  device_ = device;
  queue_ = queue;
  queue_mutex_ = queue_mutex;
  is_vulkan_ = is_vulkan;

  if (!device_ || !queue_) {
    return false;
  }
  InitSnapshotConfig();

#ifdef N09_HAS_SHADER_CACHE
  if (is_vulkan_) {
    auto res = REX_SHADER_CACHE().LoadSPIRV();
    if (!res) {
      REXLOG_WARN("[NATIVE-REN] LoadSPIRV failed: {}", res.error().GetDescription());
      return false;
    }
    spirv_objects_ = std::move(*res);
    REXLOG_INFO("[NATIVE-REN] Loaded SPIR-V shader cache ({} entries)",
                REX_SHADER_CACHE().GetEntries().size());
  } else {
    auto res = REX_SHADER_CACHE().LoadDXIL();
    if (!res) {
      REXLOG_WARN("[NATIVE-REN] LoadDXIL failed: {}", res.error().GetDescription());
      return false;
    }
    dxil_objects_ = std::move(*res);
    REXLOG_INFO("[NATIVE-REN] Loaded DXIL shader cache ({} entries)",
                REX_SHADER_CACHE().GetEntries().size());
  }
#else
  REXLOG_WARN("[NATIVE-REN] Built without N09_HAS_SHADER_CACHE; rendering disabled");
  return false;
#endif

  if (!CreatePipelineLayouts()) {
    REXLOG_WARN("[NATIVE-REN] CreatePipelineLayouts failed");
    return false;
  }
  if (!CreateOffscreenTargets()) {
    REXLOG_WARN("[NATIVE-REN] CreateOffscreenTargets failed");
    return false;
  }
  if (!CreateDummyResources()) {
    REXLOG_WARN("[NATIVE-REN] CreateDummyResources failed");
    return false;
  }
  if (!CreatePresentBlitPipeline()) {
    REXLOG_WARN("[NATIVE-REN] CreatePresentBlitPipeline failed");
    return false;
  }

  for (rex::u32 i = 0; i < kGuestSlots; ++i) {
    guest_cmds_[i] = queue_->createCommandList();
    guest_fences_[i] = device_->createCommandFence();
    plume::RenderBufferDesc ring_desc = plume::RenderBufferDesc::UploadBuffer(
        kUploadRingBytes, plume::RenderBufferFlag::CONSTANT | plume::RenderBufferFlag::VERTEX |
                              plume::RenderBufferFlag::INDEX |
                              plume::RenderBufferFlag::DEVICE_ADDRESSABLE);
    upload_rings_[i] = device_->createBuffer(ring_desc);
    if (!guest_cmds_[i] || !guest_fences_[i] || !upload_rings_[i]) {
      REXLOG_WARN("[NATIVE-REN] Failed to allocate guest command list / upload ring {}", i);
      return false;
    }
    upload_ptrs_[i] = upload_rings_[i]->map();
    upload_addrs_[i] = upload_rings_[i]->getDeviceAddress();
    guest_submitted_[i] = false;
  }

  // Upload a 1-frame initial barrier + clear so offscreen_color_ starts in SHADER_READ.
  if (BeginGuestCmdLocked()) {
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), primary_rt_.texture,
                            primary_rt_.layout, plume::RenderTextureLayout::COLOR_WRITE);
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), primary_ds_.texture,
                            primary_ds_.layout, plume::RenderTextureLayout::DEPTH_WRITE);
    guest_cmds_[guest_slot_]->setFramebuffer(offscreen_fb_.get());
    guest_cmds_[guest_slot_]->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 1.0f));
    guest_cmds_[guest_slot_]->clearDepthStencil(true, true, 1.0f, 0);
    // Also transition all dummy textures to SHADER_READ.
    plume::RenderTextureLayout d2l = plume::RenderTextureLayout::UNKNOWN;
    plume::RenderTextureLayout d3l = plume::RenderTextureLayout::UNKNOWN;
    plume::RenderTextureLayout dcl = plume::RenderTextureLayout::UNKNOWN;
    plume::RenderTextureLayout dal = plume::RenderTextureLayout::UNKNOWN;
    plume::RenderTextureLayout de2 = plume::RenderTextureLayout::UNKNOWN;
    plume::RenderTextureLayout de3 = plume::RenderTextureLayout::UNKNOWN;
    plume::RenderTextureLayout dec = plume::RenderTextureLayout::UNKNOWN;
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), dummy_2d_.get(), d2l,
                            plume::RenderTextureLayout::SHADER_READ);
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), dummy_3d_.get(), d3l,
                            plume::RenderTextureLayout::SHADER_READ);
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), dummy_cube_.get(), dcl,
                            plume::RenderTextureLayout::SHADER_READ);
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), dummy_array_.get(), dal,
                            plume::RenderTextureLayout::SHADER_READ);
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), dummy_exact_2d_.get(), de2,
                            plume::RenderTextureLayout::SHADER_READ);
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), dummy_exact_3d_.get(), de3,
                            plume::RenderTextureLayout::SHADER_READ);
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), dummy_exact_cube_.get(), dec,
                            plume::RenderTextureLayout::SHADER_READ);
    TransitionTextureLocked(guest_cmds_[guest_slot_].get(), primary_rt_.texture,
                            primary_rt_.layout, plume::RenderTextureLayout::SHADER_READ);
    for (rex::u32 i = 0; i < kPresentBuffers; ++i) {
      TransitionTextureLocked(guest_cmds_[guest_slot_].get(), present_color_[i].get(),
                              present_color_layout_[i], plume::RenderTextureLayout::SHADER_READ);
    }
    SubmitGuestCmdLocked();
    // Wait for init transitions to complete before any draw binds dummies.
    const rex::u32 init_slot = (guest_slot_ + kGuestSlots - 1u) % kGuestSlots;
    if (guest_submitted_[init_slot]) {
      WaitFenceLocked(guest_fences_[init_slot].get());
      guest_submitted_[init_slot] = false;
    }
  }

  initialized_ = true;
  SetActiveNativeRenderer(this);
  REXLOG_INFO("[NATIVE-REN] Initialized Plume '{}' renderer ({}x{} offscreen)",
              is_vulkan_ ? "Vulkan" : "D3D12", kOffscreenW, kOffscreenH);
  return true;
}

void NativeRenderer::Shutdown() {
  if (GetActiveNativeRenderer() == this) {
    SetActiveNativeRenderer(nullptr);
  }
  if (!device_ && !queue_) {
    return;
  }
  if (queue_) {
    if (cmd_open_) {
      SubmitGuestCmdLocked();
    }
    for (rex::u32 i = 0; i < kGuestSlots; ++i) {
      if (guest_submitted_[i] && guest_fences_[i]) {
        WaitFenceLocked(guest_fences_[i].get());
        guest_submitted_[i] = false;
      }
    }
  }
  LogStats();

  readback_buf_.reset();
  snapshot_swaps_.clear();
  snapshot_dir_.clear();

  pso_cache_.clear();
  failed_psos_.clear();
  shader_cache_.clear();
  failed_shaders_.clear();
  shader_reg_.clear();
  tex2d_cache_.clear();
  tex3d_cache_.clear();
  texcube_cache_.clear();
  sampler_cache_.clear();
  vb_cache_.clear();
  vb_cache_bytes_ = 0;
  for (rex::u32 i = 0; i < kGuestSlots; ++i) {
    cpu_readbacks_[i].active = false;
    cpu_readbacks_[i].buf.reset();
    cpu_readbacks_[i].buf_bytes = 0;
  }
  resolved_tex_by_phys_.clear();
  resolved_vas_.clear();
  dev_streams_.clear();
  cmdbuf_recordings_.clear();
  fb_pool_.clear();
  rt_pool_.clear();
  ds_pool_.clear();
  bound_fb_ = nullptr;
  primary_rt_ = {};
  primary_ds_ = {};
  in_tiling_ = false;
  suppress_tiling_resolves_ = false;
  tile_full_w_ = 0;
  tile_full_h_ = 0;
  guest_mem_base_ = nullptr;

  blit_pso_.reset();
  blit_vs_.reset();
  blit_ps_.reset();
  for (rex::u32 i = 0; i < kPresentBuffers; ++i) {
    blit_tex_sets_[i].reset();
  }
  blit_samp_set_.reset();
  blit_layout_.reset();
  blit_sampler_.reset();

  main_sets_.clear();
  main_layout_.reset();

  dummy_2d_view_.reset();
  dummy_2d_.reset();
  dummy_3d_view_.reset();
  dummy_3d_.reset();
  dummy_cube_view_.reset();
  dummy_cube_.reset();
  dummy_array_view_.reset();
  dummy_array_.reset();
  dummy_exact_2d_view_.reset();
  dummy_exact_2d_.reset();
  dummy_exact_3d_view_.reset();
  dummy_exact_3d_.reset();
  dummy_exact_cube_view_.reset();
  dummy_exact_cube_.reset();
  default_sampler_.reset();

  offscreen_fb_.reset();
  offscreen_color_.reset();
  offscreen_depth_.reset();
  for (rex::u32 i = 0; i < kPresentBuffers; ++i) {
    present_color_[i].reset();
    present_color_layout_[i] = plume::RenderTextureLayout::UNKNOWN;
  }

  for (rex::u32 i = 0; i < kGuestSlots; ++i) {
    if (upload_rings_[i] && upload_ptrs_[i]) {
      upload_rings_[i]->unmap();
      upload_ptrs_[i] = nullptr;
    }
    upload_rings_[i].reset();
    guest_cmds_[i].reset();
    guest_fences_[i].reset();
  }

  has_rendered_frame_.store(false, std::memory_order_release);
  present_read_idx_.store(0, std::memory_order_release);
  present_write_idx_ = 0;
  frame_resolved_ = false;
  cmd_open_ = false;
  fb_bound_ = false;
  initialized_ = false;
  device_ = nullptr;
  queue_ = nullptr;
  queue_mutex_ = nullptr;
}

bool NativeRenderer::CreatePipelineLayouts() {
  if (is_vulkan_) {
    // 4 fixed-size sets matching rexglue_shader*.hlsli [[vk::binding(b, set)]] rules.
    plume::RenderDescriptorRange set0_ranges[] = {
        {plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxTex2DSlots},
        {plume::RenderDescriptorRangeType::TEXTURE, 1, kMaxExact2DSlots},
    };
    plume::RenderDescriptorRange set1_ranges[] = {
        {plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxTex3DSlots},
        {plume::RenderDescriptorRangeType::TEXTURE, 1, kMaxTexArraySlots},
        {plume::RenderDescriptorRangeType::TEXTURE, 2, kMaxExact3DSlots},
        {plume::RenderDescriptorRangeType::TEXTURE, 3, kMaxExactArraySlots},
    };
    plume::RenderDescriptorRange set2_ranges[] = {
        {plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxTexCubeSlots},
        {plume::RenderDescriptorRangeType::TEXTURE, 1, kMaxExactCubeSlots},
    };
    plume::RenderDescriptorRange set3_ranges[] = {
        {plume::RenderDescriptorRangeType::SAMPLER, 0, kMaxSamplerSlots},
    };
    plume::RenderDescriptorSetDesc set_descs[] = {
        {set0_ranges, 2, false, 0},
        {set1_ranges, 4, false, 0},
        {set2_ranges, 2, false, 0},
        {set3_ranges, 1, false, 0},
    };
    plume::RenderPushConstantRange push_range(
        0, 0, 0, 24, plume::RenderShaderStageFlag::VERTEX | plume::RenderShaderStageFlag::PIXEL);
    plume::RenderPipelineLayoutDesc layout_desc;
    layout_desc.pushConstantRanges = &push_range;
    layout_desc.pushConstantRangesCount = 1;
    layout_desc.descriptorSetDescs = set_descs;
    layout_desc.descriptorSetDescsCount = 4;
    layout_desc.allowInputLayout = true;
    main_layout_ = device_->createPipelineLayout(layout_desc);
    if (!main_layout_) {
      return false;
    }
    main_sets_.resize(4);
    for (size_t i = 0; i < 4; ++i) {
      main_sets_[i] = device_->createDescriptorSet(set_descs[i]);
      if (!main_sets_[i]) {
        return false;
      }
    }
  } else {
    // D3D12: 10 boundless descriptor sets (space0..space9) + 3 root CBVs (b0,b1,b2 space4).
    plume::RenderDescriptorRange r0(plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxTex2DSlots);
    plume::RenderDescriptorRange r1(plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxTex3DSlots);
    plume::RenderDescriptorRange r2(plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxTexCubeSlots);
    plume::RenderDescriptorRange r3(plume::RenderDescriptorRangeType::SAMPLER, 0, kMaxSamplerSlots);
    plume::RenderDescriptorRange r4(plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxTexArraySlots);
    plume::RenderDescriptorRange r5(plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxExact2DSlots);
    plume::RenderDescriptorRange r6(plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxExact3DSlots);
    plume::RenderDescriptorRange r7(plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxExactCubeSlots);
    plume::RenderDescriptorRange r8(plume::RenderDescriptorRangeType::TEXTURE, 0, kMaxExactArraySlots);
    plume::RenderDescriptorRange r9(plume::RenderDescriptorRangeType::BYTE_ADDRESS_BUFFER, 0,
                                    kMaxVbDescSlots);
    plume::RenderDescriptorSetDesc set_descs[] = {
        {&r0, 1, true, kMaxTex2DSlots},
        {&r1, 1, true, kMaxTex3DSlots},
        {&r2, 1, true, kMaxTexCubeSlots},
        {&r3, 1, true, kMaxSamplerSlots},
        {&r4, 1, true, kMaxTexArraySlots},
        {&r5, 1, true, kMaxExact2DSlots},
        {&r6, 1, true, kMaxExact3DSlots},
        {&r7, 1, true, kMaxExactCubeSlots},
        {&r8, 1, true, kMaxExactArraySlots},
        {&r9, 1, true, kMaxVbDescSlots},
    };
    plume::RenderRootDescriptorDesc root_cbvs[] = {
        {0, 4, plume::RenderRootDescriptorType::CONSTANT_BUFFER},  // b0, space4 (VS)
        {1, 4, plume::RenderRootDescriptorType::CONSTANT_BUFFER},  // b1, space4 (PS)
        {2, 4, plume::RenderRootDescriptorType::CONSTANT_BUFFER},  // b2, space4 (Shared)
    };
    plume::RenderPipelineLayoutDesc layout_desc;
    layout_desc.descriptorSetDescs = set_descs;
    layout_desc.descriptorSetDescsCount = 10;
    layout_desc.rootDescriptorDescs = root_cbvs;
    layout_desc.rootDescriptorDescsCount = 3;
    layout_desc.allowInputLayout = true;
    main_layout_ = device_->createPipelineLayout(layout_desc);
    if (!main_layout_) {
      return false;
    }
    main_sets_.resize(10);
    for (size_t i = 0; i < 10; ++i) {
      main_sets_[i] = device_->createDescriptorSet(set_descs[i]);
      if (!main_sets_[i]) {
        return false;
      }
    }
  }
  return true;
}

bool NativeRenderer::CreateOffscreenTargets() {
  plume::RenderClearValue col_clear =
      plume::RenderClearValue::Color(plume::RenderColor(0.0f, 0.0f, 0.0f, 1.0f),
                                     plume::RenderFormat::R8G8B8A8_UNORM);
  offscreen_color_ = device_->createTexture(plume::RenderTextureDesc::ColorTarget(
      kOffscreenW, kOffscreenH, plume::RenderFormat::R8G8B8A8_UNORM, plume::RenderMultisampling(),
      &col_clear));
  // Pass nullptr for optimizedClearValue because D32_FLOAT_S8_UINT uses R32G8X24_TYPELESS on D3D12.
  offscreen_depth_ = device_->createTexture(plume::RenderTextureDesc::DepthTarget(
      kOffscreenW, kOffscreenH, plume::RenderFormat::D32_FLOAT_S8_UINT,
      plume::RenderMultisampling(), nullptr));
  if (!offscreen_color_ || !offscreen_depth_) {
    return false;
  }
  const plume::RenderTexture* col_ptr = offscreen_color_.get();
  plume::RenderFramebufferDesc fb_desc(&col_ptr, 1, offscreen_depth_.get());
  offscreen_fb_ = device_->createFramebuffer(fb_desc);
  if (!offscreen_fb_) {
    return false;
  }
  offscreen_color_layout_ = plume::RenderTextureLayout::UNKNOWN;
  offscreen_depth_layout_ = plume::RenderTextureLayout::UNKNOWN;

  primary_rt_ = {};
  primary_rt_.texture = offscreen_color_.get();
  primary_rt_.edram_base = 0;
  primary_rt_.width = kOffscreenW;
  primary_rt_.height = kOffscreenH;
  primary_rt_.format = plume::RenderFormat::R8G8B8A8_UNORM;
  primary_rt_.layout = plume::RenderTextureLayout::UNKNOWN;
  primary_rt_.is_depth = false;

  primary_ds_ = {};
  primary_ds_.texture = offscreen_depth_.get();
  primary_ds_.edram_base = 0;
  primary_ds_.width = kOffscreenW;
  primary_ds_.height = kOffscreenH;
  primary_ds_.format = plume::RenderFormat::D32_FLOAT_S8_UINT;
  primary_ds_.layout = plume::RenderTextureLayout::UNKNOWN;
  primary_ds_.is_depth = true;

  rt_pool_.clear();
  ds_pool_.clear();
  fb_pool_.clear();
  bound_fb_ = nullptr;

  for (rex::u32 i = 0; i < kPresentBuffers; ++i) {
    present_color_[i] = device_->createTexture(plume::RenderTextureDesc::Texture2D(
        kOffscreenW, kOffscreenH, 1, plume::RenderFormat::R8G8B8A8_UNORM));
    if (!present_color_[i]) {
      return false;
    }
    present_color_layout_[i] = plume::RenderTextureLayout::UNKNOWN;
  }
  present_write_idx_ = 0;
  present_read_idx_.store(0, std::memory_order_release);
  frame_resolved_ = false;
  return true;
}

bool NativeRenderer::CreateDummyResources() {
  dummy_2d_ =
      device_->createTexture(plume::RenderTextureDesc::Texture2D(1, 1, 1, plume::RenderFormat::R8G8B8A8_UNORM));
  dummy_3d_ = device_->createTexture(
      plume::RenderTextureDesc::Texture3D(1, 1, 1, 1, plume::RenderFormat::R8G8B8A8_UNORM));
  dummy_cube_ = device_->createTexture(plume::RenderTextureDesc::Texture(
      plume::RenderTextureDimension::TEXTURE_2D, 1, 1, 1, 1, 6,
      plume::RenderFormat::R8G8B8A8_UNORM, plume::RenderTextureFlag::CUBE));
  dummy_array_ = device_->createTexture(plume::RenderTextureDesc::Texture(
      plume::RenderTextureDimension::TEXTURE_2D, 1, 1, 1, 1, 1,
      plume::RenderFormat::R8G8B8A8_UNORM));
  dummy_exact_2d_ =
      device_->createTexture(plume::RenderTextureDesc::Texture2D(1, 1, 1, plume::RenderFormat::R32_UINT));
  dummy_exact_3d_ = device_->createTexture(
      plume::RenderTextureDesc::Texture3D(1, 1, 1, 1, plume::RenderFormat::R32_UINT));
  dummy_exact_cube_ = device_->createTexture(plume::RenderTextureDesc::Texture(
      plume::RenderTextureDimension::TEXTURE_2D, 1, 1, 1, 1, 6, plume::RenderFormat::R32_UINT,
      plume::RenderTextureFlag::CUBE));

  if (!dummy_2d_ || !dummy_3d_ || !dummy_cube_ || !dummy_array_ || !dummy_exact_2d_ ||
      !dummy_exact_3d_ || !dummy_exact_cube_) {
    return false;
  }

  dummy_2d_view_ = dummy_2d_->createTextureView(
      plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::R8G8B8A8_UNORM));
  dummy_3d_view_ = dummy_3d_->createTextureView(
      plume::RenderTextureViewDesc::Texture3D(plume::RenderFormat::R8G8B8A8_UNORM));
  dummy_cube_view_ = dummy_cube_->createTextureView(
      plume::RenderTextureViewDesc::TextureCube(plume::RenderFormat::R8G8B8A8_UNORM));
  {
    plume::RenderTextureViewDesc av{};
    av.format = plume::RenderFormat::R8G8B8A8_UNORM;
    av.dimension = plume::RenderTextureViewDimension::TEXTURE_2D;
    av.arraySize = 1;
    dummy_array_view_ = dummy_array_->createTextureView(av);
  }
  dummy_exact_2d_view_ = dummy_exact_2d_->createTextureView(
      plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::R32_UINT));
  dummy_exact_3d_view_ = dummy_exact_3d_->createTextureView(
      plume::RenderTextureViewDesc::Texture3D(plume::RenderFormat::R32_UINT));
  {
    plume::RenderTextureViewDesc cv{};
    cv.format = plume::RenderFormat::R32_UINT;
    cv.dimension = plume::RenderTextureViewDimension::TEXTURE_2D;
    cv.arraySize = 6;
    dummy_exact_cube_view_ = dummy_exact_cube_->createTextureView(cv);
  }

  plume::RenderSamplerDesc samp_desc;
  samp_desc.minFilter = plume::RenderFilter::LINEAR;
  samp_desc.magFilter = plume::RenderFilter::LINEAR;
  samp_desc.mipmapMode = plume::RenderMipmapMode::LINEAR;
  samp_desc.addressU = plume::RenderTextureAddressMode::CLAMP;
  samp_desc.addressV = plume::RenderTextureAddressMode::CLAMP;
  samp_desc.addressW = plume::RenderTextureAddressMode::CLAMP;
  default_sampler_ = device_->createSampler(samp_desc);
  if (!default_sampler_) {
    return false;
  }

  const auto kRead = plume::RenderTextureLayout::SHADER_READ;
  if (is_vulkan_) {
    // Initialize every slot on Vulkan so no descriptor is ever undefined.
    for (rex::u32 i = 0; i < kMaxTex2DSlots; ++i) {
      main_sets_[0]->setTexture(i, dummy_2d_.get(), kRead, dummy_2d_view_.get());
    }
    for (rex::u32 i = 0; i < kMaxExact2DSlots; ++i) {
      main_sets_[0]->setTexture(kMaxTex2DSlots + i, dummy_exact_2d_.get(), kRead,
                                dummy_exact_2d_view_.get());
    }
    for (rex::u32 i = 0; i < kMaxTex3DSlots; ++i) {
      main_sets_[1]->setTexture(i, dummy_3d_.get(), kRead, dummy_3d_view_.get());
    }
    for (rex::u32 i = 0; i < kMaxTexArraySlots; ++i) {
      main_sets_[1]->setTexture(kMaxTex3DSlots + i, dummy_array_.get(), kRead,
                                dummy_array_view_.get());
    }
    for (rex::u32 i = 0; i < kMaxExact3DSlots; ++i) {
      main_sets_[1]->setTexture(kMaxTex3DSlots + kMaxTexArraySlots + i, dummy_exact_3d_.get(),
                                kRead, dummy_exact_3d_view_.get());
    }
    for (rex::u32 i = 0; i < kMaxExactArraySlots; ++i) {
      main_sets_[1]->setTexture(kMaxTex3DSlots + kMaxTexArraySlots + kMaxExact3DSlots + i,
                                dummy_exact_2d_.get(), kRead, dummy_exact_2d_view_.get());
    }
    for (rex::u32 i = 0; i < kMaxTexCubeSlots; ++i) {
      main_sets_[2]->setTexture(i, dummy_cube_.get(), kRead, dummy_cube_view_.get());
    }
    for (rex::u32 i = 0; i < kMaxExactCubeSlots; ++i) {
      main_sets_[2]->setTexture(kMaxTexCubeSlots + i, dummy_exact_cube_.get(), kRead,
                                dummy_exact_cube_view_.get());
    }
    for (rex::u32 i = 0; i < kMaxSamplerSlots; ++i) {
      main_sets_[3]->setSampler(i, default_sampler_.get());
    }
    // Slot 1 = offscreen_color_ (resolved RT sampling fallback).
    main_sets_[0]->setTexture(1, offscreen_color_.get(), kRead);
  } else {
    main_sets_[0]->setTexture(0, dummy_2d_.get(), kRead, dummy_2d_view_.get());
    main_sets_[0]->setTexture(1, offscreen_color_.get(), kRead);
    main_sets_[1]->setTexture(0, dummy_3d_.get(), kRead, dummy_3d_view_.get());
    main_sets_[2]->setTexture(0, dummy_cube_.get(), kRead, dummy_cube_view_.get());
    main_sets_[3]->setSampler(0, default_sampler_.get());
    main_sets_[4]->setTexture(0, dummy_array_.get(), kRead, dummy_array_view_.get());
    main_sets_[5]->setTexture(0, dummy_exact_2d_.get(), kRead, dummy_exact_2d_view_.get());
    main_sets_[6]->setTexture(0, dummy_exact_3d_.get(), kRead, dummy_exact_3d_view_.get());
    main_sets_[7]->setTexture(0, dummy_exact_cube_.get(), kRead, dummy_exact_cube_view_.get());
    main_sets_[8]->setTexture(0, dummy_exact_2d_.get(), kRead, dummy_exact_2d_view_.get());
  }
  resolved_color_desc_index_ = 1;
  return true;
}

bool NativeRenderer::CreatePresentBlitPipeline() {
#ifdef N09_HAS_SHADER_CACHE
  plume::RenderDescriptorRange tex_range(plume::RenderDescriptorRangeType::TEXTURE, 0, 1);
  plume::RenderDescriptorRange samp_range(plume::RenderDescriptorRangeType::SAMPLER, 0, 1);
  plume::RenderDescriptorSetDesc set_descs[] = {
      {&tex_range, 1, false, 0},
      {&samp_range, 1, false, 0},
  };
  plume::RenderPipelineLayoutDesc layout_desc;
  layout_desc.descriptorSetDescs = set_descs;
  layout_desc.descriptorSetDescsCount = 2;
  blit_layout_ = device_->createPipelineLayout(layout_desc);
  if (!blit_layout_) {
    REXLOG_WARN("[NATIVE-REN] blit: createPipelineLayout failed");
    return false;
  }

  for (rex::u32 i = 0; i < kPresentBuffers; ++i) {
    blit_tex_sets_[i] = device_->createDescriptorSet(set_descs[0]);
    if (!blit_tex_sets_[i]) {
      REXLOG_WARN("[NATIVE-REN] blit: createDescriptorSet(tex[{}]) failed", i);
      return false;
    }
  }
  blit_samp_set_ = device_->createDescriptorSet(set_descs[1]);
  if (!blit_samp_set_) {
    REXLOG_WARN("[NATIVE-REN] blit: createDescriptorSet(samp) failed");
    return false;
  }

  plume::RenderSamplerDesc samp_desc;
  samp_desc.minFilter = plume::RenderFilter::LINEAR;
  samp_desc.magFilter = plume::RenderFilter::LINEAR;
  samp_desc.mipmapMode = plume::RenderMipmapMode::NEAREST;
  samp_desc.addressU = plume::RenderTextureAddressMode::CLAMP;
  samp_desc.addressV = plume::RenderTextureAddressMode::CLAMP;
  samp_desc.addressW = plume::RenderTextureAddressMode::CLAMP;
  blit_sampler_ = device_->createSampler(samp_desc);
  if (!blit_sampler_) {
    REXLOG_WARN("[NATIVE-REN] blit: createSampler failed");
    return false;
  }

  for (rex::u32 i = 0; i < kPresentBuffers; ++i) {
    blit_tex_sets_[i]->setTexture(0, present_color_[i].get(),
                                  plume::RenderTextureLayout::SHADER_READ);
  }
  blit_samp_set_->setSampler(0, blit_sampler_.get());

  if (is_vulkan_) {
    blit_vs_ = device_->createShader(kVsSpirv, sizeof(kVsSpirv), "VSMain",
                                     plume::RenderShaderFormat::SPIRV);
    blit_ps_ = device_->createShader(kPsSpirv, sizeof(kPsSpirv), "PSMain",
                                     plume::RenderShaderFormat::SPIRV);
  } else {
    blit_vs_ = device_->createShader(kVsDxil, sizeof(kVsDxil), "VSMain",
                                     plume::RenderShaderFormat::DXIL);
    blit_ps_ = device_->createShader(kPsDxil, sizeof(kPsDxil), "PSMain",
                                     plume::RenderShaderFormat::DXIL);
  }
  if (!blit_vs_ || !blit_ps_) {
    REXLOG_WARN("[NATIVE-REN] blit: createShader failed (vs={} ps={})",
                blit_vs_ != nullptr, blit_ps_ != nullptr);
    return false;
  }

  plume::RenderGraphicsPipelineDesc pso_desc{};
  pso_desc.pipelineLayout = blit_layout_.get();
  pso_desc.vertexShader = blit_vs_.get();
  pso_desc.pixelShader = blit_ps_.get();
  pso_desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
  pso_desc.cullMode = plume::RenderCullMode::NONE;
  pso_desc.frontFace = plume::RenderFrontFace::CLOCKWISE;
  pso_desc.depthEnabled = false;
  pso_desc.depthWriteEnabled = false;
  pso_desc.renderTargetCount = 1;
  pso_desc.renderTargetFormat[0] = plume::RenderFormat::B8G8R8A8_UNORM;
  pso_desc.renderTargetBlend[0] = plume::RenderBlendDesc::Copy();
  blit_pso_ = device_->createGraphicsPipeline(pso_desc);
  if (!blit_pso_) {
    REXLOG_WARN("[NATIVE-REN] blit: createGraphicsPipeline failed");
  }
  return blit_pso_ != nullptr;
#else
  return false;
#endif
}

void NativeRenderer::InitSnapshotConfig() {
  snapshot_swaps_.clear();
  snapshot_dir_.clear();
  readback_buf_.reset();

  const char* swaps_env = std::getenv("N09_SNAPSHOT_SWAPS");
  const char* dir_env = std::getenv("N09_SNAPSHOT_DIR");
  if (!swaps_env || !*swaps_env || !dir_env || !*dir_env) {
    return;
  }

  std::stringstream ss(swaps_env);
  std::string tok;
  while (std::getline(ss, tok, ',')) {
    char* end = nullptr;
    const unsigned long long n = std::strtoull(tok.c_str(), &end, 10);
    if (end != tok.c_str() && n > 0) {
      snapshot_swaps_.insert(static_cast<rex::u64>(n));
    }
  }
  if (snapshot_swaps_.empty()) {
    return;
  }
  snapshot_dir_ = dir_env;
  std::error_code ec;
  std::filesystem::create_directories(snapshot_dir_, ec);
  readback_buf_ = device_->createBuffer(
      plume::RenderBufferDesc::ReadbackBuffer(static_cast<rex::u64>(kOffscreenW) * kOffscreenH * 4ull));
  if (readback_buf_) {
    REXLOG_INFO("[NATIVE-REN] Snapshot capture armed: {} target swaps -> '{}'",
                snapshot_swaps_.size(), snapshot_dir_);
  }
}

void NativeRenderer::WriteSnapshotPPM(rex::u64 swap_num) {
  if (!readback_buf_ || snapshot_dir_.empty()) {
    return;
  }
  const rex::u8* src = static_cast<const rex::u8*>(readback_buf_->map());
  if (!src) {
    REXLOG_WARN("[NATIVE-REN] Failed to map readback buffer for swap {}", swap_num);
    return;
  }
  const char* backend = is_vulkan_ ? "vulkan" : "d3d12";
  char path[512]{};
  std::snprintf(path, sizeof(path), "%s/%s_swap_%llu.ppm", snapshot_dir_.c_str(), backend,
                static_cast<unsigned long long>(swap_num));
  FILE* fp = std::fopen(path, "wb");
  if (fp) {
    std::fprintf(fp, "P6\n%u %u\n255\n", kOffscreenW, kOffscreenH);
    std::vector<rex::u8> rgb(static_cast<size_t>(kOffscreenW) * 3u);
    for (rex::u32 y = 0; y < kOffscreenH; ++y) {
      const rex::u8* row = src + static_cast<size_t>(y) * kOffscreenW * 4u;
      for (rex::u32 x = 0; x < kOffscreenW; ++x) {
        rgb[x * 3 + 0] = row[x * 4 + 0];
        rgb[x * 3 + 1] = row[x * 4 + 1];
        rgb[x * 3 + 2] = row[x * 4 + 2];
      }
      std::fwrite(rgb.data(), 1, rgb.size(), fp);
    }
    std::fclose(fp);
    REXLOG_INFO("[NATIVE-REN] Saved snapshot -> {}", path);
  } else {
    REXLOG_WARN("[NATIVE-REN] Failed to open snapshot file '{}'", path);
  }
  readback_buf_->unmap();
}

void NativeRenderer::WaitFenceLocked(plume::RenderCommandFence* fence) {
  if (!queue_ || !fence) {
    return;
  }
  if (queue_mutex_) {
    std::lock_guard qlock(*queue_mutex_);
    queue_->waitForCommandFence(fence);
  } else {
    queue_->waitForCommandFence(fence);
  }
}

void NativeRenderer::CompleteCpuReadbackLocked(rex::u32 slot, rex::u8* base) {
  PendingCpuReadback& rb = cpu_readbacks_[slot];
  if (!rb.active || !rb.buf || !base || !IsValidGuestPtr(rb.guest_va)) {
    return;
  }
  rb.active = false;
  const rex::u32 pitch = (rb.pitch_texels >= rb.width) ? rb.pitch_texels : rb.width;
  size_t dst_limit = static_cast<size_t>(AlignUpU32(pitch, 32u)) * AlignUpU32(rb.height, 32u) * 4u;
  const void* mapped = rb.buf->map();
  if (!mapped) {
    return;
  }
  xenos::TileAndSwap2DR32F(static_cast<const rex::u8*>(mapped), rb.row_pitch, rb.src_bpp,
                           base + rb.guest_va, dst_limit, rb.width, rb.height, pitch, rb.tiled,
                           rb.endian);
  rb.buf->unmap();
  stat_cpu_readbacks_.fetch_add(1, std::memory_order_relaxed);
}

void NativeRenderer::FlushMidFrameUploadRingLocked() {
  if (!cmd_open_) {
    return;
  }
  // Ensure any previously recorded GPU work completes before reusing the next slot's ring.
  SubmitGuestCmdLocked();
  stat_ring_flushes_.fetch_add(1, std::memory_order_relaxed);
  BeginGuestCmdLocked();
}

void NativeRenderer::EvictVbCacheIfNeededLocked(rex::u64 need_bytes) {
  if (vb_cache_bytes_ + need_bytes <= kMaxVbCacheBytes) {
    return;
  }
  const rex::u64 cur_swap = stat_swaps_.load(std::memory_order_relaxed);
  for (auto it = vb_cache_.begin();
       it != vb_cache_.end() && vb_cache_bytes_ + need_bytes > kMaxVbCacheBytes;) {
    // Only evict entries not used in the last 2 swaps to avoid freeing an in-flight buffer.
    if (cur_swap > it->second.last_use_frame + 2u) {
      vb_cache_bytes_ -= it->second.bytes;
      it = vb_cache_.erase(it);
    } else {
      ++it;
    }
  }
}

bool NativeRenderer::BeginGuestCmdLocked() {
  if (cmd_open_) {
    return true;
  }
  if (guest_submitted_[guest_slot_]) {
    WaitFenceLocked(guest_fences_[guest_slot_].get());
    guest_submitted_[guest_slot_] = false;
    CompleteCpuReadbackLocked(guest_slot_, guest_mem_base_);
  }
  upload_cursor_ = 0;
  guest_cmds_[guest_slot_]->begin();
  cmd_open_ = true;
  fb_bound_ = false;
  bound_fb_ = nullptr;
  frame_resolved_ = false;
  return true;
}

void NativeRenderer::CopyOffscreenToPresentLocked() {
  plume::RenderCommandList* cmd = guest_cmds_[guest_slot_].get();
  TransitionTextureLocked(cmd, primary_rt_.texture, primary_rt_.layout,
                          plume::RenderTextureLayout::COPY_SOURCE);
  TransitionTextureLocked(cmd, present_color_[present_write_idx_].get(),
                          present_color_layout_[present_write_idx_],
                          plume::RenderTextureLayout::COPY_DEST);
  cmd->copyTexture(present_color_[present_write_idx_].get(), primary_rt_.texture);
  TransitionTextureLocked(cmd, present_color_[present_write_idx_].get(),
                          present_color_layout_[present_write_idx_],
                          plume::RenderTextureLayout::SHADER_READ);
  bound_fb_ = nullptr;
  fb_bound_ = false;
  frame_resolved_ = true;
}

void NativeRenderer::SubmitGuestCmdLocked() {
  if (!cmd_open_) {
    return;
  }
  TransitionTextureLocked(guest_cmds_[guest_slot_].get(), primary_rt_.texture,
                          primary_rt_.layout, plume::RenderTextureLayout::SHADER_READ);
  guest_cmds_[guest_slot_]->end();
  const plume::RenderCommandList* list_ptr = guest_cmds_[guest_slot_].get();
  if (queue_mutex_) {
    std::lock_guard qlock(*queue_mutex_);
    queue_->executeCommandLists(&list_ptr, 1, nullptr, 0, nullptr, 0,
                                guest_fences_[guest_slot_].get());
  } else {
    queue_->executeCommandLists(&list_ptr, 1, nullptr, 0, nullptr, 0,
                                guest_fences_[guest_slot_].get());
  }
  guest_submitted_[guest_slot_] = true;
  guest_slot_ = (guest_slot_ + 1u) % kGuestSlots;
  cmd_open_ = false;
  fb_bound_ = false;
  bound_fb_ = nullptr;
}

NativeRenderer::UploadAlloc NativeRenderer::AllocUploadLocked(rex::u64 bytes, rex::u64 align) {
  UploadAlloc out{};
  if (!upload_ptrs_[guest_slot_] || bytes == 0 || bytes > kUploadRingBytes) {
    return out;
  }
  const rex::u64 aligned = AlignUpU64(upload_cursor_, align);
  if (aligned + bytes > kUploadRingBytes) {
    return out;
  }
  out.cpu = static_cast<rex::u8*>(upload_ptrs_[guest_slot_]) + aligned;
  out.offset = aligned;
  out.gpu_addr = upload_addrs_[guest_slot_] + aligned;
  out.buffer = upload_rings_[guest_slot_].get();
  upload_cursor_ = aligned + bytes;
  return out;
}

void NativeRenderer::TransitionTextureLocked(plume::RenderCommandList* cmd,
                                             plume::RenderTexture* tex,
                                             plume::RenderTextureLayout& cur,
                                             plume::RenderTextureLayout next) {
  if (!cmd || !tex || cur == next) {
    return;
  }
  plume::RenderBarrierStages stages = plume::RenderBarrierStage::GRAPHICS;
  if (next == plume::RenderTextureLayout::COPY_DEST ||
      next == plume::RenderTextureLayout::COPY_SOURCE) {
    stages = plume::RenderBarrierStage::COPY;
  }
  cmd->barriers(stages, plume::RenderTextureBarrier(tex, next));
  cur = next;
}

plume::RenderShader* NativeRenderer::GetOrCreateShaderLocked(rex::u64 hash, bool is_vs) {
  const ShaderKey key{hash, is_vs};
  auto it = shader_cache_.find(key);
  if (it != shader_cache_.end()) {
    return it->second.get();
  }
  if (failed_shaders_.count(key) != 0) {
    return nullptr;
  }
#ifdef N09_HAS_SHADER_CACHE
  std::span<const rex::u8> bytes;
  bool used_fast_exact = false;
  if (!is_vs) {
    bytes = exact_fast_shaders::FindFastExactShader(hash, is_vulkan_);
    if (!bytes.empty()) {
      used_fast_exact = true;
    }
  }
  const rex::xenos::ShaderCacheEntry* entry = nullptr;
  if (bytes.empty()) {
    entry = REX_SHADER_CACHE().FindEntry(hash);
    if (!entry) {
      failed_shaders_.insert(key);
      return nullptr;
    }
    bytes = is_vulkan_ ? spirv_objects_.Get(*entry) : dxil_objects_.Get(*entry);
  }
  if (bytes.empty()) {
    failed_shaders_.insert(key);
    return nullptr;
  }
  auto sh = device_->createShader(
      bytes.data(), bytes.size(), "main",
      is_vulkan_ ? plume::RenderShaderFormat::SPIRV : plume::RenderShaderFormat::DXIL);
  if (!sh) {
    REXLOG_WARN("[NATIVE-REN] createShader failed for hash=0x{:016X} ({})", hash,
                is_vs ? "VS" : "PS");
    failed_shaders_.insert(key);
    return nullptr;
  }
  if (used_fast_exact) {
    static std::atomic<rex::u32> s_fast_exact_log{0};
    const rex::u32 c = s_fast_exact_log.fetch_add(1, std::memory_order_relaxed);
    if (c < 16u) {
      REXLOG_INFO("[NATIVE-REN] Loaded fast-exact override PS 0x{:016X} ({} B, {})", hash,
                  bytes.size(), is_vulkan_ ? "SPIR-V" : "DXIL");
    }
  }
  stat_shaders_created_.fetch_add(1, std::memory_order_relaxed);
  plume::RenderShader* ptr = sh.get();
  shader_cache_.emplace(key, std::move(sh));
  return ptr;
#else
  failed_shaders_.insert(key);
  return nullptr;
#endif
}

plume::RenderPipeline* NativeRenderer::GetOrCreatePsoLocked(
    const PsoKey& key, plume::RenderShader* vs, plume::RenderShader* ps,
    const std::vector<plume::RenderInputElement>& elements,
    const std::vector<plume::RenderInputSlot>& slots) {
  auto it = pso_cache_.find(key);
  if (it != pso_cache_.end()) {
    return it->second.get();
  }
  if (failed_psos_.count(key) != 0) {
    return nullptr;
  }

  const bool stencil_en = (key.rb_depth & 1u) != 0u;
  const bool z_enable = ((key.rb_depth >> 1) & 1u) != 0u;
  const bool z_write = ((key.rb_depth >> 2) & 1u) != 0u;
  const rex::u32 z_func_raw = (key.rb_depth >> 4) & 7u;
  const bool backface_en = ((key.rb_depth >> 7) & 1u) != 0u;
  const rex::u32 st_func = (key.rb_depth >> 8) & 7u;
  const rex::u32 st_fail = (key.rb_depth >> 11) & 7u;
  const rex::u32 st_zpass = (key.rb_depth >> 14) & 7u;
  const rex::u32 st_zfail = (key.rb_depth >> 17) & 7u;
  const rex::u32 st_func_bf = (key.rb_depth >> 20) & 7u;
  const rex::u32 st_fail_bf = (key.rb_depth >> 23) & 7u;
  const rex::u32 st_zpass_bf = (key.rb_depth >> 26) & 7u;
  const rex::u32 st_zfail_bf = (key.rb_depth >> 29) & 7u;

  const bool cull_front = (key.cull_face & 1u) != 0u;
  const bool cull_back = (key.cull_face & 2u) != 0u;
  const bool face_cw = (key.cull_face & 4u) != 0u;

  const bool has_ds = (key.ds_format != plume::RenderFormat::UNKNOWN);
  plume::RenderGraphicsPipelineDesc desc{};
  desc.pipelineLayout = main_layout_.get();
  desc.vertexShader = vs;
  desc.pixelShader = key.has_ps ? ps : nullptr;
  desc.depthEnabled = z_enable && has_ds;
  desc.depthWriteEnabled = z_write && has_ds;
  desc.depthFunction = MapXenosCompare(z_func_raw);
  desc.depthClipEnabled = true;
  desc.stencilEnabled = stencil_en && has_ds;
  desc.stencilReference = key.rb_stencil_refmask & 0xFFu;
  desc.stencilReadMask = (key.rb_stencil_refmask >> 8) & 0xFFu;
  desc.stencilWriteMask = (key.rb_stencil_refmask >> 16) & 0xFFu;
  desc.stencilFrontFace = {MapXenosStencilOp(st_zpass), MapXenosStencilOp(st_fail),
                           MapXenosStencilOp(st_zfail), MapXenosCompare(st_func)};
  desc.stencilBackFace = backface_en
                             ? plume::RenderStencilFaceDesc{MapXenosStencilOp(st_zpass_bf),
                                                            MapXenosStencilOp(st_fail_bf),
                                                            MapXenosStencilOp(st_zfail_bf),
                                                            MapXenosCompare(st_func_bf)}
                             : desc.stencilFrontFace;
  desc.primitiveTopology = key.topology;
  if (cull_front && !cull_back) {
    desc.cullMode = plume::RenderCullMode::FRONT;
  } else if (cull_back && !cull_front) {
    desc.cullMode = plume::RenderCullMode::BACK;
  } else {
    desc.cullMode = plume::RenderCullMode::NONE;
  }
  desc.frontFace =
      face_cw ? plume::RenderFrontFace::CLOCKWISE : plume::RenderFrontFace::COUNTER_CLOCKWISE;
  desc.renderTargetCount = key.rt_count;
  desc.depthTargetFormat = key.ds_format;
  for (rex::u32 i = 0; i < key.rt_count && i < 4u; ++i) {
    desc.renderTargetFormat[i] = key.rt_formats[i];
    const rex::u32 bc = key.rb_blend[i];
    const rex::u32 src_c = bc & 0x1Fu;
    const rex::u32 op_c = (bc >> 5) & 7u;
    const rex::u32 dst_c = (bc >> 8) & 0x1Fu;
    const rex::u32 src_a = (bc >> 16) & 0x1Fu;
    const rex::u32 op_a = (bc >> 21) & 7u;
    const rex::u32 dst_a = (bc >> 24) & 0x1Fu;
    const bool blend_on = !(src_c == 1u && dst_c == 0u && op_c == 0u && src_a == 1u &&
                            dst_a == 0u && op_a == 0u);
    desc.renderTargetBlend[i].blendEnabled = blend_on;
    desc.renderTargetBlend[i].srcBlend = MapXenosBlendFactor(src_c);
    desc.renderTargetBlend[i].dstBlend = MapXenosBlendFactor(dst_c);
    desc.renderTargetBlend[i].blendOp = MapXenosBlendOp(op_c);
    desc.renderTargetBlend[i].srcBlendAlpha = MapXenosBlendFactor(src_a);
    desc.renderTargetBlend[i].dstBlendAlpha = MapXenosBlendFactor(dst_a);
    desc.renderTargetBlend[i].blendOpAlpha = MapXenosBlendOp(op_a);
    desc.renderTargetBlend[i].renderTargetWriteMask =
        static_cast<uint8_t>((key.color_mask >> (i * 4u)) & 0xFu);
  }
  desc.inputSlots = slots.empty() ? nullptr : slots.data();
  desc.inputSlotsCount = static_cast<uint32_t>(slots.size());
  desc.inputElements = elements.empty() ? nullptr : elements.data();
  desc.inputElementsCount = static_cast<uint32_t>(elements.size());

  auto pso = device_->createGraphicsPipeline(desc);
  if (!pso) {
    REXLOG_WARN(
        "[NATIVE-REN] createGraphicsPipeline failed (vs=0x{:016X} ps=0x{:016X} rt_cnt={} "
        "rt_fmt=[{},{},{},{}] ds_fmt={} z_en={} st_en={} slots={} elems={})",
        key.vs_hash, key.ps_hash, key.rt_count, static_cast<unsigned>(key.rt_formats[0]),
        static_cast<unsigned>(key.rt_formats[1]), static_cast<unsigned>(key.rt_formats[2]),
        static_cast<unsigned>(key.rt_formats[3]), static_cast<unsigned>(key.ds_format),
        desc.depthEnabled ? 1 : 0, desc.stencilEnabled ? 1 : 0, slots.size(), elements.size());
    for (const auto& sl : slots) {
      REXLOG_WARN("[NATIVE-REN]   Slot idx={} stride={}", sl.index, sl.stride);
    }
    for (const auto& el : elements) {
      REXLOG_WARN("[NATIVE-REN]   Elem {}{} loc={} fmt={} slot={} off={}",
                  el.semanticName ? el.semanticName : "?", el.semanticIndex, el.location,
                  static_cast<unsigned>(el.format), el.slotIndex, el.alignedByteOffset);
    }
    failed_psos_.insert(key);
    return nullptr;
  }
  stat_psos_created_.fetch_add(1, std::memory_order_relaxed);
  plume::RenderPipeline* ptr = pso.get();
  pso_cache_.emplace(key, std::move(pso));
  return ptr;
}

bool NativeRenderer::UploadTextureDataLocked(plume::RenderTexture* tex,
                                             plume::RenderTextureLayout& cur_layout,
                                             const rex::u32 fetch_words[6], rex::u32 width,
                                             rex::u32 height, plume::RenderFormat dst_fmt,
                                             rex::u8* base) {
  const xenos::XenosTexFetch f = xenos::DecodeTexFetch(fetch_words);
  const xenos::DecodedTexFormat fi = xenos::DecodeTexFormat(f.data_format);
  if (!IsValidGuestPtr(f.guest_va) || width == 0 || height == 0) {
    return false;
  }
  const rex::u32 wb = (width + fi.block_size - 1u) / fi.block_size;
  const rex::u32 hb = (height + fi.block_size - 1u) / fi.block_size;
  const rex::u32 src_pitch_tex = f.pitch_texels ? f.pitch_texels : width;
  const rex::u32 src_pitch_blocks =
      std::max((src_pitch_tex + fi.block_size - 1u) / fi.block_size, wb);
  const rex::u32 dst_bpp_or_bpb = fi.bytes_per_block;
  const rex::u32 out_bpb =
      (f.data_format == 15u) ? 4u : dst_bpp_or_bpb;  // 4444 unpacked to RGBA8
  const rex::u32 dst_row_pitch = AlignUpU32(wb * out_bpb, 256u);
  const rex::u64 total_bytes = static_cast<rex::u64>(dst_row_pitch) * hb;
  if (total_bytes <= kUploadRingBytes &&
      AlignUpU64(upload_cursor_, 512u) + total_bytes > kUploadRingBytes) {
    FlushMidFrameUploadRingLocked();
  }
  const UploadAlloc up = AllocUploadLocked(total_bytes, 512u);
  if (!up.cpu) {
    return false;
  }

  const size_t src_limit =
      static_cast<size_t>(AlignUpU32(src_pitch_blocks * fi.bytes_per_block, 1u)) *
      (f.tiled ? AlignUpU32(hb, 32u) : hb);
  xenos::UntileAndSwap2D(base + f.guest_va, src_limit, static_cast<rex::u8*>(up.cpu),
                         dst_row_pitch, wb, hb, src_pitch_blocks, fi.bytes_per_block, f.tiled,
                         f.endian);
  if (f.data_format == 15u) {
    UnpackSpecialTex2D(static_cast<const rex::u8*>(up.cpu), dst_row_pitch,
                       static_cast<rex::u8*>(up.cpu), width, height, f.data_format);
  }

  const rex::u32 row_blocks = dst_row_pitch / out_bpb;
  const rex::u32 row_width_texels = row_blocks * fi.block_size;

  plume::RenderCommandList* cmd = guest_cmds_[guest_slot_].get();
  TransitionTextureLocked(cmd, tex, cur_layout, plume::RenderTextureLayout::COPY_DEST);
  cmd->copyTextureRegion(
      plume::RenderTextureCopyLocation::Subresource(tex, 0, 0),
      plume::RenderTextureCopyLocation::PlacedFootprint(up.buffer, dst_fmt, width, height, 1,
                                                        row_width_texels, up.offset));
  TransitionTextureLocked(cmd, tex, cur_layout, plume::RenderTextureLayout::SHADER_READ);
  return true;
}

rex::u32 NativeRenderer::GetOrUploadTex2DLocked(rex::u32 /*tex_va*/, const rex::u32 fetch_words[6],
                                                rex::u8* base) {
  const xenos::XenosTexFetch f = xenos::DecodeTexFetch(fetch_words);
  if (!IsValidGuestPtr(f.guest_va) || f.dimension != 1u || f.width == 0 || f.height == 0 ||
      f.width > 4096u || f.height > 4096u) {
    return 0;
  }
  if (resolved_vas_.count(f.guest_va) != 0) {
    const rex::u32 rphys = f.guest_va & 0x1FFFF000u;
    auto rit = resolved_tex_by_phys_.find(rphys);
    if (rit != resolved_tex_by_phys_.end()) {
      auto cit = tex2d_cache_.find(rit->second);
      if (cit != tex2d_cache_.end() && cit->second.desc_index != 0) {
        return cit->second.desc_index;
      }
    }
    return resolved_color_desc_index_;
  }
  const xenos::DecodedTexFormat fi = xenos::DecodeTexFormat(f.data_format);
  if (!fi.known) {
    return 0;
  }

  const rex::u64 key = (static_cast<rex::u64>(f.guest_va) << 32) ^
                       (static_cast<rex::u64>(f.data_format) << 24) ^
                       (static_cast<rex::u64>(f.width) << 12) ^ f.height ^
                       (static_cast<rex::u64>(fetch_words[3] & 0x1FFEu) << 40);

  const rex::u32 wb = (f.width + fi.block_size - 1u) / fi.block_size;
  const rex::u32 hb = (f.height + fi.block_size - 1u) / fi.block_size;
  const rex::u32 src_pb =
      std::max(f.pitch_texels ? ((f.pitch_texels + fi.block_size - 1u) / fi.block_size) : wb, wb);
  const size_t src_bytes =
      static_cast<size_t>(f.tiled ? AlignUpU32(src_pb, 32u) : src_pb) *
      static_cast<size_t>(f.tiled ? AlignUpU32(hb, 32u) : hb) * fi.bytes_per_block;
  const bool is_dyn_candidate = (fi.block_size == 1u && src_bytes > 0u &&
                                 src_bytes <= 1024u * 1024u);

  const rex::u32 phys_key = f.guest_va & 0x1FFFF000u;
  const rex::u64 cur_gen = QueryDirtyTexGen(phys_key);
  const rex::u64 cur_swap = stat_swaps_.load(std::memory_order_relaxed);

  auto it = tex2d_cache_.find(key);
  if (it != tex2d_cache_.end()) {
    if (cur_gen != it->second.uploaded_gen) {
      if (UploadTextureDataLocked(it->second.texture.get(), it->second.layout, fetch_words,
                                  it->second.width, it->second.height, it->second.format, base)) {
        it->second.uploaded_gen = cur_gen;
        stat_dirty_reuploads_.fetch_add(1, std::memory_order_relaxed);
        stat_dynamic_reuploads_.fetch_add(1, std::memory_order_relaxed);
      }
    } else if (cur_gen == 0 && it->second.dynamic_linear && it->second.hash_bytes > 0 &&
               it->second.last_checked_swap != cur_swap) {
      it->second.last_checked_swap = cur_swap;
      const rex::u64 fp = HashFullGuestBytes(base + f.guest_va, it->second.hash_bytes);
      if (fp != it->second.fingerprint) {
        if (UploadTextureDataLocked(it->second.texture.get(), it->second.layout, fetch_words,
                                    it->second.width, it->second.height, it->second.format, base)) {
          it->second.fingerprint = fp;
          stat_dynamic_reuploads_.fetch_add(1, std::memory_order_relaxed);
        }
      }
    }
    return it->second.desc_index;
  }

  static std::atomic<rex::u32> s_tex_key_log{0};
  const rex::u32 tlog = s_tex_key_log.fetch_add(1, std::memory_order_relaxed);
  if (tlog < 6u) {
    REXLOG_INFO(
        "[NATIVE-REN] Tex2D upload #{}: va=0x{:08X} phys_key=0x{:08X} {}x{} fmt={} tiled={} gen={}",
        tlog + 1u, f.guest_va, phys_key, f.width, f.height, f.data_format, f.tiled ? 1 : 0,
        cur_gen);
  }

  if (next_tex2d_slot_ >= kMaxTex2DSlots) {
    return 0;
  }

  plume::RenderFormat host_fmt =
      xenos::ApplyXenosTextureSigns(fi.format, f.data_format, f.sign_x, f.sign_y, f.sign_z);
  auto tex = device_->createTexture(
      plume::RenderTextureDesc::Texture2D(f.width, f.height, 1, host_fmt));
  if (!tex) {
    return 0;
  }
  plume::RenderTextureViewDesc vdesc = plume::RenderTextureViewDesc::Texture2D(host_fmt);
  vdesc.componentMapping = f.swizzle;
  auto view = tex->createTextureView(vdesc);
  if (!view) {
    return 0;
  }

  CachedTex2D ct{};
  ct.texture = std::move(tex);
  ct.view = std::move(view);
  ct.width = f.width;
  ct.height = f.height;
  ct.data_format = f.data_format;
  ct.phys_key = phys_key;
  ct.tiled = f.tiled;
  ct.dynamic_linear = is_dyn_candidate;
  ct.format = host_fmt;
  ct.layout = plume::RenderTextureLayout::UNKNOWN;
  if (!UploadTextureDataLocked(ct.texture.get(), ct.layout, fetch_words, f.width, f.height,
                               host_fmt, base)) {
    return 0;
  }
  ct.hash_bytes = is_dyn_candidate ? src_bytes : 0u;
  ct.fingerprint = is_dyn_candidate ? HashFullGuestBytes(base + f.guest_va, src_bytes) : 0ull;
  ct.last_checked_swap = cur_swap;
  ct.uploaded_gen = cur_gen;
  ct.desc_index = next_tex2d_slot_++;
  main_sets_[0]->setTexture(ct.desc_index, ct.texture.get(),
                            plume::RenderTextureLayout::SHADER_READ, ct.view.get());
  stat_textures_uploaded_.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 idx = ct.desc_index;
  tex2d_cache_.emplace(key, std::move(ct));
  return idx;
}

rex::u32 NativeRenderer::GetOrUploadTex3DLocked(rex::u32 /*tex_va*/, const rex::u32 fetch_words[6],
                                                rex::u8* base) {
  const xenos::XenosTexFetch f = xenos::DecodeTexFetch(fetch_words);
  if (!IsValidGuestPtr(f.guest_va) || f.dimension != 2u || f.width == 0 || f.height == 0 ||
      f.depth == 0 || f.width > 512u || f.height > 512u || f.depth > 512u) {
    return 0;
  }
  const xenos::DecodedTexFormat fi = xenos::DecodeTexFormat(f.data_format);
  if (!fi.known) {
    return 0;
  }
  const rex::u64 key = (static_cast<rex::u64>(f.guest_va) << 32) ^
                       (static_cast<rex::u64>(f.data_format) << 24) ^
                       (static_cast<rex::u64>(f.width) << 14) ^
                       (static_cast<rex::u64>(f.height) << 6) ^ f.depth;
  auto it = tex3d_cache_.find(key);
  if (it != tex3d_cache_.end()) {
    return it->second.desc_index;
  }
  if (next_tex3d_slot_ >= kMaxTex3DSlots) {
    return 0;
  }
  const rex::u32 wb = (f.width + fi.block_size - 1u) / fi.block_size;
  const rex::u32 hb = (f.height + fi.block_size - 1u) / fi.block_size;
  const rex::u32 src_pitch_tex = f.pitch_texels ? f.pitch_texels : f.width;
  const rex::u32 src_pitch_blocks =
      std::max((src_pitch_tex + fi.block_size - 1u) / fi.block_size, wb);
  const rex::u32 dst_row_pitch = AlignUpU32(wb * fi.bytes_per_block, 256u);
  const rex::u32 dst_slice_pitch = dst_row_pitch * hb;
  const rex::u64 total_bytes = static_cast<rex::u64>(dst_slice_pitch) * f.depth;
  if (total_bytes == 0 || total_bytes > kUploadRingBytes) {
    return 0;
  }
  if (AlignUpU64(upload_cursor_, 512u) + total_bytes > kUploadRingBytes) {
    FlushMidFrameUploadRingLocked();
  }
  const UploadAlloc up = AllocUploadLocked(total_bytes, 512u);
  if (!up.cpu) {
    return 0;
  }

  auto tex = device_->createTexture(
      plume::RenderTextureDesc::Texture3D(f.width, f.height, f.depth, 1, fi.format));
  if (!tex) {
    return 0;
  }
  plume::RenderTextureViewDesc vdesc = plume::RenderTextureViewDesc::Texture3D(fi.format);
  vdesc.componentMapping = f.swizzle;
  auto view = tex->createTextureView(vdesc);
  if (!view) {
    return 0;
  }

  const size_t src_limit =
      static_cast<size_t>(f.tiled ? AlignUpU32(src_pitch_blocks, 32u) : src_pitch_blocks) *
      (f.tiled ? AlignUpU32(hb, 32u) : hb) * (f.tiled ? AlignUpU32(f.depth, 4u) : f.depth) *
      fi.bytes_per_block;
  xenos::UntileAndSwap3D(base + f.guest_va, src_limit, static_cast<rex::u8*>(up.cpu),
                         dst_row_pitch, dst_slice_pitch, wb, hb, f.depth, src_pitch_blocks,
                         fi.bytes_per_block, f.tiled, f.endian);

  plume::RenderCommandList* cmd = guest_cmds_[guest_slot_].get();
  plume::RenderTextureLayout layout = plume::RenderTextureLayout::UNKNOWN;
  TransitionTextureLocked(cmd, tex.get(), layout, plume::RenderTextureLayout::COPY_DEST);
  const rex::u32 row_width_texels = (dst_row_pitch / fi.bytes_per_block) * fi.block_size;
  cmd->copyTextureRegion(
      plume::RenderTextureCopyLocation::Subresource(tex.get(), 0, 0),
      plume::RenderTextureCopyLocation::PlacedFootprint(up.buffer, fi.format, f.width, f.height,
                                                        f.depth, row_width_texels, up.offset));
  TransitionTextureLocked(cmd, tex.get(), layout, plume::RenderTextureLayout::SHADER_READ);

  CachedTex2D ct{};
  ct.texture = std::move(tex);
  ct.view = std::move(view);
  ct.width = f.width;
  ct.height = f.height;
  ct.data_format = f.data_format;
  ct.format = fi.format;
  ct.layout = layout;
  ct.desc_index = next_tex3d_slot_++;
  main_sets_[1]->setTexture(ct.desc_index, ct.texture.get(),
                            plume::RenderTextureLayout::SHADER_READ, ct.view.get());
  stat_textures_uploaded_.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 idx = ct.desc_index;
  tex3d_cache_.emplace(key, std::move(ct));
  return idx;
}

rex::u32 NativeRenderer::GetOrUploadTexCubeLocked(rex::u32 /*tex_va*/,
                                                  const rex::u32 fetch_words[6], rex::u8* base) {
  const xenos::XenosTexFetch f = xenos::DecodeTexFetch(fetch_words);
  if (!IsValidGuestPtr(f.guest_va) || f.dimension != 3u || f.width == 0 || f.height == 0 ||
      f.width > 2048u || f.height > 2048u) {
    return 0;
  }
  const xenos::DecodedTexFormat fi = xenos::DecodeTexFormat(f.data_format);
  if (!fi.known) {
    return 0;
  }
  const rex::u64 key = (static_cast<rex::u64>(f.guest_va) << 32) ^
                       (static_cast<rex::u64>(f.data_format) << 24) ^
                       (static_cast<rex::u64>(f.width) << 12) ^ f.height ^
                       (static_cast<rex::u64>(fetch_words[3] & 0x1FFEu) << 40);
  auto it = texcube_cache_.find(key);
  if (it != texcube_cache_.end()) {
    return it->second.desc_index;
  }
  if (next_texcube_slot_ >= kMaxTexCubeSlots) {
    return 0;
  }

  const rex::u32 wb = (f.width + fi.block_size - 1u) / fi.block_size;
  const rex::u32 hb = (f.height + fi.block_size - 1u) / fi.block_size;
  const rex::u32 src_pitch_tex = f.pitch_texels ? f.pitch_texels : f.width;
  const rex::u32 src_pitch_blocks =
      std::max((src_pitch_tex + fi.block_size - 1u) / fi.block_size, wb);
  const rex::u32 tiled_pb = f.tiled ? AlignUpU32(src_pitch_blocks, 32u) : src_pitch_blocks;
  const rex::u32 tiled_hb = f.tiled ? AlignUpU32(hb, 32u) : hb;
  const rex::u64 raw_face =
      static_cast<rex::u64>(tiled_pb) * tiled_hb * fi.bytes_per_block;
  if (raw_face == 0 || raw_face > 8ull * 1024ull * 1024ull) {
    return 0;
  }
  const rex::u64 face_stride = f.tiled ? AlignUpU64(raw_face, 4096ull) : raw_face;

  const rex::u32 out_bpb = (f.data_format == 15u) ? 4u : fi.bytes_per_block;
  const rex::u32 dst_row_pitch = AlignUpU32(wb * out_bpb, 256u);
  const rex::u32 face_upload_bytes = AlignUpU32(dst_row_pitch * hb, 512u);
  const rex::u64 total_upload = static_cast<rex::u64>(face_upload_bytes) * 6ull;
  if (total_upload == 0 || total_upload > kUploadRingBytes) {
    return 0;
  }
  if (AlignUpU64(upload_cursor_, 512u) + total_upload > kUploadRingBytes) {
    FlushMidFrameUploadRingLocked();
  }
  const UploadAlloc up = AllocUploadLocked(total_upload, 512u);
  if (!up.cpu) {
    return 0;
  }

  plume::RenderFormat host_fmt =
      xenos::ApplyXenosTextureSigns(fi.format, f.data_format, f.sign_x, f.sign_y, f.sign_z);
  auto tex = device_->createTexture(plume::RenderTextureDesc::Texture(
      plume::RenderTextureDimension::TEXTURE_2D, f.width, f.height, 1, 1, 6, host_fmt,
      plume::RenderTextureFlag::CUBE));
  if (!tex) {
    return 0;
  }
  plume::RenderTextureViewDesc vdesc = plume::RenderTextureViewDesc::TextureCube(host_fmt);
  vdesc.componentMapping = f.swizzle;
  auto view = tex->createTextureView(vdesc);
  if (!view) {
    return 0;
  }

  plume::RenderCommandList* cmd = guest_cmds_[guest_slot_].get();
  plume::RenderTextureLayout layout = plume::RenderTextureLayout::UNKNOWN;
  TransitionTextureLocked(cmd, tex.get(), layout, plume::RenderTextureLayout::COPY_DEST);
  const rex::u32 row_width_texels = (dst_row_pitch / out_bpb) * fi.block_size;
  for (rex::u32 face = 0; face < 6u; ++face) {
    const rex::u64 off = static_cast<rex::u64>(face) * face_upload_bytes;
    rex::u8* face_dst = static_cast<rex::u8*>(up.cpu) + off;
    xenos::UntileAndSwap2D(base + f.guest_va + static_cast<size_t>(face) * face_stride,
                           static_cast<size_t>(face_stride), face_dst, dst_row_pitch, wb, hb,
                           src_pitch_blocks, fi.bytes_per_block, f.tiled, f.endian);
    if (f.data_format == 15u) {
      UnpackSpecialTex2D(face_dst, dst_row_pitch, face_dst, f.width, f.height, f.data_format);
    }
    cmd->copyTextureRegion(
        plume::RenderTextureCopyLocation::Subresource(tex.get(), 0, face),
        plume::RenderTextureCopyLocation::PlacedFootprint(up.buffer, host_fmt, f.width, f.height,
                                                          1, row_width_texels, up.offset + off));
  }
  TransitionTextureLocked(cmd, tex.get(), layout, plume::RenderTextureLayout::SHADER_READ);

  CachedTex2D ct{};
  ct.texture = std::move(tex);
  ct.view = std::move(view);
  ct.width = f.width;
  ct.height = f.height;
  ct.data_format = f.data_format;
  ct.format = host_fmt;
  ct.layout = layout;
  ct.desc_index = next_texcube_slot_++;
  main_sets_[2]->setTexture(ct.desc_index, ct.texture.get(),
                            plume::RenderTextureLayout::SHADER_READ, ct.view.get());
  stat_textures_uploaded_.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 idx = ct.desc_index;
  texcube_cache_.emplace(key, std::move(ct));
  return idx;
}

rex::u32 NativeRenderer::GetOrCreateSamplerLocked(const rex::u32 fetch_words[6]) {
  SamplerKey key{};
  key.clamp_x = (fetch_words[0] >> 10) & 7u;
  key.clamp_y = (fetch_words[0] >> 13) & 7u;
  key.clamp_z = (fetch_words[0] >> 16) & 7u;
  key.mag_filter = (fetch_words[3] >> 19) & 3u;
  key.min_filter = (fetch_words[3] >> 21) & 3u;
  key.mip_filter = (fetch_words[3] >> 23) & 3u;
  key.border = fetch_words[5] & 3u;

  auto it = sampler_cache_.find(key);
  if (it != sampler_cache_.end()) {
    return it->second.desc_index;
  }
  if (next_sampler_slot_ >= kMaxSamplerSlots) {
    return 0;
  }

  plume::RenderSamplerDesc sd{};
  sd.minFilter = (key.min_filter == 0u) ? plume::RenderFilter::NEAREST : plume::RenderFilter::LINEAR;
  sd.magFilter = (key.mag_filter == 0u) ? plume::RenderFilter::NEAREST : plume::RenderFilter::LINEAR;
  sd.mipmapMode =
      (key.mip_filter == 0u) ? plume::RenderMipmapMode::NEAREST : plume::RenderMipmapMode::LINEAR;
  sd.addressU = MapXenosClamp(key.clamp_x);
  sd.addressV = MapXenosClamp(key.clamp_y);
  sd.addressW = MapXenosClamp(key.clamp_z);
  sd.borderColor = (key.border == 1u)   ? plume::RenderBorderColor::OPAQUE_WHITE
                   : (key.border == 2u) ? plume::RenderBorderColor::TRANSPARENT_BLACK
                                        : plume::RenderBorderColor::OPAQUE_BLACK;
  auto samp = device_->createSampler(sd);
  if (!samp) {
    return 0;
  }
  const rex::u32 idx = next_sampler_slot_++;
  const rex::u32 samp_set_idx = is_vulkan_ ? 3u : 3u;
  main_sets_[samp_set_idx]->setSampler(idx, samp.get());
  sampler_cache_.emplace(key, CachedSampler{std::move(samp), idx});
  return idx;
}

void NativeRenderer::OnCreateShader(rex::u32 guest_obj_va, rex::u64 hash, bool is_vs) {
  if (!guest_obj_va || !hash) {
    return;
  }
  rex::u32 vb_inputs = 0;
#ifdef N09_HAS_SHADER_CACHE
  if (const auto* entry = REX_SHADER_CACHE().FindEntry(hash)) {
    vb_inputs = entry->vertex_buffer_inputs;
  }
#endif
  std::lock_guard lock(mutex_);
  shader_reg_[guest_obj_va] = ShaderRegInfo{hash, is_vs, vb_inputs};
}

NativeRenderer::ManagedTarget* NativeRenderer::GetOrCreateRtLocked(rex::u32 edram_base,
                                                                     rex::u32 w, rex::u32 h,
                                                                     plume::RenderFormat fmt) {
  if (edram_base == 0 && w == kOffscreenW && h == kOffscreenH &&
      fmt == plume::RenderFormat::R8G8B8A8_UNORM) {
    return &primary_rt_;
  }
  const RtKey key{edram_base, w, h, fmt, false};
  auto it = rt_pool_.find(key);
  if (it != rt_pool_.end()) {
    return it->second.get();
  }
  auto mt = std::make_unique<ManagedTarget>();
  mt->edram_base = edram_base;
  mt->width = w;
  mt->height = h;
  mt->format = fmt;
  mt->is_depth = false;
  mt->layout = plume::RenderTextureLayout::UNKNOWN;
  plume::RenderClearValue clear_val =
      plume::RenderClearValue::Color(plume::RenderColor(0.0f, 0.0f, 0.0f, 1.0f), fmt);
  mt->owned_texture = device_->createTexture(
      plume::RenderTextureDesc::ColorTarget(w, h, fmt, plume::RenderMultisampling(), &clear_val));
  if (!mt->owned_texture) {
    REXLOG_WARN("[NATIVE-REN] Failed to create RT edram={} {}x{} fmt={}", edram_base, w, h,
                static_cast<unsigned>(fmt));
    return &primary_rt_;
  }
  mt->texture = mt->owned_texture.get();
  ManagedTarget* ptr = mt.get();
  rt_pool_.emplace(key, std::move(mt));
  return ptr;
}

NativeRenderer::ManagedTarget* NativeRenderer::GetOrCreateDsLocked(rex::u32 edram_base,
                                                                     rex::u32 w, rex::u32 h) {
  if (edram_base == 0 && w == kOffscreenW && h == kOffscreenH) {
    return &primary_ds_;
  }
  const RtKey key{edram_base, w, h, plume::RenderFormat::D32_FLOAT_S8_UINT, true};
  auto it = ds_pool_.find(key);
  if (it != ds_pool_.end()) {
    return it->second.get();
  }
  auto mt = std::make_unique<ManagedTarget>();
  mt->edram_base = edram_base;
  mt->width = w;
  mt->height = h;
  mt->format = plume::RenderFormat::D32_FLOAT_S8_UINT;
  mt->is_depth = true;
  mt->layout = plume::RenderTextureLayout::UNKNOWN;
  // Pass nullptr for optimizedClearValue (D32_FLOAT_S8_UINT maps to R32G8X24_TYPELESS on D3D12).
  mt->owned_texture = device_->createTexture(plume::RenderTextureDesc::DepthTarget(
      w, h, plume::RenderFormat::D32_FLOAT_S8_UINT, plume::RenderMultisampling(), nullptr));
  if (!mt->owned_texture) {
    REXLOG_WARN("[NATIVE-REN] Failed to create DS edram={} {}x{}", edram_base, w, h);
    return &primary_ds_;
  }
  mt->texture = mt->owned_texture.get();
  ManagedTarget* ptr = mt.get();
  ds_pool_.emplace(key, std::move(mt));
  return ptr;
}

plume::RenderFramebuffer* NativeRenderer::GetOrCreateFbLocked(ManagedTarget* const rts[4],
                                                              rex::u32 rt_count,
                                                              ManagedTarget* ds) {
  if (rt_count == 1u && rts[0] == &primary_rt_ && ds == &primary_ds_) {
    return offscreen_fb_.get();
  }
  FbKey key{};
  key.color_count = rt_count;
  for (rex::u32 i = 0; i < rt_count && i < 4u; ++i) {
    key.color[i] = rts[i] ? rts[i]->texture : nullptr;
  }
  key.depth = ds ? ds->texture : nullptr;
  auto it = fb_pool_.find(key);
  if (it != fb_pool_.end()) {
    return it->second.get();
  }
  const plume::RenderTexture* col_ptrs[4]{};
  for (rex::u32 i = 0; i < rt_count && i < 4u; ++i) {
    col_ptrs[i] = key.color[i];
  }
  plume::RenderFramebufferDesc fb_desc(rt_count ? col_ptrs : nullptr, rt_count, key.depth);
  auto fb = device_->createFramebuffer(fb_desc);
  if (!fb) {
    REXLOG_WARN("[NATIVE-REN] Failed to create framebuffer (rts={} ds={})", rt_count,
                key.depth != nullptr);
    return offscreen_fb_.get();
  }
  plume::RenderFramebuffer* ptr = fb.get();
  fb_pool_.emplace(key, std::move(fb));
  return ptr;
}

NativeRenderer::ActiveTargetState NativeRenderer::ResolveTargetStateLocked(rex::u32 dev_va,
                                                                           rex::u8* base,
                                                                           bool depth_only) {
  ActiveTargetState st{};
  if (!IsValidGuestPtr(dev_va)) {
    if (!depth_only) {
      st.rts[0] = &primary_rt_;
      st.rt_count = 1u;
      st.rt_formats[0] = primary_rt_.format;
    }
    st.rt = st.rts[0];
    st.ds = &primary_ds_;
    st.ds_format = primary_ds_.format;
    st.width = kOffscreenW;
    st.height = kOffscreenH;
    st.fb = GetOrCreateFbLocked(st.rts, st.rt_count, st.ds);
    return st;
  }

  const rex::u32 rt0_va = LoadBE32(base, dev_va + kDevRt0);
  const rex::u32 ds_va = LoadBE32(base, dev_va + kDevDs);
  const rex::u32 rb_surf = LoadBE32(base, dev_va + kDevRbSurfaceInfo);
  const rex::u32 rb_color = LoadBE32(base, dev_va + kDevRbColorInfo);
  const rex::u32 rb_depth = LoadBE32(base, dev_va + kDevRbDepthInfo);

  const rex::u32 surf_pitch = rb_surf & 0x3FFFu;
  const rex::u32 color_base = rb_color & 0x7FFu;
  const rex::u32 color_fmt_raw = (rb_color >> 16) & 0xFu;
  const rex::u32 depth_base = rb_depth & 0x7FFu;

  const float vp_x = LoadBEF32(base, dev_va + kDevVpX);
  const float vp_y = LoadBEF32(base, dev_va + kDevVpY);
  const float vp_w = LoadBEF32(base, dev_va + kDevVpW);
  const float vp_h = LoadBEF32(base, dev_va + kDevVpH);

  rex::u32 w = (surf_pitch >= 16u && surf_pitch <= 2048u) ? surf_pitch : kOffscreenW;
  if (vp_w > 0.0f && vp_x + vp_w > static_cast<float>(w) && vp_x + vp_w <= 2048.0f) {
    w = static_cast<rex::u32>(vp_x + vp_w + 0.5f);
  }
  rex::u32 h = kOffscreenH;
  if (vp_h > 0.0f && vp_y + vp_h <= 2048.0f) {
    if (color_base == 0u && w == kOffscreenW && vp_y + vp_h <= kOffscreenH) {
      h = kOffscreenH;
    } else {
      h = std::max<rex::u32>(16u, static_cast<rex::u32>(vp_y + vp_h + 0.5f));
    }
  }
  const rex::u32 surf_va =
      (!depth_only && IsValidGuestPtr(rt0_va)) ? rt0_va : (IsValidGuestPtr(ds_va) ? ds_va : 0u);
  if (surf_va != 0u) {
    const rex::u32 rt_size = LoadBE32(base, surf_va + 36u);
    const rex::u32 surf_w = ((rt_size >> 18) & 0x3FFFu) + 1u;
    const rex::u32 surf_h = ((rt_size >> 3) & 0x7FFFu) + 1u;
    if (surf_w >= 16u && surf_w <= 2048u && surf_h >= 16u && surf_h <= 2048u) {
      w = surf_w;
      h = surf_h;
    }
  }
  if (in_tiling_ && tile_full_w_ > 0u && tile_full_h_ > 0u) {
    w = std::max(w, tile_full_w_);
    h = std::max(h, tile_full_h_);
  }
  if (color_base == 0u && w >= kOffscreenW && color_fmt_raw == 0u) {
    w = kOffscreenW;
    h = kOffscreenH;
  }

  if (!depth_only) {
    const rex::u32 rt_vas[4] = {
        rt0_va,
        LoadBE32(base, dev_va + kDevRt1),
        LoadBE32(base, dev_va + kDevRt2),
        LoadBE32(base, dev_va + kDevRt3),
    };
    const rex::u32 rb_cis[4] = {
        rb_color,
        LoadBE32(base, dev_va + kDevRbColorInfo1),
        LoadBE32(base, dev_va + kDevRbColorInfo2),
        LoadBE32(base, dev_va + kDevRbColorInfo3),
    };
    for (rex::u32 i = 0; i < 4u; ++i) {
      if (!IsValidGuestPtr(rt_vas[i])) {
        break;
      }
      const rex::u32 c_base = rb_cis[i] & 0x7FFu;
      const rex::u32 c_fmt = (rb_cis[i] >> 16) & 0xFu;
      const plume::RenderFormat rf = MapXenosColorRtFormat(c_fmt);
      const rex::u32 rw = (i == 0u || !st.rts[0]) ? w : st.rts[0]->width;
      const rex::u32 rh = (i == 0u || !st.rts[0]) ? h : st.rts[0]->height;
      st.rts[i] = GetOrCreateRtLocked(c_base, rw, rh, rf);
      st.rt_formats[i] = st.rts[i]->format;
      st.rt_count = i + 1u;
    }
    if (st.rt_count == 0u || !st.rts[0]) {
      st.rts[0] = &primary_rt_;
      st.rt_formats[0] = primary_rt_.format;
      if (st.rt_count == 0u) {
        st.rt_count = 1u;
      }
    }
    st.rt = st.rts[0];
  }

  if (IsValidGuestPtr(ds_va)) {
    const rex::u32 ds_w = st.rt ? st.rt->width : w;
    const rex::u32 ds_h = st.rt ? st.rt->height : h;
    st.ds = GetOrCreateDsLocked(depth_base, ds_w, ds_h);
    st.ds_format = st.ds->format;
  } else {
    st.ds = nullptr;
    st.ds_format = plume::RenderFormat::UNKNOWN;
  }

  st.width = st.rt ? st.rt->width : (st.ds ? st.ds->width : kOffscreenW);
  st.height = st.rt ? st.rt->height : (st.ds ? st.ds->height : kOffscreenH);
  st.fb = GetOrCreateFbLocked(st.rts, st.rt_count, st.ds);
  return st;
}

void NativeRenderer::EnsureTargetBoundLocked(plume::RenderCommandList* cmd,
                                             const ActiveTargetState& tgt) {
  if (!cmd || !tgt.fb) {
    return;
  }
  bool transitioned = false;
  for (rex::u32 i = 0; i < tgt.rt_count; ++i) {
    if (tgt.rts[i] && tgt.rts[i]->layout != plume::RenderTextureLayout::COLOR_WRITE) {
      TransitionTextureLocked(cmd, tgt.rts[i]->texture, tgt.rts[i]->layout,
                              plume::RenderTextureLayout::COLOR_WRITE);
      transitioned = true;
    }
  }
  if (tgt.ds && tgt.ds->layout != plume::RenderTextureLayout::DEPTH_WRITE) {
    TransitionTextureLocked(cmd, tgt.ds->texture, tgt.ds->layout,
                            plume::RenderTextureLayout::DEPTH_WRITE);
    transitioned = true;
  }
  if (transitioned || bound_fb_ != tgt.fb) {
    cmd->setFramebuffer(tgt.fb);
    bound_fb_ = tgt.fb;
    fb_bound_ = true;
  }
}

NativeRenderer::CachedTex2D* NativeRenderer::GetOrCreateResolvedTex2DLocked(
    rex::u32 dst_tex_va, rex::u32 phys_key, rex::u32 width, rex::u32 height,
    plume::RenderFormat fmt) {
  const rex::u64 cache_key = 0x5245534F00000000ull | static_cast<rex::u64>(dst_tex_va);
  auto& entry = tex2d_cache_[cache_key];
  const bool need_recreate = !entry.texture || !entry.gpu_resolved || entry.width != width ||
                             entry.height != height || entry.format != fmt;
  if (need_recreate) {
    if (entry.desc_index == 0) {
      if (next_tex2d_slot_ >= kMaxTex2DSlots) {
        return nullptr;
      }
      entry.desc_index = next_tex2d_slot_++;
    }
    entry.width = width;
    entry.height = height;
    entry.format = fmt;
    entry.phys_key = phys_key;
    entry.gpu_resolved = true;
    entry.layout = plume::RenderTextureLayout::UNKNOWN;
    entry.view.reset();
    entry.texture =
        device_->createTexture(plume::RenderTextureDesc::Texture2D(width, height, 1, fmt));
    if (!entry.texture) {
      return nullptr;
    }
    entry.view = entry.texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(fmt));
    if (!entry.view) {
      entry.texture.reset();
      return nullptr;
    }
    main_sets_[0]->setTexture(entry.desc_index, entry.texture.get(),
                              plume::RenderTextureLayout::SHADER_READ, entry.view.get());
  }
  if (phys_key != 0u) {
    resolved_tex_by_phys_[phys_key] = cache_key;
    resolved_vas_.insert(0xA0000000u | phys_key);
  }
  return &entry;
}

void NativeRenderer::OnSetStreamSource(rex::u32 dev_va, rex::u32 stream, rex::u32 vb_va,
                                       rex::u32 offset_bytes, rex::u32 /*stride*/) {
  if (stream >= 16u || !IsValidGuestPtr(dev_va)) {
    return;
  }
  std::lock_guard lock(mutex_);
  auto& st = dev_streams_[dev_va];
  st.vb[stream] = vb_va;
  st.offset[stream] = offset_bytes;
}

void NativeRenderer::OnBeginCommandBuffer(rex::u32 /*dev_va*/, rex::u32 cmdbuf_va) {
  if (!IsValidGuestPtr(cmdbuf_va)) {
    return;
  }
  std::lock_guard lock(mutex_);
  cmdbuf_recordings_[cmdbuf_va].clear();
}

void NativeRenderer::OnRunCommandBuffer(rex::u32 dev_va, rex::u32 cmdbuf_va, rex::u8* base) {
  if (!initialized_ || !IsValidGuestPtr(cmdbuf_va)) {
    return;
  }
  std::lock_guard lock(mutex_);
  auto it = cmdbuf_recordings_.find(cmdbuf_va);
  if (it == cmdbuf_recordings_.end() || it->second.empty()) {
    return;
  }
  for (const RecordedCbDraw& rec : it->second) {
    NativeDrawParams dp = rec.params;
    dp.dev_va = dev_va;
    OnDrawLocked(dp, &rec, base);
    stat_cb_rep_.fetch_add(1, std::memory_order_relaxed);
  }
}

void NativeRenderer::OnClear(rex::u32 dev_va, rex::u32 flags, const float rgba[4], float z,
                             rex::u32 stencil, rex::u8* base) {
  if (!initialized_) {
    return;
  }
  std::lock_guard lock(mutex_);
  guest_mem_base_ = base;
  if (!BeginGuestCmdLocked()) {
    return;
  }
  plume::RenderCommandList* cmd = guest_cmds_[guest_slot_].get();
  const ActiveTargetState tgt = ResolveTargetStateLocked(dev_va, base, false);
  EnsureTargetBoundLocked(cmd, tgt);
  if ((flags & 0xFu) != 0u) {
    for (rex::u32 i = 0; i < tgt.rt_count; ++i) {
      if ((flags & (1u << i)) != 0u && tgt.rts[i]) {
        cmd->clearColor(i, plume::RenderColor(rgba[0], rgba[1], rgba[2], rgba[3]));
      }
    }
  }
  if ((flags & 0x30u) != 0u && tgt.ds) {
    cmd->clearDepthStencil((flags & 0x10u) != 0u, (flags & 0x20u) != 0u, z, stencil);
  }
  const rex::u64 cur_swap = stat_swaps_.load(std::memory_order_relaxed);
  if (cur_swap < 3u) {
    REXLOG_INFO("[NATIVE-REN] [F{}] ClearF flags=0x{:X} rgba=({:.2f},{:.2f},{:.2f},{:.2f}) rt={}x{}",
                cur_swap, flags, rgba[0], rgba[1], rgba[2], rgba[3], tgt.width, tgt.height);
  }
  stat_clears_.fetch_add(1, std::memory_order_relaxed);
}

void NativeRenderer::OnBeginTiling(rex::u32 /*dev_va*/, rex::u32 /*flags*/, rex::u32 count,
                                   rex::u32 rects_va, rex::u8* base) {
  if (!initialized_) {
    return;
  }
  std::lock_guard lock(mutex_);
  guest_mem_base_ = base;
  rex::u32 max_r = 0, max_b = 0;
  if (IsValidGuestPtr(rects_va) && count > 0u) {
    const rex::u32 n = std::min<rex::u32>(count, 32u);
    for (rex::u32 i = 0; i < n; ++i) {
      const rex::u32 rva = rects_va + i * 16u;
      const int32_t r = static_cast<int32_t>(LoadBE32(base, rva + 8u));
      const int32_t b = static_cast<int32_t>(LoadBE32(base, rva + 12u));
      if (r > 0 && static_cast<rex::u32>(r) > max_r) max_r = static_cast<rex::u32>(r);
      if (b > 0 && static_cast<rex::u32>(b) > max_b) max_b = static_cast<rex::u32>(b);
    }
  }
  if (max_r >= 16u && max_r <= 2048u && max_b >= 16u && max_b <= 2048u) {
    in_tiling_ = true;
    tile_full_w_ = max_r;
    tile_full_h_ = max_b;
  }
}

void NativeRenderer::OnEndTilingBegin(rex::u32 dev_va, rex::u32 resolve_flags,
                                      rex::u32 dst_tex_va, rex::u32 clear_color_va,
                                      float clear_z, rex::u32 clear_stencil, rex::u8* base) {
  if (!initialized_) {
    return;
  }
  std::lock_guard lock(mutex_);
  guest_mem_base_ = base;
  if (in_tiling_) {
    OnResolveLocked(dev_va, resolve_flags, 0u, dst_tex_va, 0u, clear_color_va, clear_z,
                    clear_stencil, base);
  }
  suppress_tiling_resolves_ = true;
}

void NativeRenderer::OnEndTilingEnd() {
  std::lock_guard lock(mutex_);
  suppress_tiling_resolves_ = false;
  in_tiling_ = false;
  tile_full_w_ = 0;
  tile_full_h_ = 0;
}

void NativeRenderer::OnDraw(const NativeDrawParams& params, rex::u8* base) {
  if (!initialized_ || !IsValidGuestPtr(params.dev_va)) {
    return;
  }
  std::lock_guard lock(mutex_);
  guest_mem_base_ = base;
  const rex::u32 active_cb = LoadBE32(base, params.dev_va + kDevActiveCmdBuf);
  if (active_cb != 0u) {
    RecordedCbDraw rec{};
    rec.params = params;
    if (params.up_data_va != 0u && params.up_stride > 0u && params.vertex_count > 0u &&
        IsValidGuestPtr(params.up_data_va)) {
      const size_t up_bytes = static_cast<size_t>(params.vertex_count) * params.up_stride;
      rec.up_copy.resize(up_bytes);
      std::memcpy(rec.up_copy.data(), base + params.up_data_va, up_bytes);
    }
    rec.vdecl_va = LoadBE32(base, params.dev_va + kDevVdecl);
    rec.ib_va = LoadBE32(base, params.dev_va + kDevIb);
    rec.vs_va = LoadBE32(base, params.dev_va + kDevVs);
    rec.ps_va = LoadBE32(base, params.dev_va + kDevPs);
    const auto ds_it = dev_streams_.find(params.dev_va);
    for (rex::u32 s = 0; s < 16u; ++s) {
      rec.vb_va[s] = LoadBE32(base, params.dev_va + kDevVb0 + s * 4u);
      rec.stride[s] = static_cast<rex::u32>(LoadBE8(base, params.dev_va + kDevStride0 + s)) << 2u;
      rec.stream_off[s] = (ds_it != dev_streams_.end() && ds_it->second.vb[s] == rec.vb_va[s])
                              ? ds_it->second.offset[s]
                              : 0u;
      rec.tex_va[s] = LoadBE32(base, params.dev_va + kDevTex0 + s * 4u);
    }
    cmdbuf_recordings_[active_cb].push_back(std::move(rec));
    stat_cb_rec_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  OnDrawLocked(params, nullptr, base);
}

void NativeRenderer::OnDrawLocked(const NativeDrawParams& params, const RecordedCbDraw* rec,
                                  rex::u8* base) {
  const rex::u32 dev = params.dev_va;
  const rex::u32 vs_obj = (rec && rec->vs_va) ? rec->vs_va : LoadBE32(base, dev + kDevVs);
  const rex::u32 ps_obj = (rec && rec->ps_va) ? rec->ps_va : LoadBE32(base, dev + kDevPs);
  const rex::u32 vdecl_va = (rec && rec->vdecl_va) ? rec->vdecl_va : LoadBE32(base, dev + kDevVdecl);
  if (!IsValidGuestPtr(vs_obj) || !IsValidGuestPtr(vdecl_va)) {
    stat_skipped_no_shader_.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  auto vs_it = shader_reg_.find(vs_obj);
  if (vs_it == shader_reg_.end()) {
    stat_skipped_no_shader_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (vs_it->second.vertex_buffer_inputs != 0) {
    stat_skipped_vb_fetch_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  auto ps_it = ps_obj ? shader_reg_.find(ps_obj) : shader_reg_.end();
  const bool has_ps = (ps_obj != 0 && ps_it != shader_reg_.end());

  plume::RenderShader* vs = GetOrCreateShaderLocked(vs_it->second.hash, true);
  plume::RenderShader* ps = has_ps ? GetOrCreateShaderLocked(ps_it->second.hash, false) : nullptr;
  if (!vs || (has_ps && !ps)) {
    stat_skipped_no_shader_.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  // Parse vertex declaration.
  const rex::u32 el_count = LoadBE32(base, vdecl_va + 24u);
  if (el_count == 0 || el_count > 16u) {
    return;
  }
  std::vector<xenos::XenosDeclElement> elems;
  std::vector<xenos::DecodedVertexFormat> fmts;
  std::vector<plume::RenderInputElement> ie;
  elems.reserve(el_count);
  fmts.reserve(el_count);
  ie.reserve(el_count);
  rex::u64 vdecl_hash = 0xCBF29CE484222325ull;
  rex::u32 stream_strides[16]{};
  rex::u32 unpacked_strides[16]{};
  bool stream_used[16]{};
  bool stream_needs_unpack[16]{};
  rex::u32 seen_loc_mask = 0;

  for (rex::u32 i = 0; i < el_count; ++i) {
    const rex::u32 eva = vdecl_va + 52u + i * 12u;
    xenos::XenosDeclElement el{};
    el.stream = LoadBE16(base, eva + 0u);
    el.offset = LoadBE16(base, eva + 2u);
    el.type = LoadBE32(base, eva + 4u);
    el.method = LoadBE8(base, eva + 8u);
    el.usage = LoadBE8(base, eva + 9u);
    el.usage_index = LoadBE8(base, eva + 10u);
    if (el.stream >= 16u) {
      continue;
    }
    rex::u32 loc = 0;
    if (!MapVertexInputLocation(el.usage, el.usage_index, loc)) {
      continue;
    }
    // Deduplicate (usage, usage_index) pairs (D3D12 rejects duplicate InputLayout semantics).
    if ((seen_loc_mask & (1u << loc)) != 0u) {
      continue;
    }
    seen_loc_mask |= (1u << loc);
    const xenos::DecodedVertexFormat df = xenos::DecodeDeclType(el.type, el.usage);
    if (df.unpack_kind != 0) {
      stream_needs_unpack[el.stream] = true;
    }
    elems.push_back(el);
    fmts.push_back(df);
    ie.emplace_back(xenos::UsageSemanticName(el.usage), el.usage_index, loc, df.format, el.stream,
                    el.offset);
    stream_used[el.stream] = true;
    const rex::u32 end_off = el.offset + df.byte_size;
    if (end_off > stream_strides[el.stream]) {
      stream_strides[el.stream] = end_off;
    }
  }
  if (ie.empty()) {
    return;
  }

  // If any stream needs float unpacking, lay out its RenderInputElements tightly in unpacked form.
  std::vector<rex::u32> unpacked_offsets(elems.size(), 0);
  for (rex::u32 s = 0; s < 16u; ++s) {
    if (!stream_used[s] || !stream_needs_unpack[s]) {
      continue;
    }
    rex::u32 cursor = 0;
    for (size_t i = 0; i < elems.size(); ++i) {
      if (elems[i].stream != s) {
        continue;
      }
      unpacked_offsets[i] = cursor;
      ie[i].format = xenos::UnpackedVertexFormat(fmts[i]);
      ie[i].alignedByteOffset = cursor;
      cursor += xenos::UnpackedVertexByteSize(fmts[i]);
    }
    unpacked_strides[s] = cursor;
  }
  for (size_t i = 0; i < elems.size(); ++i) {
    vdecl_hash = HashMix64(vdecl_hash, (static_cast<rex::u64>(elems[i].stream) << 48) |
                                           (static_cast<rex::u64>(ie[i].alignedByteOffset) << 32) |
                                           elems[i].type);
    vdecl_hash = HashMix64(
        vdecl_hash, (static_cast<rex::u64>(ie[i].location) << 8) | static_cast<rex::u64>(ie[i].format));
  }

  const bool indexed = (params.index_count > 0);
  const bool is_up = (params.up_data_va != 0 || (rec && !rec->up_copy.empty()));
  const rex::u32 prim_count = indexed ? params.index_count : params.vertex_count;
  if (prim_count == 0) {
    return;
  }
  if (!BeginGuestCmdLocked()) {
    return;
  }
  // Ensure generous headroom in the current upload ring BEFORE taking any per-draw UploadAlloc pointers.
  if (upload_cursor_ + 4ull * 1024ull * 1024ull > kUploadRingBytes) {
    FlushMidFrameUploadRingLocked();
  }

  std::vector<plume::RenderInputSlot> slots;
  std::vector<plume::RenderVertexBufferView> vb_views;
  bool stream_bound[16]{};
  rex::u32 max_vtx = params.vertex_count;

  // Handle index buffer if indexed (including indexed TRIANGLEFAN / QUADLIST / RECTLIST expansion).
  plume::RenderIndexBufferView ib_view{};
  bool has_ib = false;
  rex::u32 draw_idx_count = params.index_count;
  std::vector<rex::u32> host_indices;
  if (indexed) {
    const rex::u32 ib_va = (rec && rec->ib_va) ? rec->ib_va : LoadBE32(base, dev + kDevIb);
    if (!IsValidGuestPtr(ib_va)) {
      return;
    }
    const rex::u32 ib_addr = LoadBE32(base, ib_va + 24u);
    const rex::u32 ib_size_bytes = LoadBE32(base, ib_va + 28u);
    const bool is_32bit = ((LoadBE32(base, ib_va + 32u) & 0x1u) != 0);
    const rex::u32 guest_ib_va = (ib_addr < 0x20000000u) ? (0xA0000000u | ib_addr) : ib_addr;
    if (!IsValidGuestPtr(guest_ib_va) || ib_size_bytes == 0) {
      return;
    }
    const rex::u32 elem_sz = is_32bit ? 4u : 2u;
    const rex::u32 src_off = params.start_index * elem_sz;
    rex::u32 local_max = 0;

    if (params.prim_type == 5u || params.prim_type == 13u || params.prim_type == 8u) {
      host_indices.resize(params.index_count);
      for (rex::u32 i = 0; i < params.index_count; ++i) {
        const rex::u32 v = is_32bit ? LoadBE32(base, guest_ib_va + src_off + i * 4u)
                                    : LoadBE16(base, guest_ib_va + src_off + i * 2u);
        host_indices[i] = v;
        if (v > local_max) local_max = v;
      }
      max_vtx = static_cast<rex::u32>(std::max<rex::i32>(0, params.base_vertex)) + local_max + 1u;

      if (params.prim_type == 5u && params.index_count >= 3u) {  // Indexed TRIANGLEFAN
        const rex::u32 tris = params.index_count - 2u;
        draw_idx_count = tris * 3u;
        const UploadAlloc ia = AllocUploadLocked(draw_idx_count * 4u, 16u);
        if (!ia.cpu) return;
        rex::u32* d = static_cast<rex::u32*>(ia.cpu);
        for (rex::u32 t = 0; t < tris; ++t) {
          d[t * 3 + 0] = host_indices[0];
          d[t * 3 + 1] = host_indices[t + 1u];
          d[t * 3 + 2] = host_indices[t + 2u];
        }
        ib_view = plume::RenderIndexBufferView(ia.buffer->at(ia.offset), draw_idx_count * 4u,
                                               plume::RenderFormat::R32_UINT);
        has_ib = true;
      } else if (params.prim_type == 13u && params.index_count >= 4u) {  // Indexed QUADLIST
        const rex::u32 quads = params.index_count / 4u;
        draw_idx_count = quads * 6u;
        const UploadAlloc ia = AllocUploadLocked(draw_idx_count * 4u, 16u);
        if (!ia.cpu) return;
        rex::u32* d = static_cast<rex::u32*>(ia.cpu);
        for (rex::u32 q = 0; q < quads; ++q) {
          d[q * 6 + 0] = host_indices[q * 4 + 0];
          d[q * 6 + 1] = host_indices[q * 4 + 1];
          d[q * 6 + 2] = host_indices[q * 4 + 2];
          d[q * 6 + 3] = host_indices[q * 4 + 0];
          d[q * 6 + 4] = host_indices[q * 4 + 2];
          d[q * 6 + 5] = host_indices[q * 4 + 3];
        }
        ib_view = plume::RenderIndexBufferView(ia.buffer->at(ia.offset), draw_idx_count * 4u,
                                               plume::RenderFormat::R32_UINT);
        has_ib = true;
      }
      // Indexed RECTLIST (prim=8) expands vertices & indices together below.
    } else {
      const rex::u32 copy_bytes = params.index_count * elem_sz;
      const UploadAlloc ia = AllocUploadLocked(copy_bytes, 16u);
      if (!ia.cpu) {
        return;
      }
      if (is_32bit) {
        rex::u32* d = static_cast<rex::u32*>(ia.cpu);
        for (rex::u32 i = 0; i < params.index_count; ++i) {
          const rex::u32 v = LoadBE32(base, guest_ib_va + src_off + i * 4u);
          d[i] = v;
          if (v > local_max) local_max = v;
        }
      } else {
        rex::u16* d = static_cast<rex::u16*>(ia.cpu);
        for (rex::u32 i = 0; i < params.index_count; ++i) {
          const rex::u16 v = LoadBE16(base, guest_ib_va + src_off + i * 2u);
          d[i] = v;
          if (v > local_max) local_max = v;
        }
      }
      max_vtx = static_cast<rex::u32>(std::max<rex::i32>(0, params.base_vertex)) + local_max + 1u;
      ib_view = plume::RenderIndexBufferView(
          ia.buffer->at(ia.offset), copy_bytes,
          is_32bit ? plume::RenderFormat::R32_UINT : plume::RenderFormat::R16_UINT);
      has_ib = true;
    }
  }

  const bool is_rectlist = (params.prim_type == 8u);
  const rex::u32 rect_count =
      is_rectlist ? (indexed ? (params.index_count / 3u) : (params.vertex_count / 3u)) : 0u;
  if (is_rectlist && rect_count == 0u) {
    return;
  }
  const auto ds_it = dev_streams_.find(dev);
  std::vector<rex::u8> temp_swapped;
  const rex::u64 cur_swap_for_vb = stat_swaps_.load(std::memory_order_relaxed);

  for (rex::u32 s = 0; s < 16u; ++s) {
    if (!stream_used[s]) {
      continue;
    }
    const rex::u8* src_ptr = nullptr;
    rex::u32 src_stride = 0;
    rex::u32 v_count = 0;
    rex::u32 guest_vb_va = 0;
    rex::u32 vb_avail = 0;
    bool can_cache_vb = false;

    if (is_up && s == 0u) {
      src_stride = params.up_stride ? params.up_stride : stream_strides[0];
      if (!src_stride) continue;
      if (rec && !rec->up_copy.empty()) {
        src_ptr = rec->up_copy.data();
      } else if (IsValidGuestPtr(params.up_data_va)) {
        src_ptr = base + params.up_data_va;
      } else {
        continue;
      }
      v_count = params.vertex_count;
    } else {
      const rex::u32 vb_obj = (rec && rec->vb_va[s]) ? rec->vb_va[s] : LoadBE32(base, dev + kDevVb0 + s * 4u);
      if (!IsValidGuestPtr(vb_obj)) {
        continue;
      }
      const rex::u32 dev_stride =
          (rec && rec->stride[s]) ? rec->stride[s]
                                  : (static_cast<rex::u32>(LoadBE8(base, dev + kDevStride0 + s)) << 2u);
      src_stride = dev_stride ? dev_stride : stream_strides[s];
      const rex::u32 vb_phys = LoadBE32(base, vb_obj + 24u) & 0x1FFFFFFFu;
      const rex::u32 vb_total_size = LoadBE32(base, vb_obj + 28u) & 0x00FFFFFCu;
      const rex::u32 dev_off =
          rec ? rec->stream_off[s]
              : ((ds_it != dev_streams_.end() && ds_it->second.vb[s] == vb_obj)
                     ? ds_it->second.offset[s]
                     : 0u);
      guest_vb_va = (0xA0000000u | vb_phys) + dev_off;
      if (!src_stride || !IsValidGuestPtr(guest_vb_va)) {
        continue;
      }
      src_ptr = base + guest_vb_va;
      v_count = indexed ? max_vtx : (params.start_vertex + params.vertex_count);
      if (vb_total_size > dev_off) {
        vb_avail = vb_total_size - dev_off;
        const rex::u32 avail_verts = vb_avail / src_stride;
        if (avail_verts == 0u) {
          continue;
        }
        v_count = std::min(v_count, avail_verts);
        if (!is_rectlist && vb_avail > kVbCacheMinBytes && vb_avail <= kVbCacheMaxBytes) {
          can_cache_vb = true;
        }
      }
    }

    const rex::u32 out_stride = stream_needs_unpack[s] ? unpacked_strides[s] : src_stride;
    if (can_cache_vb) {
      const rex::u32 cache_verts = vb_avail / src_stride;
      const rex::u64 cache_bytes = static_cast<rex::u64>(cache_verts) * out_stride;
      rex::u64 stream_hash = 0xCBF29CE484222325ull ^ (static_cast<rex::u64>(s) << 56);
      for (size_t i = 0; i < elems.size(); ++i) {
        if (elems[i].stream != s) continue;
        stream_hash = HashMix64(stream_hash, (static_cast<rex::u64>(elems[i].offset) << 32) |
                                                 elems[i].type);
        stream_hash = HashMix64(stream_hash, static_cast<rex::u64>(fmts[i].unpack_kind));
      }
      const VbCacheKey vkey{guest_vb_va, vb_avail, out_stride, stream_hash};
      auto it = vb_cache_.find(vkey);
      if (it == vb_cache_.end() || !it->second.is_dynamic) {
        const rex::u64 fp = FingerprintGuestBytes(src_ptr, vb_avail);
        if (it != vb_cache_.end() && it->second.buf && it->second.fingerprint == fp) {
          it->second.last_use_frame = cur_swap_for_vb;
          slots.emplace_back(s, out_stride);
          vb_views.emplace_back(it->second.buf->at(0), it->second.bytes);
          stream_bound[s] = true;
          stat_vb_hits_.fetch_add(1, std::memory_order_relaxed);
          continue;
        }
        auto fill_vb = [&](rex::u8* dst_buf) {
          if (stream_needs_unpack[s]) {
            temp_swapped.resize(static_cast<size_t>(cache_verts) * src_stride);
            SwapVertexData(temp_swapped.data(), src_ptr, cache_verts, src_stride, s, elems, fmts);
            std::memset(dst_buf, 0, static_cast<size_t>(cache_verts) * out_stride);
            for (rex::u32 v = 0; v < cache_verts; ++v) {
              const rex::u8* sv = temp_swapped.data() + static_cast<size_t>(v) * src_stride;
              rex::u8* dv = dst_buf + static_cast<size_t>(v) * out_stride;
              for (size_t i = 0; i < elems.size(); ++i) {
                if (elems[i].stream != s || elems[i].offset + fmts[i].byte_size > src_stride) {
                  continue;
                }
                UnpackElementToFloat(sv + elems[i].offset, dv + unpacked_offsets[i], fmts[i]);
              }
            }
          } else {
            SwapVertexData(dst_buf, src_ptr, cache_verts, src_stride, s, elems, fmts);
          }
        };
        if (it != vb_cache_.end()) {
          it->second.mutation_count++;
          if (it->second.mutation_count >= 2u) {
            it->second.is_dynamic = true;
          } else if (it->second.buf) {
            if (void* mapped = it->second.buf->map()) {
              fill_vb(static_cast<rex::u8*>(mapped));
              it->second.buf->unmap();
              it->second.fingerprint = fp;
              it->second.last_use_frame = cur_swap_for_vb;
              slots.emplace_back(s, out_stride);
              vb_views.emplace_back(it->second.buf->at(0), it->second.bytes);
              stream_bound[s] = true;
              stat_vb_misses_.fetch_add(1, std::memory_order_relaxed);
              continue;
            }
          }
        } else {
          EvictVbCacheIfNeededLocked(cache_bytes);
          if (vb_cache_bytes_ + cache_bytes <= kMaxVbCacheBytes) {
            auto buf = device_->createBuffer(
                plume::RenderBufferDesc::VertexBuffer(cache_bytes, plume::RenderHeapType::UPLOAD));
            if (buf) {
              if (void* mapped = buf->map()) {
                fill_vb(static_cast<rex::u8*>(mapped));
                buf->unmap();
                CachedVb cvb{};
                cvb.buf = std::move(buf);
                cvb.bytes = static_cast<rex::u32>(cache_bytes);
                cvb.out_stride = out_stride;
                cvb.fingerprint = fp;
                cvb.last_use_frame = cur_swap_for_vb;
                plume::RenderBuffer* raw_buf = cvb.buf.get();
                const rex::u32 raw_bytes = cvb.bytes;
                vb_cache_bytes_ += cache_bytes;
                vb_cache_.emplace(vkey, std::move(cvb));
                slots.emplace_back(s, out_stride);
                vb_views.emplace_back(raw_buf->at(0), raw_bytes);
                stream_bound[s] = true;
                stat_vb_misses_.fetch_add(1, std::memory_order_relaxed);
                continue;
              }
            }
          }
        }
      }
    }

    const rex::u32 out_v_count = is_rectlist ? (rect_count * 4u) : v_count;
    const rex::u64 vbytes = static_cast<rex::u64>(out_v_count) * out_stride;
    const UploadAlloc va = AllocUploadLocked(vbytes, 16u);
    if (!va.cpu) {
      stat_skipped_ring_full_.fetch_add(1, std::memory_order_relaxed);
      return;
    }

    // Helper: produce swapped (and optionally float-unpacked) vertex array.
    std::vector<rex::u8> staging;
    rex::u8* target_buf = static_cast<rex::u8*>(va.cpu);
    if (is_rectlist || stream_needs_unpack[s]) {
      staging.resize(static_cast<size_t>(v_count) * out_stride);
      target_buf = staging.data();
    }

    if (stream_needs_unpack[s]) {
      temp_swapped.resize(static_cast<size_t>(v_count) * src_stride);
      SwapVertexData(temp_swapped.data(), src_ptr, v_count, src_stride, s, elems, fmts);
      std::memset(target_buf, 0, static_cast<size_t>(v_count) * out_stride);
      for (rex::u32 v = 0; v < v_count; ++v) {
        const rex::u8* sv = temp_swapped.data() + static_cast<size_t>(v) * src_stride;
        rex::u8* dv = target_buf + static_cast<size_t>(v) * out_stride;
        for (size_t i = 0; i < elems.size(); ++i) {
          if (elems[i].stream != s || elems[i].offset + fmts[i].byte_size > src_stride) {
            continue;
          }
          UnpackElementToFloat(sv + elems[i].offset, dv + unpacked_offsets[i], fmts[i]);
        }
      }
    } else {
      SwapVertexData(target_buf, src_ptr, v_count, src_stride, s, elems, fmts);
    }

    if (is_rectlist) {
      rex::u8* dst_rect = static_cast<rex::u8*>(va.cpu);
      const rex::u32 base_v = is_up ? 0u : params.start_vertex;
      for (rex::u32 r = 0; r < rect_count; ++r) {
        const rex::u32 i0 = indexed ? (static_cast<rex::u32>(std::max<rex::i32>(0, params.base_vertex)) + host_indices[r * 3 + 0]) : (base_v + r * 3 + 0);
        const rex::u32 i1 = indexed ? (static_cast<rex::u32>(std::max<rex::i32>(0, params.base_vertex)) + host_indices[r * 3 + 1]) : (base_v + r * 3 + 1);
        const rex::u32 i2 = indexed ? (static_cast<rex::u32>(std::max<rex::i32>(0, params.base_vertex)) + host_indices[r * 3 + 2]) : (base_v + r * 3 + 2);
        if (i0 >= v_count || i1 >= v_count || i2 >= v_count) {
          return;
        }
        const rex::u8* v0 = target_buf + static_cast<size_t>(i0) * out_stride;
        const rex::u8* v1 = target_buf + static_cast<size_t>(i1) * out_stride;
        const rex::u8* v2 = target_buf + static_cast<size_t>(i2) * out_stride;
        rex::u8* d0 = dst_rect + static_cast<size_t>(r * 4 + 0) * out_stride;
        rex::u8* d1 = dst_rect + static_cast<size_t>(r * 4 + 1) * out_stride;
        rex::u8* d2 = dst_rect + static_cast<size_t>(r * 4 + 2) * out_stride;
        rex::u8* d3 = dst_rect + static_cast<size_t>(r * 4 + 3) * out_stride;
        std::memcpy(d0, v0, out_stride);
        std::memcpy(d1, v1, out_stride);
        std::memcpy(d2, v2, out_stride);
        ExpandRectListVertex(v0, v1, v2, d3, out_stride, s, ie);
      }
    } else if (stream_needs_unpack[s]) {
      std::memcpy(va.cpu, target_buf, static_cast<size_t>(v_count) * out_stride);
    }

    slots.emplace_back(s, out_stride);
    vb_views.emplace_back(va.buffer->at(va.offset), static_cast<rex::u32>(vbytes));
    stream_bound[s] = true;
  }
  if (slots.empty()) {
    return;
  }

  // Filter input elements to only streams actually bound in `slots`, and recompute vdecl_hash.
  std::vector<plume::RenderInputElement> bound_ie;
  bound_ie.reserve(ie.size());
  vdecl_hash = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < ie.size(); ++i) {
    if (ie[i].slotIndex < 16u && stream_bound[ie[i].slotIndex]) {
      bound_ie.push_back(ie[i]);
      vdecl_hash = HashMix64(vdecl_hash, (static_cast<rex::u64>(ie[i].slotIndex) << 48) |
                                             (static_cast<rex::u64>(ie[i].alignedByteOffset) << 32) |
                                             elems[i].type);
      vdecl_hash = HashMix64(vdecl_hash, (static_cast<rex::u64>(ie[i].location) << 8) |
                                             static_cast<rex::u64>(ie[i].format));
    }
  }
  if (bound_ie.empty()) {
    return;
  }

  if (is_rectlist) {
    draw_idx_count = rect_count * 6u;
    const UploadAlloc ria = AllocUploadLocked(draw_idx_count * 4u, 16u);
    if (!ria.cpu) return;
    rex::u32* d = static_cast<rex::u32*>(ria.cpu);
    for (rex::u32 r = 0; r < rect_count; ++r) {
      const rex::u32 b = r * 4u;
      d[r * 6 + 0] = b + 0u;
      d[r * 6 + 1] = b + 1u;
      d[r * 6 + 2] = b + 2u;
      d[r * 6 + 3] = b + 1u;
      d[r * 6 + 4] = b + 3u;
      d[r * 6 + 5] = b + 2u;
    }
    ib_view = plume::RenderIndexBufferView(ria.buffer->at(ria.offset), draw_idx_count * 4u,
                                           plume::RenderFormat::R32_UINT);
    has_ib = true;
    stat_rectlist_.fetch_add(1, std::memory_order_relaxed);
  }

  const ActiveTargetState tgt = ResolveTargetStateLocked(dev, base, !has_ps);
  const plume::RenderPrimitiveTopology topo = xenos::DecodePrimitiveTopology(params.prim_type);

  // Build PSO key & pipeline.
  PsoKey pso_key{};
  pso_key.vs_hash = vs_it->second.hash;
  pso_key.ps_hash = has_ps ? ps_it->second.hash : 0;
  pso_key.vdecl_hash = vdecl_hash;
  pso_key.rb_depth = LoadBE32(base, dev + kDevRbDepthCtrl);
  pso_key.rb_stencil_refmask = LoadBE32(base, dev + kDevRbStencilRefMask);
  pso_key.rb_blend[0] = LoadBE32(base, dev + kDevRbBlendCtrl0);
  pso_key.rb_blend[1] = (tgt.rt_count > 1u) ? LoadBE32(base, dev + kDevRbBlendCtrl1) : 0u;
  pso_key.rb_blend[2] = (tgt.rt_count > 2u) ? LoadBE32(base, dev + kDevRbBlendCtrl2) : 0u;
  pso_key.rb_blend[3] = (tgt.rt_count > 3u) ? LoadBE32(base, dev + kDevRbBlendCtrl3) : 0u;
  pso_key.color_mask = LoadBE32(base, dev + kDevRbColorMask);
  pso_key.cull_face = LoadBE32(base, dev + kDevPaScModeCntl);
  pso_key.topology = topo;
  pso_key.rt_count = tgt.rt_count;
  for (rex::u32 i = 0; i < 4u; ++i) {
    pso_key.rt_formats[i] = tgt.rt_formats[i];
  }
  pso_key.ds_format = tgt.ds_format;
  pso_key.has_ps = has_ps;

  plume::RenderPipeline* pso = GetOrCreatePsoLocked(pso_key, vs, ps, bound_ie, slots);
  if (!pso) {
    stat_skipped_no_pso_.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  // Upload textures BEFORE taking CB UploadAlloc pointers (in case texture upload flushes ring).
#ifdef N09_HAS_SHADER_CACHE
  rex::shader::SharedConstants shared{};
  rex::u32* tex2d_tbl = reinterpret_cast<rex::u32*>(shared.padding_0 + 0);
  rex::u32* tex3d_tbl = reinterpret_cast<rex::u32*>(shared.padding_0 + 64);
  rex::u32* texcube_tbl = reinterpret_cast<rex::u32*>(shared.padding_0 + 128);
  rex::u32* samp_tbl = reinterpret_cast<rex::u32*>(shared.padding_0 + 192);

  for (rex::u32 s = 0; s < 16u; ++s) {
    tex2d_tbl[s] = 0u;
    tex3d_tbl[s] = 0u;
    texcube_tbl[s] = 0u;
    samp_tbl[s] = 0u;
    const rex::u32 tex_va = (rec && rec->tex_va[s]) ? rec->tex_va[s] : LoadBE32(base, dev + kDevTex0 + s * 4u);
    if (!IsValidGuestPtr(tex_va)) {
      continue;
    }
    rex::u32 fw[6]{};
    rex::u32 sw[6]{};
    for (rex::u32 w = 0; w < 6u; ++w) {
      fw[w] = LoadBE32(base, tex_va + 28u + w * 4u);
      sw[w] = LoadBE32(base, dev + kDevTexFetchBase + s * 24u + w * 4u);
      const rex::u32 lin = s * 6u + w;
      shared.g_TextureFetchConstants[lin / 4u][lin % 4u] = fw[w];
    }
    const rex::u32 dim = (fw[5] >> 9) & 3u;
    if (dim == 2u) {
      tex3d_tbl[s] = GetOrUploadTex3DLocked(tex_va, fw, base);
    } else if (dim == 3u) {
      texcube_tbl[s] = GetOrUploadTexCubeLocked(tex_va, fw, base);
    } else {
      tex2d_tbl[s] = GetOrUploadTex2DLocked(tex_va, fw, base);
    }
    const rex::u32* samp_fw = (sw[0] != 0u) ? sw : fw;
    samp_tbl[s] = GetOrCreateSamplerLocked(samp_fw);
  }

  for (rex::u32 i = 0; i < 4u; ++i) {
    shared.g_BooleansArray[0][i] = LoadBE32(base, dev + kDevVsBools + i * 4u);
    shared.g_BooleansArray[1][i] = LoadBE32(base, dev + kDevPsBools + i * 4u);
  }
  shared.g_HalfPixelOffset[0] = 0.0f;
  shared.g_HalfPixelOffset[1] = 0.0f;
  shared.g_AlphaTestReference = LoadBEF32(base, dev + kDevRbAlphaRef);
  const rex::u32 color_ctrl = LoadBE32(base, dev + kDevRbColorCtrl);
  shared.g_AlphaTestFunction = (color_ctrl & 0x8u) ? (color_ctrl & 0x7u) : 7u;
#endif

  // Upload VS/PS/Shared constants (256 x float4 each, BE->LE swapped).
  const UploadAlloc vs_cb = AllocUploadLocked(4096u, 256u);
  const UploadAlloc ps_cb = AllocUploadLocked(4096u, 256u);
  const UploadAlloc sh_cb = AllocUploadLocked(AlignUpU64(sizeof(rex::shader::SharedConstants), 256u), 256u);
  if (!vs_cb.cpu || !ps_cb.cpu || !sh_cb.cpu) {
    stat_skipped_ring_full_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  {
    rex::u32* d = static_cast<rex::u32*>(vs_cb.cpu);
    for (rex::u32 i = 0; i < 1024u; ++i) {
      d[i] = LoadBE32(base, dev + kDevVsConst + i * 4u);
    }
  }
  {
    rex::u32* d = static_cast<rex::u32*>(ps_cb.cpu);
    for (rex::u32 i = 0; i < 1024u; ++i) {
      d[i] = LoadBE32(base, dev + kDevPsConst + i * 4u);
    }
  }
#ifdef N09_HAS_SHADER_CACHE
  std::memcpy(sh_cb.cpu, &shared, sizeof(shared));
#endif

  plume::RenderCommandList* cmd = guest_cmds_[guest_slot_].get();
  EnsureTargetBoundLocked(cmd, tgt);

  float vp_x = LoadBEF32(base, dev + kDevVpX);
  float vp_y = LoadBEF32(base, dev + kDevVpY);
  float vp_w = LoadBEF32(base, dev + kDevVpW);
  float vp_h = LoadBEF32(base, dev + kDevVpH);
  float vp_min_z = LoadBEF32(base, dev + kDevVpMinZ);
  float vp_max_z = LoadBEF32(base, dev + kDevVpMaxZ);
  const float fb_wf = static_cast<float>(tgt.width);
  const float fb_hf = static_cast<float>(tgt.height);
  if (vp_w <= 0.0f || vp_h <= 0.0f || vp_x >= fb_wf || vp_y >= fb_hf) {
    vp_x = 0.0f;
    vp_y = 0.0f;
    vp_w = fb_wf;
    vp_h = fb_hf;
    vp_min_z = 0.0f;
    vp_max_z = 1.0f;
  } else {
    vp_w = std::min(vp_w, fb_wf - std::max(0.0f, vp_x));
    vp_h = std::min(vp_h, fb_hf - std::max(0.0f, vp_y));
  }
  if (in_tiling_ && tile_full_w_ > 0u && tile_full_h_ > 0u && vp_x == 0.0f && vp_y == 0.0f &&
      (vp_w < static_cast<float>(tile_full_w_) || vp_h < static_cast<float>(tile_full_h_))) {
    vp_w = fb_wf;
    vp_h = fb_hf;
  }
  if (is_vulkan_) {
    cmd->setViewports(plume::RenderViewport(vp_x, vp_y + vp_h, vp_w, -vp_h, vp_min_z, vp_max_z));
  } else {
    cmd->setViewports(plume::RenderViewport(vp_x, vp_y, vp_w, vp_h, vp_min_z, vp_max_z));
  }

  if (LoadBE32(base, dev + kDevScissorEnable) != 0) {
    const int32_t sl = std::clamp(static_cast<int32_t>(LoadBE32(base, dev + kDevScissorRect + 0u)),
                                  0, static_cast<int32_t>(tgt.width));
    const int32_t st = std::clamp(static_cast<int32_t>(LoadBE32(base, dev + kDevScissorRect + 4u)),
                                  0, static_cast<int32_t>(tgt.height));
    const int32_t sr = std::clamp(static_cast<int32_t>(LoadBE32(base, dev + kDevScissorRect + 8u)),
                                  0, static_cast<int32_t>(tgt.width));
    const int32_t sb = std::clamp(static_cast<int32_t>(LoadBE32(base, dev + kDevScissorRect + 12u)),
                                  0, static_cast<int32_t>(tgt.height));
    if (sr > sl && sb > st) {
      cmd->setScissors(plume::RenderRect(sl, st, sr, sb));
    } else {
      cmd->setScissors(plume::RenderRect(0, 0, static_cast<int32_t>(tgt.width),
                                         static_cast<int32_t>(tgt.height)));
    }
  } else {
    cmd->setScissors(plume::RenderRect(0, 0, static_cast<int32_t>(tgt.width),
                                       static_cast<int32_t>(tgt.height)));
  }

  cmd->setGraphicsPipelineLayout(main_layout_.get());
  cmd->setPipeline(pso);
  for (rex::u32 i = 0; i < main_sets_.size(); ++i) {
    cmd->setGraphicsDescriptorSet(main_sets_[i].get(), i);
  }
  if (is_vulkan_) {
    struct PushBDAs {
      rex::u64 vs;
      rex::u64 ps;
      rex::u64 shared;
    } bdas{vs_cb.gpu_addr, ps_cb.gpu_addr, sh_cb.gpu_addr};
    cmd->setGraphicsPushConstants(0, &bdas, 0, sizeof(bdas));
  } else {
    cmd->setGraphicsRootDescriptor(vs_cb.buffer->at(vs_cb.offset), 0);
    cmd->setGraphicsRootDescriptor(ps_cb.buffer->at(ps_cb.offset), 1);
    cmd->setGraphicsRootDescriptor(sh_cb.buffer->at(sh_cb.offset), 2);
  }

  cmd->setVertexBuffers(0, vb_views.data(), static_cast<uint32_t>(vb_views.size()), slots.data());
  if (has_ib) {
    cmd->setIndexBuffer(&ib_view);
    const rex::i32 draw_base_v =
        (is_rectlist || params.prim_type == 5u || params.prim_type == 13u) ? 0 : params.base_vertex;
    cmd->drawIndexedInstanced(draw_idx_count, 1, 0, draw_base_v, 0);
  } else if (params.prim_type == 5u && params.vertex_count >= 3u) {  // TRIANGLEFAN
    const rex::u32 tris = params.vertex_count - 2u;
    const rex::u32 idx_cnt = tris * 3u;
    const UploadAlloc fan_ib = AllocUploadLocked(idx_cnt * 4u, 16u);
    if (fan_ib.cpu) {
      rex::u32* d = static_cast<rex::u32*>(fan_ib.cpu);
      const rex::u32 base_v = is_up ? 0u : params.start_vertex;
      for (rex::u32 t = 0; t < tris; ++t) {
        d[t * 3 + 0] = base_v;
        d[t * 3 + 1] = base_v + t + 1u;
        d[t * 3 + 2] = base_v + t + 2u;
      }
      const plume::RenderIndexBufferView fv(fan_ib.buffer->at(fan_ib.offset), idx_cnt * 4u,
                                            plume::RenderFormat::R32_UINT);
      cmd->setIndexBuffer(&fv);
      cmd->drawIndexedInstanced(idx_cnt, 1, 0, 0, 0);
    }
  } else if (params.prim_type == 13u && params.vertex_count >= 4u) {  // QUADLIST
    const rex::u32 quads = params.vertex_count / 4u;
    const rex::u32 idx_cnt = quads * 6u;
    const UploadAlloc quad_ib = AllocUploadLocked(idx_cnt * 4u, 16u);
    if (quad_ib.cpu) {
      rex::u32* d = static_cast<rex::u32*>(quad_ib.cpu);
      const rex::u32 base_v = is_up ? 0u : params.start_vertex;
      for (rex::u32 q = 0; q < quads; ++q) {
        const rex::u32 v = base_v + q * 4u;
        d[q * 6 + 0] = v + 0u;
        d[q * 6 + 1] = v + 1u;
        d[q * 6 + 2] = v + 2u;
        d[q * 6 + 3] = v + 0u;
        d[q * 6 + 4] = v + 2u;
        d[q * 6 + 5] = v + 3u;
      }
      const plume::RenderIndexBufferView qv(quad_ib.buffer->at(quad_ib.offset), idx_cnt * 4u,
                                            plume::RenderFormat::R32_UINT);
      cmd->setIndexBuffer(&qv);
      cmd->drawIndexedInstanced(idx_cnt, 1, 0, 0, 0);
    }
  } else {
    cmd->drawInstanced(params.vertex_count, 1, is_up ? 0 : params.start_vertex, 0);
  }
  const rex::u64 draw_idx = stat_draws_.fetch_add(1, std::memory_order_relaxed) + 1;
  const rex::u64 cur_swap = stat_swaps_.load(std::memory_order_relaxed);
  if (draw_idx <= 8 || cur_swap < 3u) {
    REXLOG_INFO(
        "[NATIVE-REN] [F{}] Draw #{}: prim={} vs=0x{:016X} ps=0x{:016X} vcnt={} icnt={} up={} rt={}x{}x{} elems={}",
        cur_swap, draw_idx, params.prim_type, pso_key.vs_hash, pso_key.ps_hash, params.vertex_count,
        params.index_count, is_up ? 1 : 0, tgt.width, tgt.height, tgt.rt_count, ie.size());
  }
}

void NativeRenderer::OnResolve(rex::u32 dev_va, rex::u32 flags, rex::u32 src_rect_va,
                               rex::u32 dst_tex_va, rex::u32 dst_pt_va, rex::u32 clear_color_va,
                               float clear_z, rex::u32 clear_stencil, rex::u8* base) {
  if (!initialized_) {
    return;
  }
  std::lock_guard lock(mutex_);
  guest_mem_base_ = base;
  if (suppress_tiling_resolves_) {
    return;
  }
  OnResolveLocked(dev_va, flags, src_rect_va, dst_tex_va, dst_pt_va, clear_color_va, clear_z,
                  clear_stencil, base);
}

void NativeRenderer::OnResolveLocked(rex::u32 dev_va, rex::u32 flags, rex::u32 src_rect_va,
                                     rex::u32 dst_tex_va, rex::u32 dst_pt_va,
                                     rex::u32 clear_color_va, float clear_z,
                                     rex::u32 clear_stencil, rex::u8* base) {
  if (!BeginGuestCmdLocked()) {
    return;
  }
  plume::RenderCommandList* cmd = guest_cmds_[guest_slot_].get();
  const rex::u32 src_sel = flags & 7u;
  const bool is_depth_resolve = (src_sel == 4u);
  const ActiveTargetState tgt = ResolveTargetStateLocked(dev_va, base, false);
  ManagedTarget* src_rt = tgt.rt;
  if (!is_depth_resolve && src_sel < 4u && src_sel < tgt.rt_count && tgt.rts[src_sel]) {
    src_rt = tgt.rts[src_sel];
  }
  const rex::u64 cur_swap = stat_swaps_.load(std::memory_order_relaxed);

  if (!is_depth_resolve && IsValidGuestPtr(dst_tex_va) && src_rt && src_rt->texture) {
    rex::u32 dw[6]{};
    for (rex::u32 w = 0; w < 6u; ++w) {
      dw[w] = LoadBE32(base, dst_tex_va + 28u + w * 4u);
    }
    const xenos::XenosTexFetch f = xenos::DecodeTexFetch(dw);
    const rex::u32 phys_key = dw[1] & 0x1FFFF000u;
    if (cur_swap < 3u) {
      REXLOG_INFO("[NATIVE-REN] [F{}] Resolve flags=0x{:X} src={}x{} dst=0x{:08X} ({}x{} fmt={})",
                  cur_swap, flags, src_rt->width, src_rt->height, dst_tex_va, f.width, f.height,
                  f.data_format);
    }
    if (f.width > 0 && f.height > 0 && f.width <= 4096u && f.height <= 4096u) {
      CachedTex2D* dst =
          GetOrCreateResolvedTex2DLocked(dst_tex_va, phys_key, f.width, f.height, src_rt->format);
      if (dst && dst->texture) {
        rex::u32 sx = 0, sy = 0;
        rex::u32 cw = std::min(src_rt->width, f.width);
        rex::u32 ch = std::min(src_rt->height, f.height);
        if (IsValidGuestPtr(src_rect_va)) {
          const int32_t sl = static_cast<int32_t>(LoadBE32(base, src_rect_va + 0u));
          const int32_t st = static_cast<int32_t>(LoadBE32(base, src_rect_va + 4u));
          const int32_t sr = static_cast<int32_t>(LoadBE32(base, src_rect_va + 8u));
          const int32_t sb = static_cast<int32_t>(LoadBE32(base, src_rect_va + 12u));
          if (sr > sl && sb > st) {
            const int32_t c_sl = std::clamp(sl, 0, static_cast<int32_t>(src_rt->width));
            const int32_t c_st = std::clamp(st, 0, static_cast<int32_t>(src_rt->height));
            const int32_t c_sr = std::clamp(sr, 0, static_cast<int32_t>(src_rt->width));
            const int32_t c_sb = std::clamp(sb, 0, static_cast<int32_t>(src_rt->height));
            if (c_sr > c_sl && c_sb > c_st) {
              sx = static_cast<rex::u32>(c_sl);
              sy = static_cast<rex::u32>(c_st);
              cw = static_cast<rex::u32>(c_sr - c_sl);
              ch = static_cast<rex::u32>(c_sb - c_st);
            }
          }
        }
        rex::u32 dx = 0, dy = 0;
        if (IsValidGuestPtr(dst_pt_va)) {
          const int32_t px = static_cast<int32_t>(LoadBE32(base, dst_pt_va + 0u));
          const int32_t py = static_cast<int32_t>(LoadBE32(base, dst_pt_va + 4u));
          if (px >= 0 && py >= 0 && static_cast<rex::u32>(px) < f.width &&
              static_cast<rex::u32>(py) < f.height) {
            dx = static_cast<rex::u32>(px);
            dy = static_cast<rex::u32>(py);
          }
        }
        cw = std::min(cw, f.width - dx);
        ch = std::min(ch, f.height - dy);
        if (cw > 0u && ch > 0u) {
          const plume::RenderBox box(static_cast<int32_t>(sx), static_cast<int32_t>(sy),
                                     static_cast<int32_t>(sx + cw), static_cast<int32_t>(sy + ch),
                                     0, 1);
          TransitionTextureLocked(cmd, src_rt->texture, src_rt->layout,
                                  plume::RenderTextureLayout::COPY_SOURCE);
          TransitionTextureLocked(cmd, dst->texture.get(), dst->layout,
                                  plume::RenderTextureLayout::COPY_DEST);
          cmd->copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(dst->texture.get()),
                                 plume::RenderTextureCopyLocation::Subresource(src_rt->texture),
                                 dx, dy, 0, &box);
          // Pipelined Adaptive HDR luminance readback (dfmt=36 GPUTEXTUREFORMAT_32_FLOAT -> guest RAM).
          if (f.data_format == 36u && IsValidGuestPtr(f.guest_va) && f.width > 0u &&
              f.width <= 512u && f.height > 0u && f.height <= 512u &&
              (src_rt->format == plume::RenderFormat::R32G32_FLOAT ||
               src_rt->format == plume::RenderFormat::R32_FLOAT)) {
            const rex::u32 bpp = (src_rt->format == plume::RenderFormat::R32G32_FLOAT) ? 8u : 4u;
            const rex::u32 rw = std::min(src_rt->width, f.width);
            const rex::u32 rh = std::min(src_rt->height, f.height);
            const rex::u32 row_pitch = AlignUpU32(rw * bpp, 256u);
            const rex::u32 row_texels = row_pitch / bpp;
            const rex::u64 need_bytes = static_cast<rex::u64>(row_pitch) * rh;
            PendingCpuReadback& rb = cpu_readbacks_[guest_slot_];
            if (!rb.buf || rb.buf_bytes < need_bytes) {
              rb.buf = device_->createBuffer(plume::RenderBufferDesc::ReadbackBuffer(need_bytes));
              rb.buf_bytes = rb.buf ? need_bytes : 0;
            }
            if (rb.buf) {
              const plume::RenderBox rbox(0, 0, static_cast<int32_t>(rw), static_cast<int32_t>(rh),
                                          0, 1);
              cmd->copyTextureRegion(
                  plume::RenderTextureCopyLocation::PlacedFootprint(
                      rb.buf.get(), src_rt->format, rw, rh, 1, row_texels, 0),
                  plume::RenderTextureCopyLocation::Subresource(src_rt->texture), 0, 0, 0, &rbox);
              rb.active = true;
              rb.guest_va = f.guest_va;
              rb.width = rw;
              rb.height = rh;
              rb.pitch_texels = f.pitch_texels;
              rb.endian = f.endian;
              rb.tiled = f.tiled;
              rb.src_bpp = bpp;
              rb.row_pitch = row_pitch;
            }
          }
          TransitionTextureLocked(cmd, dst->texture.get(), dst->layout,
                                  plume::RenderTextureLayout::SHADER_READ);
          bound_fb_ = nullptr;
          fb_bound_ = false;
        }
      }
    }
  } else if (is_depth_resolve && IsValidGuestPtr(dst_tex_va) && tgt.ds && tgt.ds->texture) {
    rex::u32 dw[6]{};
    for (rex::u32 w = 0; w < 6u; ++w) {
      dw[w] = LoadBE32(base, dst_tex_va + 28u + w * 4u);
    }
    const xenos::XenosTexFetch f = xenos::DecodeTexFetch(dw);
    const rex::u32 phys_key = dw[1] & 0x1FFFF000u;
    if (f.width == tgt.ds->width && f.height == tgt.ds->height) {
      CachedTex2D* dst = GetOrCreateResolvedTex2DLocked(
          dst_tex_va, phys_key, f.width, f.height, plume::RenderFormat::D32_FLOAT_S8_UINT);
      if (dst && dst->texture) {
        TransitionTextureLocked(cmd, tgt.ds->texture, tgt.ds->layout,
                                plume::RenderTextureLayout::COPY_SOURCE);
        TransitionTextureLocked(cmd, dst->texture.get(), dst->layout,
                                plume::RenderTextureLayout::COPY_DEST);
        cmd->copyTexture(dst->texture.get(), tgt.ds->texture);
        TransitionTextureLocked(cmd, dst->texture.get(), dst->layout,
                                plume::RenderTextureLayout::SHADER_READ);
        TransitionTextureLocked(cmd, tgt.ds->texture, tgt.ds->layout,
                                plume::RenderTextureLayout::DEPTH_WRITE);
        bound_fb_ = nullptr;
        fb_bound_ = false;
      }
    }
  }

  // D3DRESOLVE_CLEARRENDERTARGET (0x100) / D3DRESOLVE_CLEARDEPTHSTENCIL (0x200)
  if ((flags & 0x300u) != 0u) {
    EnsureTargetBoundLocked(cmd, tgt);
    if ((flags & 0x100u) != 0u && tgt.rt) {
      float cr = 0.0f, cg = 0.0f, cb = 0.0f, ca = 1.0f;
      if (IsValidGuestPtr(clear_color_va)) {
        cr = LoadBEF32(base, clear_color_va + 0u);
        cg = LoadBEF32(base, clear_color_va + 4u);
        cb = LoadBEF32(base, clear_color_va + 8u);
        ca = LoadBEF32(base, clear_color_va + 12u);
      }
      cmd->clearColor(0, plume::RenderColor(cr, cg, cb, ca));
    }
    if ((flags & 0x200u) != 0u && tgt.ds) {
      cmd->clearDepthStencil(true, true, clear_z, clear_stencil);
    }
  }
  stat_resolves_.fetch_add(1, std::memory_order_relaxed);
}

void NativeRenderer::OnSwap(rex::u32 /*dev_va*/, rex::u32 front_tex_va, rex::u8* base) {
  if (!initialized_) {
    NotifyNativeGuestSwap();
    return;
  }
  {
    std::lock_guard lock(mutex_);
    guest_mem_base_ = base;
    const rex::u64 next_swap = stat_swaps_.load(std::memory_order_relaxed) + 1u;
    if (next_swap <= 3u) {
      REXLOG_INFO("[NATIVE-REN] [F{}] Swap (cmd_open={} front=0x{:08X} write_idx={})",
                  next_swap - 1u, cmd_open_ ? 1 : 0, front_tex_va, present_write_idx_);
    }
    if (cmd_open_) {
      plume::RenderCommandList* cmd = guest_cmds_[guest_slot_].get();
      // Prefer the resolved front_tex_va if 1280x720 RGBA8; otherwise fall back to primary_rt_.
      CachedTex2D* src_cached = nullptr;
      if (IsValidGuestPtr(front_tex_va)) {
        const rex::u64 key = 0x5245534F00000000ull | static_cast<rex::u64>(front_tex_va);
        auto it = tex2d_cache_.find(key);
        if (it != tex2d_cache_.end() && it->second.gpu_resolved && it->second.texture &&
            it->second.width == kOffscreenW && it->second.height == kOffscreenH &&
            (it->second.format == plume::RenderFormat::R8G8B8A8_UNORM ||
             it->second.format == plume::RenderFormat::R8G8B8A8_UNORM_SRGB)) {
          src_cached = &it->second;
        }
      }
      if (src_cached) {
        TransitionTextureLocked(cmd, src_cached->texture.get(), src_cached->layout,
                                plume::RenderTextureLayout::COPY_SOURCE);
        TransitionTextureLocked(cmd, present_color_[present_write_idx_].get(),
                                present_color_layout_[present_write_idx_],
                                plume::RenderTextureLayout::COPY_DEST);
        cmd->copyTexture(present_color_[present_write_idx_].get(), src_cached->texture.get());
        TransitionTextureLocked(cmd, present_color_[present_write_idx_].get(),
                                present_color_layout_[present_write_idx_],
                                plume::RenderTextureLayout::SHADER_READ);
        TransitionTextureLocked(cmd, src_cached->texture.get(), src_cached->layout,
                                plume::RenderTextureLayout::SHADER_READ);
        bound_fb_ = nullptr;
        fb_bound_ = false;
      } else {
        CopyOffscreenToPresentLocked();
      }

      const bool take_snap = (readback_buf_ && snapshot_swaps_.count(next_swap) != 0);
      if (take_snap) {
        TransitionTextureLocked(cmd, present_color_[present_write_idx_].get(),
                                present_color_layout_[present_write_idx_],
                                plume::RenderTextureLayout::COPY_SOURCE);
        cmd->copyTextureRegion(
            plume::RenderTextureCopyLocation::PlacedFootprint(
                readback_buf_.get(), plume::RenderFormat::R8G8B8A8_UNORM, kOffscreenW, kOffscreenH,
                1, kOffscreenW, 0),
            plume::RenderTextureCopyLocation::Subresource(
                present_color_[present_write_idx_].get()));
        TransitionTextureLocked(cmd, present_color_[present_write_idx_].get(),
                                present_color_layout_[present_write_idx_],
                                plume::RenderTextureLayout::SHADER_READ);
      }
      const rex::u32 submitted_slot = guest_slot_;
      SubmitGuestCmdLocked();
      if (take_snap) {
        WaitFenceLocked(guest_fences_[submitted_slot].get());
        guest_submitted_[submitted_slot] = false;
        CompleteCpuReadbackLocked(submitted_slot, base);
        WriteSnapshotPPM(next_swap);
      }
      present_read_idx_.store(present_write_idx_, std::memory_order_release);
      has_rendered_frame_.store(true, std::memory_order_release);
      present_write_idx_ = (present_write_idx_ + 1u) % kPresentBuffers;
      frame_resolved_ = false;
    }
    stat_swaps_.fetch_add(1, std::memory_order_relaxed);
  }
  NotifyNativeGuestSwap();
}

void NativeRenderer::BlitToSwapchain(plume::RenderCommandList* present_cmd, rex::u32 dst_w,
                                     rex::u32 dst_h) {
  if (!initialized_ || !blit_pso_ || !present_cmd || dst_w == 0 || dst_h == 0) {
    return;
  }
  if (!has_rendered_frame_.load(std::memory_order_acquire)) {
    return;
  }
  const rex::u32 idx = present_read_idx_.load(std::memory_order_acquire) % kPresentBuffers;
  // Aspect-preserving 16:9 letterbox/pillarbox.
  const float dst_aspect = static_cast<float>(dst_w) / static_cast<float>(dst_h);
  const float src_aspect = static_cast<float>(kOffscreenW) / static_cast<float>(kOffscreenH);
  float vx = 0.0f, vy = 0.0f, vw = static_cast<float>(dst_w), vh = static_cast<float>(dst_h);
  if (dst_aspect > src_aspect) {
    vw = vh * src_aspect;
    vx = (static_cast<float>(dst_w) - vw) * 0.5f;
  } else if (dst_aspect < src_aspect) {
    vh = vw / src_aspect;
    vy = (static_cast<float>(dst_h) - vh) * 0.5f;
  }
  if (is_vulkan_) {
    present_cmd->setViewports(plume::RenderViewport(vx, vy + vh, vw, -vh, 0.0f, 1.0f));
  } else {
    present_cmd->setViewports(plume::RenderViewport(vx, vy, vw, vh, 0.0f, 1.0f));
  }
  present_cmd->setScissors(
      plume::RenderRect(0, 0, static_cast<int32_t>(dst_w), static_cast<int32_t>(dst_h)));
  present_cmd->setGraphicsPipelineLayout(blit_layout_.get());
  present_cmd->setPipeline(blit_pso_.get());
  present_cmd->setGraphicsDescriptorSet(blit_tex_sets_[idx].get(), 0);
  present_cmd->setGraphicsDescriptorSet(blit_samp_set_.get(), 1);
  present_cmd->drawInstanced(3, 1, 0, 0);
  stat_blits_.fetch_add(1, std::memory_order_relaxed);
}

void NativeRenderer::LogStats() const {
  REXLOG_INFO(
      "[NATIVE-REN] Stats: draws={} skip_vb={} skip_nosh={} skip_nopso={} skip_ring={} "
      "ring_flush={} clears={} resolves={} swaps={} blits={} shaders={} psos={} rts={} "
      "tex_up={} tex3d={} texcube={} dyn_reup={} dirty_reup={} cb_rec={} cb_rep={} rectlist={} "
      "vb_cache={}({:.1f}MB) vb_hit={} vb_miss={} hdr_rb={}",
      stat_draws_.load(std::memory_order_relaxed),
      stat_skipped_vb_fetch_.load(std::memory_order_relaxed),
      stat_skipped_no_shader_.load(std::memory_order_relaxed),
      stat_skipped_no_pso_.load(std::memory_order_relaxed),
      stat_skipped_ring_full_.load(std::memory_order_relaxed),
      stat_ring_flushes_.load(std::memory_order_relaxed),
      stat_clears_.load(std::memory_order_relaxed),
      stat_resolves_.load(std::memory_order_relaxed),
      stat_swaps_.load(std::memory_order_relaxed),
      stat_blits_.load(std::memory_order_relaxed),
      stat_shaders_created_.load(std::memory_order_relaxed),
      stat_psos_created_.load(std::memory_order_relaxed),
      rt_pool_.size(),
      stat_textures_uploaded_.load(std::memory_order_relaxed),
      tex3d_cache_.size(),
      texcube_cache_.size(),
      stat_dynamic_reuploads_.load(std::memory_order_relaxed),
      stat_dirty_reuploads_.load(std::memory_order_relaxed),
      stat_cb_rec_.load(std::memory_order_relaxed),
      stat_cb_rep_.load(std::memory_order_relaxed),
      stat_rectlist_.load(std::memory_order_relaxed),
      vb_cache_.size(),
      static_cast<double>(vb_cache_bytes_) / (1024.0 * 1024.0),
      stat_vb_hits_.load(std::memory_order_relaxed),
      stat_vb_misses_.load(std::memory_order_relaxed),
      stat_cpu_readbacks_.load(std::memory_order_relaxed));
}

}  // namespace n09::gpu
