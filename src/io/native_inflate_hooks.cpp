// nascar09 - Phase 2: Native EA RefPack / QFS & zlib Inflate Hooks (8 hooks)

#include "generated/default/nascar09_funcs.h"
#include "io/native_inflate.h"
#include "n09_settings.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <rex/logging/log_category.h>

namespace n09 {

namespace {

std::mutex g_inflate_mutex;
std::unordered_map<u32, std::unique_ptr<nascar09::io::NativeInflater>> g_rw_inflaters;
std::unordered_map<u32, std::unique_ptr<nascar09::io::NativeInflater>> g_png_inflaters;

std::atomic<u64> g_rw_begins{0};
std::atomic<u64> g_rw_inflates{0};
std::atomic<u64> g_rw_bytes_out{0};
std::atomic<u64> g_png_inits{0};
std::atomic<u64> g_png_inflates{0};
std::atomic<u64> g_refpack_calls{0};
std::atomic<u64> g_refpack_bytes_out{0};

}  // namespace

void LogIoStats() {
  REXLOG_INFO(
      "[IO] Stats: native_inflate={} rw_begins={} rw_inflates={} rw_out={} B "
      "png_inits={} png_inflates={} refpack_calls={} refpack_out={} B",
      g_native_inflate.load(std::memory_order_relaxed) ? 1 : 0,
      g_rw_begins.load(std::memory_order_relaxed),
      g_rw_inflates.load(std::memory_order_relaxed),
      g_rw_bytes_out.load(std::memory_order_relaxed),
      g_png_inits.load(std::memory_order_relaxed),
      g_png_inflates.load(std::memory_order_relaxed),
      g_refpack_calls.load(std::memory_order_relaxed),
      g_refpack_bytes_out.load(std::memory_order_relaxed));
}

}  // namespace n09

// ============================================================================
// rw::core::codec::ZlibInflate::{Begin, End, Inflate}
// Layout: +12 u8 init, +20 u32 avail_in, +24 u32 avail_out,
//         +32 u64 total_out, +40 u32 next_in, +44 u32 next_out, +48 u32 z_stream*
// ============================================================================

REX_HOOK_RAW(sub_8244A058) {
  if (!n09::g_native_inflate.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8244A058(ctx, base);
  }
  const u32 obj = ctx.r3.u32;
  if (!obj || REX_LOAD_U8(obj + 12u) != 0u) {
    return;
  }
  REX_STORE_U32(obj + 20u, 0u);
  REX_STORE_U32(obj + 24u, 0u);
  REX_STORE_U64(obj + 32u, 0ull);
  REX_STORE_U32(obj + 40u, 0u);
  REX_STORE_U32(obj + 44u, 0u);

  auto inf = std::make_unique<nascar09::io::NativeInflater>();
  inf->Init(15);
  {
    std::lock_guard<std::mutex> lock(n09::g_inflate_mutex);
    n09::g_rw_inflaters[obj] = std::move(inf);
  }
  REX_STORE_U32(obj + 48u, obj);
  REX_STORE_U8(obj + 12u, 1u);
  n09::g_rw_begins.fetch_add(1, std::memory_order_relaxed);
}

REX_HOOK_RAW(sub_8244A120) {
  if (!n09::g_native_inflate.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8244A120(ctx, base);
  }
  const u32 obj = ctx.r3.u32;
  if (!obj || REX_LOAD_U8(obj + 12u) == 0u) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(n09::g_inflate_mutex);
    n09::g_rw_inflaters.erase(obj);
  }
  REX_STORE_U32(obj + 48u, 0u);
  REX_STORE_U8(obj + 12u, 0u);
}

REX_HOOK_RAW(sub_8244A188) {
  if (!n09::g_native_inflate.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_8244A188(ctx, base);
  }
  const u32 obj = ctx.r3.u32;
  const u32 mode = ctx.r4.u32;
  if (!obj) {
    ctx.r3.u64 = 2u;
    return;
  }

  nascar09::io::NativeInflater* inf = nullptr;
  {
    std::lock_guard<std::mutex> lock(n09::g_inflate_mutex);
    auto& slot = n09::g_rw_inflaters[obj];
    if (!slot) {
      slot = std::make_unique<nascar09::io::NativeInflater>();
      slot->Init(15);
    }
    inf = slot.get();
  }

  const u32 next_in = REX_LOAD_U32(obj + 40u);
  const u32 avail_in = REX_LOAD_U32(obj + 20u);
  const u32 next_out = REX_LOAD_U32(obj + 44u);
  const u32 avail_out = REX_LOAD_U32(obj + 24u);

  int flush = nascar09::io::kZNoFlush;
  if (mode == 1u) {
    flush = nascar09::io::kZSyncFlush;
  } else if (mode == 2u) {
    flush = nascar09::io::kZFinish;
  }

  u32 consumed = 0;
  u32 produced = 0;
  const int ret = inf->Inflate(REX_RAW_ADDR(next_in), avail_in, REX_RAW_ADDR(next_out), avail_out,
                               flush, &consumed, &produced);

  REX_STORE_U32(obj + 40u, next_in + consumed);
  REX_STORE_U32(obj + 20u, avail_in - consumed);
  REX_STORE_U32(obj + 44u, next_out + produced);
  REX_STORE_U32(obj + 24u, avail_out - produced);
  REX_STORE_U64(obj + 32u, static_cast<u64>(inf->total_out()));

  n09::g_rw_inflates.fetch_add(1, std::memory_order_relaxed);
  n09::g_rw_bytes_out.fetch_add(produced, std::memory_order_relaxed);

  // Match exact guest cmplwi cr6, r10, 1 mapping
  const u32 ur = static_cast<u32>(ret);
  ctx.r3.u64 = (ur == 0u) ? 0u : (ur == 1u ? 1u : 2u);
}

// ============================================================================
// libpng zlib 1.1.4 (56-byte BE z_stream)
// +0 next_in, +4 avail_in, +8 total_in, +12 next_out, +16 avail_out,
// +20 total_out, +24 msg, +28 state, +48 adler
// ============================================================================

REX_HOOK_RAW(sub_828B6760) {  // inflateInit2_(strm, windowBits, version, stream_size)
  if (!n09::g_native_inflate.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828B6760(ctx, base);
  }
  const u32 strm = ctx.r3.u32;
  const int wbits = ctx.r4.s32;
  const u32 ver_ptr = ctx.r5.u32;
  const u32 strm_sz = ctx.r6.u32;
  if (!ver_ptr || REX_LOAD_U8(ver_ptr) != '1' || strm_sz != 56u) {
    ctx.r3.s64 = nascar09::io::kZVersionError;
    return;
  }
  if (!strm) {
    ctx.r3.s64 = nascar09::io::kZStreamError;
    return;
  }
  auto inf = std::make_unique<nascar09::io::NativeInflater>();
  const int ret = inf->Init(wbits);
  if (ret != nascar09::io::kZOk) {
    ctx.r3.s64 = ret;
    return;
  }
  {
    std::lock_guard<std::mutex> lock(n09::g_inflate_mutex);
    n09::g_png_inflaters[strm] = std::move(inf);
  }
  REX_STORE_U32(strm + 8u, 0u);
  REX_STORE_U32(strm + 20u, 0u);
  REX_STORE_U32(strm + 24u, 0u);
  REX_STORE_U32(strm + 28u, 0x5A4C4942u);  // 'ZLIB' sentinel
  REX_STORE_U32(strm + 48u, 1u);
  n09::g_png_inits.fetch_add(1, std::memory_order_relaxed);
  ctx.r3.s64 = nascar09::io::kZOk;
}

REX_HOOK_RAW(sub_828B6660) {  // inflateReset(strm)
  if (!n09::g_native_inflate.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828B6660(ctx, base);
  }
  const u32 strm = ctx.r3.u32;
  if (!strm) {
    ctx.r3.s64 = nascar09::io::kZStreamError;
    return;
  }
  int ret = nascar09::io::kZStreamError;
  {
    std::lock_guard<std::mutex> lock(n09::g_inflate_mutex);
    auto it = n09::g_png_inflaters.find(strm);
    if (it != n09::g_png_inflaters.end() && it->second) {
      ret = it->second->Reset();
    }
  }
  if (ret == nascar09::io::kZOk) {
    REX_STORE_U32(strm + 8u, 0u);
    REX_STORE_U32(strm + 20u, 0u);
    REX_STORE_U32(strm + 24u, 0u);
    REX_STORE_U32(strm + 48u, 1u);
  }
  ctx.r3.s64 = ret;
}

REX_HOOK_RAW(sub_828B66D8) {  // inflateEnd(strm)
  if (!n09::g_native_inflate.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828B66D8(ctx, base);
  }
  const u32 strm = ctx.r3.u32;
  if (!strm) {
    ctx.r3.s64 = nascar09::io::kZStreamError;
    return;
  }
  {
    std::lock_guard<std::mutex> lock(n09::g_inflate_mutex);
    n09::g_png_inflaters.erase(strm);
  }
  REX_STORE_U32(strm + 28u, 0u);
  ctx.r3.s64 = nascar09::io::kZOk;
}

REX_HOOK_RAW(sub_828B68D0) {  // inflate(strm, flush)
  if (!n09::g_native_inflate.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828B68D0(ctx, base);
  }
  const u32 strm = ctx.r3.u32;
  const int flush = ctx.r4.s32;
  if (!strm) {
    ctx.r3.s64 = nascar09::io::kZStreamError;
    return;
  }
  nascar09::io::NativeInflater* inf = nullptr;
  {
    std::lock_guard<std::mutex> lock(n09::g_inflate_mutex);
    auto it = n09::g_png_inflaters.find(strm);
    if (it != n09::g_png_inflaters.end()) {
      inf = it->second.get();
    }
  }
  if (!inf) {
    ctx.r3.s64 = nascar09::io::kZStreamError;
    return;
  }

  const u32 next_in = REX_LOAD_U32(strm + 0u);
  const u32 avail_in = REX_LOAD_U32(strm + 4u);
  const u32 next_out = REX_LOAD_U32(strm + 12u);
  const u32 avail_out = REX_LOAD_U32(strm + 16u);

  u32 consumed = 0;
  u32 produced = 0;
  const int ret = inf->Inflate(REX_RAW_ADDR(next_in), avail_in, REX_RAW_ADDR(next_out), avail_out,
                               flush, &consumed, &produced);

  REX_STORE_U32(strm + 0u, next_in + consumed);
  REX_STORE_U32(strm + 4u, avail_in - consumed);
  REX_STORE_U32(strm + 8u, inf->total_in());
  REX_STORE_U32(strm + 12u, next_out + produced);
  REX_STORE_U32(strm + 16u, avail_out - produced);
  REX_STORE_U32(strm + 20u, inf->total_out());
  REX_STORE_U32(strm + 48u, inf->adler());

  n09::g_png_inflates.fetch_add(1, std::memory_order_relaxed);
  ctx.r3.s64 = ret;
}

// ============================================================================
// EA RefPack / QFS one-shot decompressor (sub_82449D48)
// ============================================================================

REX_HOOK_RAW(sub_82449D48) {
  if (!n09::g_native_inflate.load(std::memory_order_relaxed)) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82449D48(ctx, base);
  }
  if (!ctx.r5.u32) {
    ctx.r3.u64 = 0u;
    return;
  }
  const u32 out_sz =
      nascar09::io::NativeRefpackDecompress(REX_RAW_ADDR(ctx.r4.u32), REX_RAW_ADDR(ctx.r5.u32));
  n09::g_refpack_calls.fetch_add(1, std::memory_order_relaxed);
  n09::g_refpack_bytes_out.fetch_add(out_sz, std::memory_order_relaxed);
  ctx.r3.u64 = out_sz;
}
