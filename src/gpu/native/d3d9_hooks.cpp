// nascar09 - Phase 5A: Verified NASCAR 09 XDK D3D9 Hook Skeleton (23 hooks)
// Note: sub_827C5D30 (WaitOnGpu) is hooked in src/threading/threading_hooks.cpp
// and short-circuits when n09::gpu::IsNativeRendererActive() is true.

#include "gpu/native/d3d9_hooks.h"
#include "gpu/native/native_driver.h"
#include "generated/default/nascar09_funcs.h"

#include <atomic>

#include <rex/logging/log_category.h>

namespace {

std::atomic<bool> g_saw_native{false};
std::atomic<rex::u64> g_cnt_create_device{0};
std::atomic<rex::u64> g_cnt_create_vs{0};
std::atomic<rex::u64> g_cnt_create_ps{0};
std::atomic<rex::u64> g_cnt_create_tex_a{0};
std::atomic<rex::u64> g_cnt_create_tex_b{0};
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
N09_D3D9_COUNT_HOOK(sub_827C40A8, g_cnt_create_vs)      // CreateVertexShader
N09_D3D9_COUNT_HOOK(sub_827C41C8, g_cnt_create_ps)      // CreatePixelShader
N09_D3D9_COUNT_HOOK(sub_827CD308, g_cnt_create_tex_a)   // CreateTexture candidate A
N09_D3D9_COUNT_HOOK(sub_827CD418, g_cnt_create_tex_b)   // CreateTexture candidate B
N09_D3D9_COUNT_HOOK(sub_827D2910, g_cnt_clearf)         // ClearF
N09_D3D9_COUNT_HOOK(sub_827D6B90, g_cnt_begin_tiling)   // BeginTiling
N09_D3D9_COUNT_HOOK(sub_827D7028, g_cnt_end_tiling)     // EndTiling
N09_D3D9_COUNT_HOOK(sub_827D0F60, g_cnt_drawv)          // DrawVertices
N09_D3D9_COUNT_HOOK(sub_827D1348, g_cnt_drawidx)        // DrawIndexedVertices
N09_D3D9_COUNT_HOOK(sub_827D0A68, g_cnt_beginv)         // BeginVertices
N09_D3D9_COUNT_HOOK(sub_827D0F08, g_cnt_endv)           // EndVertices
N09_D3D9_COUNT_HOOK(sub_827D0F18, g_cnt_drawup)         // DrawVerticesUP
N09_D3D9_COUNT_HOOK(sub_827C4CA8, g_cnt_resolve)        // Resolve
N09_D3D9_COUNT_HOOK(sub_827D3F38, g_cnt_begincb)        // BeginCommandBuffer
N09_D3D9_COUNT_HOOK(sub_827D4710, g_cnt_runcb)          // RunCommandBuffer
N09_D3D9_COUNT_HOOK(sub_827C9160, g_cnt_setrt)          // SetRenderTarget
N09_D3D9_COUNT_HOOK(sub_827C94C8, g_cnt_setds)          // SetDepthStencilSurface
N09_D3D9_COUNT_HOOK(sub_827C88B0, g_cnt_setss)          // SetStreamSource
N09_D3D9_COUNT_HOOK(sub_827CF2E0, g_cnt_createvdecl)    // CreateVertexDeclaration
N09_D3D9_COUNT_HOOK(sub_827D0948, g_cnt_begin_constf4)  // GpuBeginShaderConstantF4
N09_D3D9_COUNT_HOOK(sub_827D09E8, g_cnt_load_constf4)   // GpuLoadShaderConstantF4

REX_HOOK_RAW(sub_827D32A8) {  // D3DDevice_Swap
  if (!n09::gpu::IsNativeRendererActive()) [[likely]] {
    REX_MUSTTAIL return __imp__sub_827D32A8(ctx, base);
  }
  g_saw_native.store(true, std::memory_order_relaxed);
  g_cnt_swap.fetch_add(1, std::memory_order_relaxed);
  n09::gpu::NotifyNativeGuestSwap();
  __imp__sub_827D32A8(ctx, base);
}

namespace n09::gpu {

void LogNativeD3D9Stats() {
  if (!g_saw_native.load(std::memory_order_relaxed) && !IsNativeRendererActive()) {
    return;
  }
  REXLOG_INFO(
      "[NATIVE-D3D9] Stats: create_dev={} create_vs={} create_ps={} tex_a={} tex_b={} "
      "vdecl={} swap={} clearf={} begin_tile={} end_tile={} resolve={} begin_cb={} run_cb={}",
      g_cnt_create_device.load(std::memory_order_relaxed),
      g_cnt_create_vs.load(std::memory_order_relaxed),
      g_cnt_create_ps.load(std::memory_order_relaxed),
      g_cnt_create_tex_a.load(std::memory_order_relaxed),
      g_cnt_create_tex_b.load(std::memory_order_relaxed),
      g_cnt_createvdecl.load(std::memory_order_relaxed),
      g_cnt_swap.load(std::memory_order_relaxed),
      g_cnt_clearf.load(std::memory_order_relaxed),
      g_cnt_begin_tiling.load(std::memory_order_relaxed),
      g_cnt_end_tiling.load(std::memory_order_relaxed),
      g_cnt_resolve.load(std::memory_order_relaxed),
      g_cnt_begincb.load(std::memory_order_relaxed),
      g_cnt_runcb.load(std::memory_order_relaxed));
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
}

}  // namespace n09::gpu
