// nascar09 - Phase 5B-2A: Verified NASCAR 09 XDK D3D9 Hooks (26 hooks)
// Note: sub_827C5D30 (WaitOnGpu) is hooked in src/threading/threading_hooks.cpp.

#include "gpu/native/d3d9_hooks.h"
#include "gpu/native/native_driver.h"
#include "gpu/native/native_renderer.h"
#include "generated/default/nascar09_funcs.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <span>
#include <unordered_set>

#include <rex/logging/log_category.h>
#include <rex/xenos/shader_cache.h>

namespace {

std::atomic<bool> g_saw_native{false};
std::atomic<rex::u64> g_cnt_create_device{0};
std::atomic<rex::u64> g_cnt_c40a8{0};
std::atomic<rex::u64> g_cnt_c41c8{0};
std::atomic<rex::u64> g_cnt_create_vs{0};
std::atomic<rex::u64> g_cnt_create_ps{0};
std::atomic<rex::u64> g_cnt_swap{0};
std::atomic<rex::u64> g_cnt_clearf{0};
std::atomic<rex::u64> g_cnt_begin_tiling{0};
std::atomic<rex::u64> g_cnt_end_tiling{0};
std::atomic<rex::u64> g_cnt_drawv{0};
std::atomic<rex::u64> g_cnt_drawidx{0};
std::atomic<rex::u64> g_cnt_beginv{0};
std::atomic<rex::u64> g_cnt_endv{0};
std::atomic<rex::u64> g_cnt_drawup{0};
std::atomic<rex::u64> g_cnt_resolve{0};
std::atomic<rex::u64> g_cnt_begincb{0};
std::atomic<rex::u64> g_cnt_runcb{0};
std::atomic<rex::u64> g_cnt_setrt{0};
std::atomic<rex::u64> g_cnt_setds{0};
std::atomic<rex::u64> g_cnt_setss{0};
std::atomic<rex::u64> g_cnt_createvdecl{0};
std::atomic<rex::u64> g_cnt_begin_constf4{0};
std::atomic<rex::u64> g_cnt_load_constf4{0};
std::atomic<rex::u64> g_cnt_ring_space{0};
std::atomic<rex::u64> g_cnt_block_epoch{0};
std::atomic<rex::u64> g_cnt_block_fence{0};

std::atomic<rex::u64> g_shader_cache_hits{0};
std::atomic<rex::u64> g_shader_cache_misses{0};
std::mutex g_miss_mutex;
std::unordered_set<rex::u64> g_logged_misses;

thread_local bool g_in_draw_up = false;
struct PendingBeginVerts {
  bool active = false;
  rex::u32 dev_va = 0;
  rex::u32 prim_type = 0;
  rex::u32 vertex_count = 0;
  rex::u32 stride = 0;
  rex::u32 data_va = 0;
};
thread_local PendingBeginVerts g_pending_bv{};

inline bool IsValidGuestPtr(rex::u32 va) noexcept {
  return va >= 0x10000u;
}

inline float LoadBEF32Safe(rex::u8* base, rex::u32 va) noexcept {
  const rex::u32 bits = REX_LOAD_U32(va);
  float f = 0.0f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}

void DumpMissedShader(rex::u64 hash, rex::u32 ptr, rex::u32 total, rex::u8* base) {
  char path[260]{};
  std::snprintf(path, sizeof(path),
                R"(H:\recomp\n09_rexglue\extracted_shaders\bins\missed_%016llX.bin)",
                static_cast<unsigned long long>(hash));
  FILE* fp = std::fopen(path, "wb");
  if (fp) {
    std::fwrite(base + ptr, 1, total, fp);
    std::fclose(fp);
    REXLOG_INFO("[NATIVE-D3D9] Dumped missed shader ({} B) -> {}", total, path);
  }
}

rex::u64 ProbeShaderContainer(const char* label, rex::u32 ptr, rex::u8* base) {
  if (!IsValidGuestPtr(ptr)) {
    return 0;
  }
  const rex::u32 flags = REX_LOAD_U32(ptr + 0x00u);
  if ((flags & 0xFFFFFF00u) != 0x102A1100u) {
    return 0;
  }
  const rex::u32 vsize = REX_LOAD_U32(ptr + 0x04u);
  const rex::u32 psize = REX_LOAD_U32(ptr + 0x08u);
  const rex::u32 total = vsize + psize;
  if (total == 0u || total > 0x100000u) {
    return 0;
  }

  auto hash_res = rex::xenos::GetShaderHash(std::span<const rex::u8>(base + ptr, total));
  if (!hash_res) {
    REXLOG_WARN("[NATIVE-D3D9] {} GetShaderHash failed at 0x{:08X} ({} B): {}", label, ptr, total,
                hash_res.error().GetDescription());
    return 0;
  }
  const rex::u64 hash = *hash_res;

#ifdef N09_HAS_SHADER_CACHE
  const rex::xenos::ShaderCacheEntry* entry = REX_SHADER_CACHE().FindEntry(hash);
  if (entry) {
    const rex::u64 hits = g_shader_cache_hits.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hits <= 8 || (hits % 64) == 0) {
      REXLOG_INFO("[NATIVE-D3D9] {} shader HIT #{}: hash=0x{:016X} ({}, dxil={}B spirv={}B)",
                  label, hits, hash, (flags & 1u) ? "PS" : "VS", entry->dxil_size,
                  entry->spirv_size);
    }
  } else {
    g_shader_cache_misses.fetch_add(1, std::memory_order_relaxed);
    bool first = false;
    {
      std::lock_guard lock(g_miss_mutex);
      first = g_logged_misses.insert(hash).second;
    }
    if (first) {
      REXLOG_WARN("[NATIVE-D3D9] {} shader MISS: hash=0x{:016X} ({}, {} B)", label, hash,
                  (flags & 1u) ? "PS" : "VS", total);
      DumpMissedShader(hash, ptr, total, base);
    }
  }
#endif
  return hash;
}

}  // namespace

#define N09_D3D9_COUNT_HOOK(func, counter)                                     \
  REX_HOOK_RAW(func) {                                                         \
    if (!n09::gpu::IsNativeRendererActive()) [[likely]] {                      \
      REX_MUSTTAIL return __imp__##func(ctx, base);                            \
    }                                                                          \
    g_saw_native.store(true, std::memory_order_relaxed);                       \
    counter.fetch_add(1, std::memory_order_relaxed);                           \
    __imp__##func(ctx, base);                                                  \
  }

N09_D3D9_COUNT_HOOK(sub_827C6048, g_cnt_create_device)  // Direct3D_CreateDevice
N09_D3D9_COUNT_HOOK(sub_827C9160, g_cnt_setrt)          // SetRenderTarget
N09_D3D9_COUNT_HOOK(sub_827C94C8, g_cnt_setds)          // SetDepthStencilSurface
N09_D3D9_COUNT_HOOK(sub_827CF2E0, g_cnt_createvdecl)    // CreateVertexDeclaration

// BeginTiling(dev, flags, count, pTileRects, pClearColor, f1=ClearZ, r9=ClearStencil)
REX_HOOK_RAW(sub_827D6B90) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D6B90(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_begin_tiling.fetch_add(1, std::memory_order_relaxed);
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    ren->OnBeginTiling(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, base);
  }
  __imp__sub_827D6B90(ctx, base);
}

// EndTiling(dev, ResolveFlags, pResolveRects, pDestTexture, pClearColor, f1=ClearZ, r9=ClearStencil, r10=pParams)
REX_HOOK_RAW(sub_827D7028) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D7028(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_end_tiling.fetch_add(1, std::memory_order_relaxed);
  auto* ren = n09::gpu::GetActiveNativeRenderer();
  if (ren) {
    ren->OnEndTilingBegin(ctx.r3.u32, ctx.r4.u32, ctx.r6.u32, ctx.r7.u32,
                          static_cast<float>(ctx.f1.f64), ctx.r9.u32, base);
  }
  __imp__sub_827D7028(ctx, base);
  if (ren) {
    ren->OnEndTilingEnd();
  }
}

// BeginCommandBuffer(dev, cmdBuf)
REX_HOOK_RAW(sub_827D3F38) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D3F38(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_begincb.fetch_add(1, std::memory_order_relaxed);
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    ren->OnBeginCommandBuffer(ctx.r3.u32, ctx.r4.u32);
  }
  __imp__sub_827D3F38(ctx, base);
}

// RunCommandBuffer(dev, cmdBuf, flags)
REX_HOOK_RAW(sub_827D4710) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D4710(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_runcb.fetch_add(1, std::memory_order_relaxed);
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    ren->OnRunCommandBuffer(ctx.r3.u32, ctx.r4.u32, base);
  }
  __imp__sub_827D4710(ctx, base);
}

// SetStreamSource(dev, stream, pVB, offsetInBytes, stride)
REX_HOOK_RAW(sub_827C88B0) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827C88B0(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_setss.fetch_add(1, std::memory_order_relaxed);
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    ren->OnSetStreamSource(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  }
  __imp__sub_827C88B0(ctx, base);
}

// Shader creation hooks (probe containers & register object VA -> hash mapping)
REX_HOOK_RAW(sub_827C40A8) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827C40A8(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_c40a8.fetch_add(1, std::memory_order_relaxed);
  ProbeShaderContainer("sub_827C40A8", ctx.r3.u32, base);
  ProbeShaderContainer("sub_827C40A8", ctx.r4.u32, base);
  __imp__sub_827C40A8(ctx, base);
}

REX_HOOK_RAW(sub_827C41C8) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827C41C8(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_c41c8.fetch_add(1, std::memory_order_relaxed);
  ProbeShaderContainer("sub_827C41C8", ctx.r3.u32, base);
  ProbeShaderContainer("sub_827C41C8", ctx.r4.u32, base);
  __imp__sub_827C41C8(ctx, base);
}

REX_HOOK_RAW(sub_827CD308) {  // D3DCreateVertexShader
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827CD308(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_create_vs.fetch_add(1, std::memory_order_relaxed);
  const rex::u64 hash = ProbeShaderContainer("CreateVS", ctx.r3.u32, base);
  __imp__sub_827CD308(ctx, base);
  if (hash && ctx.r3.u32) {
    if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
      ren->OnCreateShader(ctx.r3.u32, hash, true);
    }
  }
}

REX_HOOK_RAW(sub_827CD418) {  // D3DCreatePixelShader
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827CD418(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_create_ps.fetch_add(1, std::memory_order_relaxed);
  const rex::u64 hash = ProbeShaderContainer("CreatePS", ctx.r3.u32, base);
  __imp__sub_827CD418(ctx, base);
  if (hash && ctx.r3.u32) {
    if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
      ren->OnCreateShader(ctx.r3.u32, hash, false);
    }
  }
}

// ClearF(dev, flags, pRect, pColor, f1=z, r8=stencil)
REX_HOOK_RAW(sub_827D2910) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D2910(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_clearf.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 dev = ctx.r3.u32;
  const rex::u32 flags = ctx.r4.u32;
  const rex::u32 col_va = ctx.r6.u32;
  float rgba[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  if (IsValidGuestPtr(col_va)) {
    rgba[0] = LoadBEF32Safe(base, col_va + 0u);
    rgba[1] = LoadBEF32Safe(base, col_va + 4u);
    rgba[2] = LoadBEF32Safe(base, col_va + 8u);
    rgba[3] = LoadBEF32Safe(base, col_va + 12u);
  }
  const float z = static_cast<float>(ctx.f1.f64);
  const rex::u32 stencil = ctx.r8.u32;
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    ren->OnClear(dev, flags, rgba, z, stencil, base);
  }
  __imp__sub_827D2910(ctx, base);
}

// DrawVertices
REX_HOOK_RAW(sub_827D0F60) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D0F60(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_drawv.fetch_add(1, std::memory_order_relaxed);
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    n09::gpu::NativeDrawParams dp{};
    dp.dev_va = ctx.r3.u32;
    dp.prim_type = ctx.r4.u32;
    dp.start_vertex = ctx.r5.u32;
    dp.vertex_count = ctx.r6.u32;
    ren->OnDraw(dp, base);
  }
  __imp__sub_827D0F60(ctx, base);
}

// DrawIndexedVertices
REX_HOOK_RAW(sub_827D1348) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D1348(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_drawidx.fetch_add(1, std::memory_order_relaxed);
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    n09::gpu::NativeDrawParams dp{};
    dp.dev_va = ctx.r3.u32;
    dp.prim_type = ctx.r4.u32;
    dp.base_vertex = ctx.r5.s32;
    dp.start_index = ctx.r6.u32;
    dp.index_count = ctx.r7.u32;
    ren->OnDraw(dp, base);
  }
  __imp__sub_827D1348(ctx, base);
}

// BeginVertices
REX_HOOK_RAW(sub_827D0A68) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D0A68(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_beginv.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 dev = ctx.r3.u32;
  const rex::u32 prim = ctx.r4.u32;
  const rex::u32 vcnt = ctx.r5.u32;
  const rex::u32 stride = ctx.r6.u32;
  __imp__sub_827D0A68(ctx, base);
  if (!g_in_draw_up && ctx.r3.u32 != 0) {
    g_pending_bv = {true, dev, prim, vcnt, stride, ctx.r3.u32};
  }
}

// EndVertices
REX_HOOK_RAW(sub_827D0F08) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D0F08(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_endv.fetch_add(1, std::memory_order_relaxed);
  if (g_pending_bv.active) {
    if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
      n09::gpu::NativeDrawParams dp{};
      dp.dev_va = g_pending_bv.dev_va;
      dp.prim_type = g_pending_bv.prim_type;
      dp.vertex_count = g_pending_bv.vertex_count;
      dp.up_data_va = g_pending_bv.data_va;
      dp.up_stride = g_pending_bv.stride;
      ren->OnDraw(dp, base);
    }
    g_pending_bv.active = false;
  }
  __imp__sub_827D0F08(ctx, base);
}

// DrawVerticesUP
REX_HOOK_RAW(sub_827D0F18) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D0F18(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_drawup.fetch_add(1, std::memory_order_relaxed);
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    n09::gpu::NativeDrawParams dp{};
    dp.dev_va = ctx.r3.u32;
    dp.prim_type = ctx.r4.u32;
    dp.vertex_count = ctx.r5.u32;
    dp.up_data_va = ctx.r6.u32;
    dp.up_stride = ctx.r7.u32;
    ren->OnDraw(dp, base);
  }
  g_in_draw_up = true;
  __imp__sub_827D0F18(ctx, base);
  g_in_draw_up = false;
}

// Resolve(dev, flags, pSourceRect, pDestTexture, pDestPoint, ..., r10=pClearColor, f1=clearZ, *(r1+92)=clearStencil)
REX_HOOK_RAW(sub_827C4CA8) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827C4CA8(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_resolve.fetch_add(1, std::memory_order_relaxed);
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    const rex::u32 clear_color_va = ctx.r10.u32;
    const float clear_z = static_cast<float>(ctx.f1.f64);
    const rex::u32 clear_stencil =
        IsValidGuestPtr(ctx.r1.u32 + 92u) ? REX_LOAD_U32(ctx.r1.u32 + 92u) : 0u;
    ren->OnResolve(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, clear_color_va,
                   clear_z, clear_stencil, base);
  }
  __imp__sub_827C4CA8(ctx, base);
}

// D3DDevice_BlockOnEpoch (ring epoch/ptr wait at wb+4)
REX_HOOK_RAW(sub_827D4DA0) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D4DA0(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_block_epoch.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 dev = ctx.r3.u32;
  const rex::u32 target_ptr = ctx.r4.u32;
  const rex::u32 target_epoch = ctx.r5.u32;
  if (IsValidGuestPtr(dev)) {
    const rex::u32 wb = REX_LOAD_U32(dev + 10896u);
    if (IsValidGuestPtr(wb)) {
      REX_STORE_U32(wb + 4u, (target_ptr & ~3u) | (target_epoch & 3u));
    }
  }
}

// D3DDevice_BlockOnFence (GPU fence wait at wb+0)
REX_HOOK_RAW(sub_827D5AC8) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D5AC8(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_block_fence.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 dev = ctx.r3.u32;
  const rex::u32 target_fence = ctx.r4.u32;
  if (IsValidGuestPtr(dev)) {
    const rex::u32 wb = REX_LOAD_U32(dev + 10896u);
    if (IsValidGuestPtr(wb)) {
      REX_STORE_U32(wb + 0u, target_fence);
    }
  }
}

// D3DDevice ring-buffer wrap/space wait (wb+60)
REX_HOOK_RAW(sub_827D4E38) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D4E38(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_ring_space.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 dev = ctx.r3.u32;
  const rex::u32 start = ctx.r4.u32;
  const rex::u32 size = ctx.r5.u32;
  if (IsValidGuestPtr(dev)) {
    const rex::u32 wb = REX_LOAD_U32(dev + 10896u);
    const rex::u32 mask = REX_LOAD_U32(dev + 14900u);
    if (IsValidGuestPtr(wb)) {
      REX_STORE_U32(wb + 60u, (start + size) & mask);
    }
  }
}

// D3DDevice::GpuBeginShaderConstantF4(dev, isPS, startReg, count)
REX_HOOK_RAW(sub_827D0948) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D0948(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_begin_constf4.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 dev = ctx.r3.u32;
  const bool is_ps = (ctx.r4.u32 != 0u);
  const rex::u32 start_reg = ctx.r5.u32;
  const rex::u32 count = ctx.r6.u32;
  if (IsValidGuestPtr(dev) && start_reg < 256u && count > 0u && start_reg + count <= 256u) {
    ctx.r3.u64 = dev + (is_ps ? 6016u : 1920u) + start_reg * 16u;
    return;
  }
  __imp__sub_827D0948(ctx, base);
}

// D3DDevice::GpuLoadShaderConstantF4(dev, isPS, startReg, pSrc, count)
REX_HOOK_RAW(sub_827D09E8) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D09E8(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_load_constf4.fetch_add(1, std::memory_order_relaxed);
  const rex::u32 dev = ctx.r3.u32;
  const bool is_ps = (ctx.r4.u32 != 0u);
  const rex::u32 start_reg = ctx.r5.u32;
  const rex::u32 raw_src = ctx.r6.u32;
  const rex::u32 count = ctx.r7.u32;
  rex::u32 src_va = raw_src;
  if (raw_src != 0u && raw_src < 0x20000000u) {
    src_va = 0xA0000000u | raw_src;
  }
  if (IsValidGuestPtr(dev) && IsValidGuestPtr(src_va) && start_reg < 256u && count > 0u) {
    const rex::u32 clamped = std::min<rex::u32>(count, 256u - start_reg);
    const rex::u32 dst_va = dev + (is_ps ? 6016u : 1920u) + start_reg * 16u;
    std::memcpy(base + dst_va, base + src_va, static_cast<size_t>(clamped) * 16u);
  }
}

// D3DDevice_Swap
REX_HOOK_RAW(sub_827D32A8) {
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D32A8(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_swap.fetch_add(1, std::memory_order_relaxed);
  if (auto* ren = n09::gpu::GetActiveNativeRenderer()) {
    ren->OnSwap(ctx.r3.u32, ctx.r4.u32, base);
  } else {
    n09::gpu::NotifyNativeGuestSwap();
  }
  ctx.r3.u64 = 0;  // S_OK
}

namespace n09::gpu {

void LogNativeD3D9Stats() {
  if (!g_saw_native.load(std::memory_order_relaxed) && !IsNativeRendererActive()) {
    return;
  }
#ifdef N09_HAS_SHADER_CACHE
  const size_t cache_count = REX_SHADER_CACHE().GetEntries().size();
#else
  const size_t cache_count = 0;
#endif
  REXLOG_INFO(
      "[NATIVE-D3D9] Stats: create_dev={} c40a8={} c41c8={} create_vs={} create_ps={} "
      "vdecl={} swap={} clearf={} begin_tile={} end_tile={} resolve={} begin_cb={} run_cb={} "
      "ring_space={} blk_epoch={} blk_fence={}",
      g_cnt_create_device.load(std::memory_order_relaxed),
      g_cnt_c40a8.load(std::memory_order_relaxed),
      g_cnt_c41c8.load(std::memory_order_relaxed),
      g_cnt_create_vs.load(std::memory_order_relaxed),
      g_cnt_create_ps.load(std::memory_order_relaxed),
      g_cnt_createvdecl.load(std::memory_order_relaxed),
      g_cnt_swap.load(std::memory_order_relaxed),
      g_cnt_clearf.load(std::memory_order_relaxed),
      g_cnt_begin_tiling.load(std::memory_order_relaxed),
      g_cnt_end_tiling.load(std::memory_order_relaxed),
      g_cnt_resolve.load(std::memory_order_relaxed),
      g_cnt_begincb.load(std::memory_order_relaxed),
      g_cnt_runcb.load(std::memory_order_relaxed),
      g_cnt_ring_space.load(std::memory_order_relaxed),
      g_cnt_block_epoch.load(std::memory_order_relaxed),
      g_cnt_block_fence.load(std::memory_order_relaxed));
  REXLOG_INFO(
      "[NATIVE-D3D9] Draws/State: drawv={} drawidx={} beginv={} endv={} drawup={} "
      "setrt={} setds={} setss={} begin_c4={} load_c4={}",
      g_cnt_drawv.load(std::memory_order_relaxed),
      g_cnt_drawidx.load(std::memory_order_relaxed),
      g_cnt_beginv.load(std::memory_order_relaxed),
      g_cnt_endv.load(std::memory_order_relaxed),
      g_cnt_drawup.load(std::memory_order_relaxed),
      g_cnt_setrt.load(std::memory_order_relaxed),
      g_cnt_setds.load(std::memory_order_relaxed),
      g_cnt_setss.load(std::memory_order_relaxed),
      g_cnt_begin_constf4.load(std::memory_order_relaxed),
      g_cnt_load_constf4.load(std::memory_order_relaxed));
  REXLOG_INFO("[NATIVE-D3D9] ShaderCache: hits={} misses={} (entries={})",
              g_shader_cache_hits.load(std::memory_order_relaxed),
              g_shader_cache_misses.load(std::memory_order_relaxed), cache_count);
}

}  // namespace n09::gpu
