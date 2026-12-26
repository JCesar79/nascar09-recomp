// nascar09 - Phase 2: Native On2 VP6.1 Video Decoder Hooks (4 hooks)

#include "generated/default/nascar09_funcs.h"
#include "gpu/native/native_driver.h"
#include "gpu/native/native_renderer.h"
#include "n09_settings.h"
#include "video/native_vp6.h"

#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <rex/logging/log_category.h>

namespace n09 {

namespace {

std::mutex g_vp6_mutex;
std::unordered_map<u32, std::unique_ptr<nascar09::video::Vp6Decoder>> g_vp6_decoders;

std::atomic<u64> g_vp6_frames{0};
std::atomic<u64> g_vp6_fallbacks{0};
std::atomic<u64> g_vp6_copies{0};
std::atomic<u32> g_vp6_last_w{0};
std::atomic<u32> g_vp6_last_h{0};

}  // namespace

void LogVideoStats() {
  REXLOG_INFO(
      "[VP6] Stats: native_vp6={} frames={} fallbacks={} yuv_copies={} last_res={}x{}",
      g_native_vp6.load(std::memory_order_relaxed) ? 1 : 0,
      g_vp6_frames.load(std::memory_order_relaxed),
      g_vp6_fallbacks.load(std::memory_order_relaxed),
      g_vp6_copies.load(std::memory_order_relaxed),
      g_vp6_last_w.load(std::memory_order_relaxed),
      g_vp6_last_h.load(std::memory_order_relaxed));
}

}  // namespace n09

// ============================================================================
// VP6_StartDecoder (sub_82605108)
// Calls guest implementation to allocate PB_INSTANCE and padded YUV buffers,
// then attaches a native Vp6Decoder instance.
// ============================================================================

REX_HOOK_RAW(sub_82605108) {
  const u32 out_pbi_ptr = ctx.r3.u32;
  __imp__sub_82605108(ctx, base);
  if (ctx.r3.u32 != 0u && out_pbi_ptr != 0u) {
    const u32 pbi_va = REX_LOAD_U32(out_pbi_ptr);
    if (pbi_va != 0u) {
      std::lock_guard<std::mutex> lock(n09::g_vp6_mutex);
      n09::g_vp6_decoders[pbi_va] = std::make_unique<nascar09::video::Vp6Decoder>();
      REXLOG_INFO("[VP6] Started native VP6 decoder for pbi=0x{:08X} ({}x{})", pbi_va,
                  REX_LOAD_U32(pbi_va + 432u), REX_LOAD_U32(pbi_va + 436u));
    }
  }
}

// ============================================================================
// VP6_StopDecoder (sub_826056E8)
// ============================================================================

REX_HOOK_RAW(sub_826056E8) {
  const u32 pbi_ptr = ctx.r3.u32;
  const u32 pbi_va = pbi_ptr ? REX_LOAD_U32(pbi_ptr) : 0u;
  if (pbi_va != 0u) {
    std::lock_guard<std::mutex> lock(n09::g_vp6_mutex);
    n09::g_vp6_decoders.erase(pbi_va);
    REXLOG_INFO("[VP6] Stopped native VP6 decoder for pbi=0x{:08X}", pbi_va);
  }
  REX_MUSTTAIL return __imp__sub_826056E8(ctx, base);
}

// ============================================================================
// VP6_DecodeFrameToYUV (sub_82605380)
// r3 = pbi, r4 = src, r5 = src_size
// ============================================================================

REX_HOOK_RAW(sub_82605380) {
  if (!n09::g_native_vp6.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82605380(ctx, base);
  }
  const u32 pbi = ctx.r3.u32;
  const u32 src_va = ctx.r4.u32;
  const u32 src_size = ctx.r5.u32;
  if (!pbi || !src_va || src_size < 4u) {
    n09::g_vp6_fallbacks.fetch_add(1, std::memory_order_relaxed);
    REX_MUSTTAIL return __imp__sub_82605380(ctx, base);
  }

  const u8* src = REX_RAW_ADDR(src_va);
  nascar09::video::Vp6FrameHeader probe{};
  if (!nascar09::video::ProbeVp6Header(src, src_size, &probe)) {
    n09::g_vp6_fallbacks.fetch_add(1, std::memory_order_relaxed);
    REX_MUSTTAIL return __imp__sub_82605380(ctx, base);
  }

  if (probe.frame_type == 0u &&
      (probe.width != REX_LOAD_U32(pbi + 432u) || probe.height != REX_LOAD_U32(pbi + 436u))) {
    REX_STORE_U32(pbi + 432u, probe.width);
    REX_STORE_U32(pbi + 436u, probe.height);
    PPCContext realloc_ctx = ctx;
    realloc_ctx.r3.u64 = pbi;
    realloc_ctx.r1.u32 = ctx.r1.u32 - 0x80u;
    __imp__sub_82605F68(realloc_ctx, base);
  }

  nascar09::video::Vp6Decoder* dec = nullptr;
  {
    std::lock_guard<std::mutex> lock(n09::g_vp6_mutex);
    auto& slot = n09::g_vp6_decoders[pbi];
    if (!slot) {
      slot = std::make_unique<nascar09::video::Vp6Decoder>();
    }
    dec = slot.get();
  }

  nascar09::video::Vp6YuvPlaneDesc desc{};
  desc.width = REX_LOAD_U32(pbi + 432u);
  desc.height = REX_LOAD_U32(pbi + 436u);
  desc.y_stride = REX_LOAD_U32(pbi + 440u);
  desc.uv_stride = REX_LOAD_U32(pbi + 444u);
  desc.u_offset = REX_LOAD_U32(pbi + 508u);
  desc.v_offset = REX_LOAD_U32(pbi + 512u);

  const u32 this_fb = REX_LOAD_U32(pbi + 544u);
  const u32 gold_fb = REX_LOAD_U32(pbi + 548u);
  const u32 last_fb = REX_LOAD_U32(pbi + 552u);
  const u32 post_fb = REX_LOAD_U32(pbi + 556u);

  if (!this_fb || !desc.width || !desc.height) {
    n09::g_vp6_fallbacks.fetch_add(1, std::memory_order_relaxed);
    REX_MUSTTAIL return __imp__sub_82605380(ctx, base);
  }

  nascar09::video::Vp6FrameHeader hdr{};
  const bool native_ok = dec->DecodeFrame(
      src, src_size, REX_RAW_ADDR(this_fb), last_fb ? REX_RAW_ADDR(last_fb) : nullptr,
      gold_fb ? REX_RAW_ADDR(gold_fb) : nullptr, desc, &hdr);
  if (!native_ok) {
    n09::g_vp6_fallbacks.fetch_add(1, std::memory_order_relaxed);
    REX_MUSTTAIL return __imp__sub_82605380(ctx, base);
  }

  // Update pbi state and rotate framebuffers matching guest sub_82605380
  REX_STORE_U8(pbi + 19338u, hdr.frame_type);
  REX_STORE_U32(pbi + 908u, hdr.refresh_golden);

  const u32 next_this = (post_fb != 0u) ? post_fb : last_fb;
  REX_STORE_U32(pbi + 552u, this_fb);
  REX_STORE_U32(pbi + 544u, next_this);
  REX_STORE_U32(pbi + 556u, 0u);
  nascar09::video::ExtendVp6Borders(REX_RAW_ADDR(this_fb), desc);
  if (hdr.frame_type == 0u || hdr.refresh_golden != 0u) {
    REX_STORE_U32(pbi + 556u, gold_fb);
    REX_STORE_U32(pbi + 548u, this_fb);
  }

  const u64 fnum = n09::g_vp6_frames.fetch_add(1, std::memory_order_relaxed) + 1;
  n09::g_vp6_last_w.store(desc.width, std::memory_order_relaxed);
  n09::g_vp6_last_h.store(desc.height, std::memory_order_relaxed);
  if (fnum == 1 || (fnum % 120) == 0) {
    REXLOG_INFO("[VP6] Decoded frame #{} ({}x{} type={} huff={})", fnum, desc.width, desc.height,
                hdr.frame_type, hdr.use_huffman);
  }
  ctx.r3.s64 = 0;
}

// ============================================================================
// CopyYUVToRenderable (sub_82459A10)
// Fast native row-by-row memcpy when renderable->flag48 == 0
// ============================================================================

REX_HOOK_RAW(sub_82459A10) {
  if (!n09::g_native_vp6.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82459A10(ctx, base);
  }
  const u32 rend = ctx.r3.u32;
  if (!rend) {
    REX_MUSTTAIL return __imp__sub_82459A10(ctx, base);
  }
  if (REX_LOAD_U32(rend + 48u) != 0u) {
    __imp__sub_82459A10(ctx, base);
    if (n09::gpu::IsNativeRendererActive()) {
      n09::gpu::MarkGuestTextureDirty(REX_LOAD_U32(rend + 4u));
      n09::gpu::MarkGuestTextureDirty(REX_LOAD_U32(rend + 8u));
      n09::gpu::MarkGuestTextureDirty(REX_LOAD_U32(rend + 12u));
    }
    return;
  }

  const u32 yuv_base = ctx.r6.u32;
  const u32 w = ctx.r7.u32;
  const u32 h = ctx.r8.u32;
  if (!yuv_base || !w || !h) {
    ctx.r3.s64 = 0;
    return;
  }

  u32 dst_y_va = 0, dst_u_va = 0, dst_v_va = 0;
  if (REX_LOAD_U32(rend + 56u) == 1u) {
    const u32 pixels = w * h;
    dst_y_va = REX_LOAD_U32(rend + 4u);
    dst_u_va = dst_y_va + pixels;
    dst_v_va = dst_y_va + ((pixels * 5u) >> 2);
  } else {
    dst_y_va = REX_LOAD_U32(rend + 4u);
    dst_u_va = REX_LOAD_U32(rend + 8u);
    dst_v_va = REX_LOAD_U32(rend + 12u);
  }

  const u32 dst_y_stride = REX_LOAD_U32(rend + 28u);
  const u32 dst_u_stride = REX_LOAD_U32(rend + 32u);
  const u32 dst_v_stride = REX_LOAD_U32(rend + 36u);

  const u32 y_src_stride = w + 96u;
  const u32 uv_src_stride = y_src_stride >> 1;
  const u32 src_y_va = yuv_base + (w + 97u) * 48u;
  const u32 src_u_va = yuv_base + (h + 96u) * y_src_stride + (uv_src_stride + 1u) * 24u;
  const u32 src_v_va =
      yuv_base + (((h + 96u) * y_src_stride * 5u) >> 2) + (uv_src_stride + 1u) * 24u;

  u8* dst_y = REX_RAW_ADDR(dst_y_va);
  const u8* src_y = REX_RAW_ADDR(src_y_va);
  for (u32 y = 0; y < h; ++y) {
    std::memcpy(dst_y, src_y, w);
    dst_y += dst_y_stride;
    src_y += y_src_stride;
  }

  const u32 cw = w >> 1;
  const u32 ch = h >> 1;
  u8* dst_u = REX_RAW_ADDR(dst_u_va);
  const u8* src_u = REX_RAW_ADDR(src_u_va);
  u8* dst_v = REX_RAW_ADDR(dst_v_va);
  const u8* src_v = REX_RAW_ADDR(src_v_va);
  for (u32 y = 0; y < ch; ++y) {
    std::memcpy(dst_u, src_u, cw);
    std::memcpy(dst_v, src_v, cw);
    dst_u += dst_u_stride;
    src_u += uv_src_stride;
    dst_v += dst_v_stride;
    src_v += uv_src_stride;
  }

  if (n09::gpu::IsNativeRendererActive()) {
    n09::gpu::MarkGuestTextureDirty(dst_y_va);
    n09::gpu::MarkGuestTextureDirty(dst_u_va);
    n09::gpu::MarkGuestTextureDirty(dst_v_va);
  }
  n09::g_vp6_copies.fetch_add(1, std::memory_order_relaxed);
  ctx.r3.s64 = 0;
}
