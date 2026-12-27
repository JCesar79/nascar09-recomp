// nascar09 - Phase 2: Native EA RefPack / QFS & zlib Inflate Hooks (8 hooks)

#include "generated/default/nascar09_funcs.h"
#include "io/native_inflate.h"
#include "n09_settings.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <rex/logging/log_category.h>

namespace n09 {

namespace {

struct RwInflateStream {
  std::unique_ptr<nascar09::io::NativeInflater> inflater;
  bool is_apt_const = false;
  bool checked_header = false;
  u32 prev_out_end = 0;
};

struct AptLabelPatch {
  const char* needle;
  size_t needle_len;  // including trailing '\0'
  const char* replacement;
  size_t repl_len;    // excluding trailing '\0'
};

constexpr AptLabelPatch kAptQuitPatches[] = {
    {"Xbox LIVE Marketplace", 22u, "Quit to Desktop", 15u},
    {"XBOX Live Marketplace", 22u, "Quit to Desktop", 15u},
    {"View Available Content", 23u, "Confirm Quit Game", 17u},
};

std::mutex g_inflate_mutex;
std::unordered_map<u32, RwInflateStream> g_rw_inflaters;
std::unordered_map<u32, std::unique_ptr<nascar09::io::NativeInflater>> g_png_inflaters;

std::atomic<u64> g_rw_begins{0};
std::atomic<u64> g_rw_inflates{0};
std::atomic<u64> g_rw_bytes_out{0};
std::atomic<u64> g_png_inits{0};
std::atomic<u64> g_png_inflates{0};
std::atomic<u64> g_refpack_calls{0};
std::atomic<u64> g_refpack_bytes_out{0};
std::atomic<u64> g_apt_quit_patches{0};

void PatchAptQuitStrings(u8* buf, size_t len, u32 guest_base_va) {
  for (const auto& patch : kAptQuitPatches) {
    if (len < patch.needle_len) continue;
    size_t pos = 0;
    while (pos + patch.needle_len <= len) {
      u8* hit = static_cast<u8*>(std::memchr(buf + pos, patch.needle[0], len - pos - patch.needle_len + 1));
      if (!hit) break;
      const size_t offset = static_cast<size_t>(hit - buf);
      if (std::memcmp(hit, patch.needle, patch.needle_len) == 0) {
        std::memset(hit, 0, patch.needle_len);
        std::memcpy(hit, patch.replacement, std::min(patch.repl_len, patch.needle_len - 1u));
        g_apt_quit_patches.fetch_add(1, std::memory_order_relaxed);
        REXLOG_INFO("[APT] Patched Apt constant string '{}' -> '{}' (guest=0x{:08X})",
                    patch.needle, patch.replacement,
                    guest_base_va + static_cast<u32>(offset));
        pos = offset + patch.needle_len;
      } else {
        pos = offset + 1u;
      }
    }
  }
}

}  // namespace

void LogIoStats() {
  REXLOG_INFO(
      "[IO] Stats: native_inflate={} rw_begins={} rw_inflates={} rw_out={} B "
      "png_inits={} png_inflates={} refpack_calls={} refpack_out={} B apt_quit_patches={}",
      g_native_inflate.load(std::memory_order_relaxed) ? 1 : 0,
      g_rw_begins.load(std::memory_order_relaxed),
      g_rw_inflates.load(std::memory_order_relaxed),
      g_rw_bytes_out.load(std::memory_order_relaxed),
      g_png_inits.load(std::memory_order_relaxed),
      g_png_inflates.load(std::memory_order_relaxed),
      g_refpack_calls.load(std::memory_order_relaxed),
      g_refpack_bytes_out.load(std::memory_order_relaxed),
      g_apt_quit_patches.load(std::memory_order_relaxed));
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
    n09::g_rw_inflaters[obj] = n09::RwInflateStream{std::move(inf), false, false, 0u};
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
  bool checked_header = false;
  bool is_apt_const = false;
  u32 prev_out_end = 0;
  {
    std::lock_guard<std::mutex> lock(n09::g_inflate_mutex);
    auto& slot = n09::g_rw_inflaters[obj];
    if (!slot.inflater) {
      slot.inflater = std::make_unique<nascar09::io::NativeInflater>();
      slot.inflater->Init(15);
    }
    inf = slot.inflater.get();
    checked_header = slot.checked_header;
    is_apt_const = slot.is_apt_const;
    prev_out_end = slot.prev_out_end;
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

  if (produced > 0u && n09::g_apt_quit_menu.load(std::memory_order_relaxed)) {
    u8* out_ptr = static_cast<u8*>(REX_RAW_ADDR(next_out));
    if (!checked_header) {
      checked_header = true;
      if (produced >= 16u && std::memcmp(out_ptr, "Apt constant fil", 16u) == 0) {
        is_apt_const = true;
      }
    }
    if (is_apt_const) {
      const u32 scan_start =
          (prev_out_end == next_out && next_out >= 32u) ? (next_out - 32u) : next_out;
      const u32 scan_end = next_out + produced;
      if (scan_end > scan_start) {
        n09::PatchAptQuitStrings(static_cast<u8*>(REX_RAW_ADDR(scan_start)),
                                  static_cast<size_t>(scan_end - scan_start), scan_start);
      }
    }
    prev_out_end = next_out + produced;
    std::lock_guard<std::mutex> lock(n09::g_inflate_mutex);
    auto it = n09::g_rw_inflaters.find(obj);
    if (it != n09::g_rw_inflaters.end()) {
      it->second.checked_header = checked_header;
      it->second.is_apt_const = is_apt_const;
      it->second.prev_out_end = prev_out_end;
    }
  }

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
