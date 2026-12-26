// nascar09 - Phase 2: Verified Leaf CRT / Memory / String / Math & Stability Hooks

#include "generated/default/nascar09_funcs.h"
#include "n09_settings.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <mutex>

#include <rex/logging/log_category.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
std::recursive_mutex g_res_table_mutex;
std::recursive_mutex g_tod_mutex;

inline bool UseNativeCrtMath() noexcept {
  return n09::g_native_crt_math.load(std::memory_order_relaxed);
}

inline void MaybeDemoteOnLoadThread() noexcept {
  if (!n09::g_native_threading.load(std::memory_order_relaxed)) {
    return;
  }
  thread_local bool checked = false;
  if (checked) [[likely]] {
    return;
  }
  checked = true;
  PWSTR desc = nullptr;
  if (SUCCEEDED(GetThreadDescription(GetCurrentThread(), &desc)) && desc != nullptr) {
    if (std::wcsncmp(desc, L"OnLoad", 6) == 0) {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    }
    LocalFree(desc);
  }
}
}  // namespace

// ============================================================================
// Verified NASCAR 09 Leaf CRT / Memory / String Hooks (9 hooks)
// ============================================================================

REX_HOOK_RAW(sub_828D6AD0) {  // memset(dst, val, n)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D6AD0(ctx, base);
  }
  if (ctx.r3.u32 && ctx.r5.u32) {
    std::memset(REX_RAW_ADDR(ctx.r3.u32), static_cast<int>(ctx.r4.u32 & 0xFFu), ctx.r5.u32);
  }
}

REX_HOOK_RAW(sub_828D6D30) {  // memcpy(dst, src, n)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D6D30(ctx, base);
  }
  if (ctx.r3.u32 && ctx.r4.u32 && ctx.r5.u32) {
    std::memcpy(REX_RAW_ADDR(ctx.r3.u32), REX_RAW_ADDR(ctx.r4.u32), ctx.r5.u32);
  }
}

REX_HOOK_RAW(sub_828D71B8) {  // XMemCpy(dst, src, n)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D71B8(ctx, base);
  }
  if (ctx.r3.u32 && ctx.r4.u32 && ctx.r5.u32) {
    std::memcpy(REX_RAW_ADDR(ctx.r3.u32), REX_RAW_ADDR(ctx.r4.u32), ctx.r5.u32);
  }
}

REX_HOOK_RAW(sub_82442D30) {  // rw::core::MemCopy(dst, src, n)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_82442D30(ctx, base);
  }
  if (ctx.r3.u32 && ctx.r4.u32 && ctx.r5.u32) {
    std::memcpy(REX_RAW_ADDR(ctx.r3.u32), REX_RAW_ADDR(ctx.r4.u32), ctx.r5.u32);
  }
}

REX_HOOK_RAW(sub_828D79A0) {  // memmove(dst, src, n)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D79A0(ctx, base);
  }
  if (ctx.r3.u32 && ctx.r4.u32 && ctx.r5.u32) {
    std::memmove(REX_RAW_ADDR(ctx.r3.u32), REX_RAW_ADDR(ctx.r4.u32), ctx.r5.u32);
  }
}

REX_HOOK_RAW(sub_828D6A90) {  // memchr(s, c, n)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D6A90(ctx, base);
  }
  if (!ctx.r3.u32 || !ctx.r5.u32) {
    ctx.r3.u64 = 0;
    return;
  }
  const u8* start = REX_RAW_ADDR(ctx.r3.u32);
  const void* r = std::memchr(start, static_cast<int>(ctx.r4.u32 & 0xFFu), ctx.r5.u32);
  ctx.r3.u64 =
      r ? (ctx.r3.u32 + static_cast<u32>(reinterpret_cast<const u8*>(r) - start)) : 0;
}

REX_HOOK_RAW(sub_828D6B70) {  // strncpy(dst, src, n)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D6B70(ctx, base);
  }
  if (ctx.r3.u32 && ctx.r4.u32 && ctx.r5.u32) {
    std::strncpy(reinterpret_cast<char*>(REX_RAW_ADDR(ctx.r3.u32)),
                 reinterpret_cast<const char*>(REX_RAW_ADDR(ctx.r4.u32)), ctx.r5.u32);
  }
}

REX_HOOK_RAW(sub_828D6938) {  // strstr(hay, needle)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D6938(ctx, base);
  }
  if (!ctx.r3.u32 || !ctx.r4.u32) {
    ctx.r3.u64 = 0;
    return;
  }
  const u8* start = REX_RAW_ADDR(ctx.r3.u32);
  const char* r = std::strstr(reinterpret_cast<const char*>(start),
                              reinterpret_cast<const char*>(REX_RAW_ADDR(ctx.r4.u32)));
  ctx.r3.u64 =
      r ? (ctx.r3.u32 + static_cast<u32>(reinterpret_cast<const u8*>(r) - start)) : 0;
}

REX_HOOK_RAW(sub_828D84D0) {  // _stricmp(a, b)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D84D0(ctx, base);
  }
  if (!ctx.r3.u32 || !ctx.r4.u32) {
    ctx.r3.s64 = 0;
    return;
  }
  ctx.r3.s64 = _stricmp(reinterpret_cast<const char*>(REX_RAW_ADDR(ctx.r3.u32)),
                        reinterpret_cast<const char*>(REX_RAW_ADDR(ctx.r4.u32)));
}

REX_HOOK_RAW(sub_828D8A90) {  // strchr(s, c)
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D8A90(ctx, base);
  }
  if (!ctx.r3.u32) {
    ctx.r3.u64 = 0;
    return;
  }
  const u8* start = REX_RAW_ADDR(ctx.r3.u32);
  const char* r = std::strchr(reinterpret_cast<const char*>(start),
                              static_cast<int>(ctx.r4.u32 & 0xFFu));
  ctx.r3.u64 =
      r ? (ctx.r3.u32 + static_cast<u32>(reinterpret_cast<const u8*>(r) - start)) : 0;
}

// ============================================================================
// Verified NASCAR 09 Leaf CRT Math Hooks (14 hooks)
// ============================================================================

REX_HOOK_RAW(sub_828D7F98) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D7F98(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::atan2(ctx.f1.f64, ctx.f2.f64);
}

REX_HOOK_RAW(sub_828D80C8) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D80C8(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::sin(ctx.f1.f64);
}

REX_HOOK_RAW(sub_828D6438) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D6438(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::pow(ctx.f1.f64, ctx.f2.f64);
}

REX_HOOK_RAW(sub_828D8198) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D8198(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::cos(ctx.f1.f64);
}

REX_HOOK_RAW(sub_828D6200) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D6200(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::floor(ctx.f1.f64);
}

REX_HOOK_RAW(sub_828D9080) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D9080(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::log(ctx.f1.f64);
}

REX_HOOK_RAW(sub_828D61C0) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D61C0(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::ceil(ctx.f1.f64);
}

REX_HOOK_RAW(sub_828D9650) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D9650(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = static_cast<double>(ctx.r3.u64);
}

REX_HOOK_RAW(sub_828D8270) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D8270(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::fmod(ctx.f1.f64, ctx.f2.f64);
}

REX_HOOK_RAW(sub_828D7DE0) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D7DE0(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::asin(ctx.f1.f64);
}

REX_HOOK_RAW(sub_828D7EA8) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D7EA8(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::acos(ctx.f1.f64);
}

REX_HOOK_RAW(sub_828D83F8) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D83F8(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::tan(ctx.f1.f64);
}

REX_HOOK_RAW(sub_828D7EB0) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D7EB0(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::atan(ctx.f1.f64);
}

REX_HOOK_RAW(sub_828D9200) {
  if (!UseNativeCrtMath()) [[unlikely]] {
    REX_MUSTTAIL return __imp__sub_828D9200(ctx, base);
  }
  REX_SET_FLUSH_MODE(false);
  ctx.f1.f64 = std::log10(ctx.f1.f64);
}

// ============================================================================
// Resource Table Mutex + Null Guard (prevents OnLoad race crash) (2 hooks)
// ============================================================================

REX_HOOK_RAW(sub_82568FA8) {
  MaybeDemoteOnLoadThread();
  std::lock_guard<std::recursive_mutex> lock(g_res_table_mutex);
  __imp__sub_82568FA8(ctx, base);
}

REX_HOOK_RAW(sub_82564D78) {
  std::lock_guard<std::recursive_mutex> lock(g_res_table_mutex);
  const u32 list_addr = ctx.r3.u32;
  const u32 target_addr = ctx.r4.u32;
  if (!list_addr || !target_addr) {
    ctx.r3.u64 = 0;
    return;
  }
  const i32 count = static_cast<i32>(REX_LOAD_U32(list_addr + 160u));
  if (count <= 0) {
    ctx.r3.u64 = 0;
    return;
  }
  const u32 entries_addr = REX_LOAD_U32(list_addr + 152u);
  if (!entries_addr) {
    ctx.r3.u64 = 0;
    return;
  }
  const char* target_str = reinterpret_cast<const char*>(REX_RAW_ADDR(target_addr));
  for (i32 i = 0; i < count; ++i) {
    const u32 entry = REX_LOAD_U32(entries_addr + static_cast<u32>(i) * 4u);
    if (!entry) continue;
    // Skip entries that are currently being torn down or already released.
    if (REX_LOAD_U32(entry + 0u) == 0u || static_cast<i32>(REX_LOAD_U32(entry + 8u)) <= 0) {
      continue;
    }
    const u32 ename = REX_LOAD_U32(entry + 4u);
    if (!ename) continue;
    if (std::strcmp(reinterpret_cast<const char*>(REX_RAW_ADDR(ename)), target_str) == 0) {
      ctx.r3.u64 = entry;
      return;
    }
  }
  ctx.r3.u64 = 0;
}

REX_HOOK_RAW(sub_8256B0B8) {
  // Serialize ResourceTable destruction against sub_82568FA8 / sub_82564D78 lookups on OnLoad.
  std::lock_guard<std::recursive_mutex> lock(g_res_table_mutex);
  __imp__sub_8256B0B8(ctx, base);
}

// ============================================================================
// Chunk Loader Null-Vtable Guard (prevents OnLoad crash returning to main menu)
// Mirrors sub_82588068 (nascar09_recomp.143.cpp) and guards against zombie
// sub-resource pointers whose vtable was zeroed during concurrent teardown.
// ============================================================================

REX_HOOK_RAW(sub_82588068) {
  const u32 self = ctx.r3.u32;
  const u32 stream = ctx.r4.u32;
  if (!self || !stream || static_cast<i32>(REX_LOAD_U32(stream + 4u)) > 0) {
    ctx.r3.s64 = 0;
    return;
  }

  const u32 saved_r1 = ctx.r1.u32;
  const u64 saved_lr = ctx.lr;
  const u64 saved_r27 = ctx.r27.u64;
  const u64 saved_r28 = ctx.r28.u64;
  const u64 saved_r29 = ctx.r29.u64;
  const u64 saved_r30 = ctx.r30.u64;
  const u64 saved_r31 = ctx.r31.u64;

  const u32 frame_r1 = saved_r1 - 128u;
  REX_STACK_STORE_U32(frame_r1, saved_r1);
  ctx.r1.u32 = frame_r1;

  // Call stream->vtable[40](stream, &count)
  REX_STACK_STORE_U32(frame_r1 + 80u, 0u);
  const u32 stream_vtbl = REX_LOAD_U32(stream + 0u);
  const u32 read_i32_fn = stream_vtbl ? REX_LOAD_U32(stream_vtbl + 40u) : 0u;
  if (!read_i32_fn) {
    ctx.r1.u32 = saved_r1;
    ctx.lr = saved_lr;
    ctx.r27.u64 = saved_r27;
    ctx.r28.u64 = saved_r28;
    ctx.r29.u64 = saved_r29;
    ctx.r30.u64 = saved_r30;
    ctx.r31.u64 = saved_r31;
    ctx.r3.s64 = 0;
    return;
  }
  ctx.r3.u64 = stream;
  ctx.r4.u64 = frame_r1 + 80u;
  ctx.ctr.u64 = read_i32_fn;
  REX_CALL_INDIRECT_FUNC(read_i32_fn);

  const u32 list = self + 120u;
  i32 count = static_cast<i32>(REX_STACK_LOAD_U32(frame_r1 + 80u));
  const i32 cap = static_cast<i32>(REX_LOAD_U32(list + 12u));
  if (count > cap) {
    const i32 cur_len = static_cast<i32>(REX_LOAD_U32(list + 8u));
    ctx.r3.u64 = list;
    ctx.r4.u64 = static_cast<u32>(count - cur_len);
    ctx.r5.s64 = 1;
    sub_825840B8(ctx, base);
    count = static_cast<i32>(REX_STACK_LOAD_U32(frame_r1 + 80u));
  }

  for (i32 i = 0; i < count; ++i) {
    const u32 self_vtbl = REX_LOAD_U32(self + 0u);
    const u32 factory_fn = self_vtbl ? REX_LOAD_U32(self_vtbl + 92u) : 0u;
    if (!factory_fn) {
      break;
    }
    ctx.r3.u64 = self;
    ctx.r4.u64 = stream;
    ctx.ctr.u64 = factory_fn;
    REX_CALL_INDIRECT_FUNC(factory_fn);

    u32 obj = ctx.r3.u32;
    if (obj != 0u) {
      const u32 obj_vtbl = REX_LOAD_U32(obj + 0u);
      if (obj_vtbl == 0u) {
        static std::atomic<u32> s_warn_count{0};
        if (s_warn_count.fetch_add(1, std::memory_order_relaxed) < 16u) {
          REXLOG_WARN("[N09] sub_82588068 skipped zombie resource obj=0x{:08X} with null vtable",
                      obj);
        }
        obj = 0u;
      } else {
        const u32 addref_fn = REX_LOAD_U32(obj_vtbl + 12u);
        if (addref_fn) {
          ctx.r3.u64 = obj;
          ctx.ctr.u64 = addref_fn;
          REX_CALL_INDIRECT_FUNC(addref_fn);
        }
      }
    }

    REX_STACK_STORE_U32(frame_r1 + 84u, obj);
    ctx.r3.u64 = list;
    ctx.r4.u64 = frame_r1 + 84u;
    sub_825876C8(ctx, base);

    if (obj != 0u) {
      const u32 obj_vtbl = REX_LOAD_U32(obj + 0u);
      const u32 release_fn = obj_vtbl ? REX_LOAD_U32(obj_vtbl + 16u) : 0u;
      if (release_fn) {
        ctx.r3.u64 = obj;
        ctx.ctr.u64 = release_fn;
        REX_CALL_INDIRECT_FUNC(release_fn);
      }
    }
    count = static_cast<i32>(REX_STACK_LOAD_U32(frame_r1 + 80u));
  }

  ctx.r1.u32 = saved_r1;
  ctx.lr = saved_lr;
  ctx.r27.u64 = saved_r27;
  ctx.r28.u64 = saved_r28;
  ctx.r29.u64 = saved_r29;
  ctx.r30.u64 = saved_r30;
  ctx.r31.u64 = saved_r31;
  ctx.r3.s64 = 1;
}

// ============================================================================
// Time-of-Day / Lighting Cache Mutex + Bounds Guard
// (prevents OnLoad race crash) (4 hooks)
// ============================================================================

REX_HOOK_RAW(sub_825ECD48) {
  // Always acquires g_tod_mutex strictly inside sub_825ECF30's guest mutex.
  std::lock_guard<std::recursive_mutex> lock(g_tod_mutex);
  __imp__sub_825ECD48(ctx, base);
}

REX_HOOK_RAW(sub_825ED4D0) {
  std::lock_guard<std::recursive_mutex> lock(g_tod_mutex);
  const u32 obj = ctx.r3.u32;
  __imp__sub_825ED4D0(ctx, base);
  if (obj != 0) {
    REX_STORE_U32(obj + 64u, 0xFFFFFFFFu);
    REX_STORE_U32(obj + 68u, 0xFFFFFFFFu);
    REX_STORE_U32(obj + 92u, 0u);
    REX_STORE_U32(obj + 104u, 0u);
  }
}

REX_HOOK_RAW(sub_825ED140) {
  std::lock_guard<std::recursive_mutex> lock(g_tod_mutex);
  const u32 obj = ctx.r3.u32;
  if (!obj || !REX_LOAD_U32(obj + 104u)) {
    if (ctx.r5.u32) REX_STORE_U32(ctx.r5.u32, 0u);
    if (ctx.r6.u32) REX_STORE_U32(ctx.r6.u32, 0u);
    if (ctx.r7.u32) REX_STORE_U32(ctx.r7.u32, 0u);
    return;
  }
  __imp__sub_825ED140(ctx, base);
}

REX_HOOK_RAW(sub_825ED720) {
  std::lock_guard<std::recursive_mutex> lock(g_tod_mutex);
  const u32 slot = ctx.r3.u32;
  const u32 idx = ctx.r4.u32;
  if (!slot) {
    ctx.r3.u64 = 0;
    return;
  }
  const u32 table = REX_LOAD_U32(slot + 8u);
  const u32 count = REX_LOAD_U32(slot + 24u);
  if (!table || idx >= count) {
    ctx.r3.u64 = 0;
    return;
  }
  const u32 off = REX_LOAD_U32(table + (idx << 2));
  if (off == 0xFFFFFFFFu) {
    ctx.r3.u64 = 0;
    return;
  }
  ctx.r3.u64 = static_cast<u32>(table + off);
}

// ============================================================================
// Skip dead `pmodel_error.txt` open/delete storm on read-only game (2 hooks)
// ============================================================================

REX_HOOK_RAW(sub_825F8690) {}

REX_HOOK_RAW(sub_828D8E78) {
  const u32 path_va = ctx.r3.u32;
  if (path_va == 0x82089964u ||
      (path_va != 0 &&
       std::strcmp(reinterpret_cast<const char*>(REX_RAW_ADDR(path_va)), "pmodel_error.txt") ==
           0)) {
    ctx.r3.s64 = -1;
    return;
  }
  REX_MUSTTAIL return __imp__sub_828D8E78(ctx, base);
}
