// nascar09 - Phase 1: Native D3D12 Graphics Driver (Swapchain, Real-Swap Sync, Overlays, PM4)

#include "gpu/native/n09_d3d12_driver.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <format>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <imgui.h>
#include <rex/driver_context.h>
#include <rex/gpu/graphics_system.h>
#include <rex/gpu/xenos_graphics_driver.h>
#include <rex/logging/log_category.h>

#include "gpu/native/n09_pm4_processor.h"

namespace n09::native_gpu {
namespace {

using Microsoft::WRL::ComPtr;

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

constexpr u32 kFrameCount = 3;
constexpr u32 kRtvHeapSize = 8;
constexpr u32 kSrvHeapSize = 64;

constexpr const char* kOverlayHlsl = R"(
cbuffer OverlayProj : register(b0) {
  float4x4 projection;
};

struct VSIn {
  float2 pos : POSITION;
  float2 uv  : TEXCOORD0;
  float4 col : COLOR0;
};

struct PSIn {
  float4 pos : SV_POSITION;
  float2 uv  : TEXCOORD0;
  float4 col : COLOR0;
};

PSIn VSMain(VSIn input) {
  PSIn output;
  output.pos = mul(projection, float4(input.pos.xy, 0.0f, 1.0f));
  output.uv  = input.uv;
  output.col = input.col;
  return output;
}

Texture2D<float4> g_tex : register(t0);
SamplerState g_samp : register(s0);

float4 PSMain(PSIn input) : SV_TARGET {
  return input.col * g_tex.Sample(g_samp, input.uv);
}
)";

std::string NarrowWide(const wchar_t* ws) {
  if (!ws || !*ws) return {};
  const int len = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
  if (len <= 1) return {};
  std::string out(static_cast<size_t>(len - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), len - 1, nullptr, nullptr);
  return out;
}

std::string FormatHr(const char* step, HRESULT hr) {
  return std::format("{} failed (HRESULT 0x{:08X})", step, static_cast<u32>(hr));
}

struct OverlayTextureSlot {
  ComPtr<ID3D12Resource> texture;
  u32 srv_slot = UINT32_MAX;
  u32 width = 0;
  u32 height = 0;
};

struct RetiredResource {
  u64 fence_value = 0;
  ComPtr<ID3D12Resource> resource;
  u32 srv_slot = UINT32_MAX;
};

struct FrameResources {
  ComPtr<ID3D12CommandAllocator> allocator;
  ComPtr<ID3D12Resource> backbuffer;
  D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
  u64 fence_value = 0;

  ComPtr<ID3D12Resource> ov_vb;
  size_t ov_vb_cap = 0;
  ComPtr<ID3D12Resource> ov_ib;
  size_t ov_ib_cap = 0;
};

class N09D3D12Driver final : public rex::gpu::IXenosGraphicsDriver {
 public:
  N09D3D12Driver() = default;
  ~N09D3D12Driver() override { Shutdown(); }

  std::string_view GetName() const override { return "n09_d3d12"; }

  rex::Result<void> Initialize(rex::IDriverContext&) override {
    if (initialized_) return {};

    bool debug_enabled = false;
    char dbg_env[8]{};
    if (GetEnvironmentVariableA("N09_NAT_D3D12_DEBUG", dbg_env, sizeof(dbg_env)) > 0 &&
        dbg_env[0] == '1') {
      ComPtr<ID3D12Debug> dbg;
      if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) {
        dbg->EnableDebugLayer();
        debug_enabled = true;
        REXLOG_INFO("[N09-D3D12] Debug layer enabled");
      } else {
        REXLOG_WARN("[N09-D3D12] N09_NAT_D3D12_DEBUG=1 set but D3D12GetDebugInterface failed");
      }
    }

    HRESULT hr = CreateDXGIFactory2(debug_enabled ? DXGI_CREATE_FACTORY_DEBUG : 0,
                                    IID_PPV_ARGS(&factory_));
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("CreateDXGIFactory2", hr));
    }

    BOOL allow_tearing = FALSE;
    if (SUCCEEDED(factory_->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow_tearing,
                                                sizeof(allow_tearing)))) {
      tearing_supported_ = (allow_tearing == TRUE);
    }

    ComPtr<IDXGIAdapter1> chosen;
    for (UINT i = 0;; ++i) {
      ComPtr<IDXGIAdapter1> cand;
      if (factory_->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                               IID_PPV_ARGS(&cand)) == DXGI_ERROR_NOT_FOUND) {
        break;
      }
      DXGI_ADAPTER_DESC1 desc{};
      if (FAILED(cand->GetDesc1(&desc))) continue;
      if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
      if (SUCCEEDED(D3D12CreateDevice(cand.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device),
                                      nullptr))) {
        chosen = cand;
        adapter_name_ = NarrowWide(desc.Description);
        adapter_vram_mb_ = static_cast<u64>(desc.DedicatedVideoMemory) / (1024ULL * 1024ULL);
        break;
      }
    }
    if (!chosen) {
      return rex::Err(rex::ErrorCategory::kRuntime, "No D3D12-capable hardware adapter found");
    }

    hr = D3D12CreateDevice(chosen.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_));
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("D3D12CreateDevice", hr));
    }
    if (debug_enabled && SUCCEEDED(device_.As(&info_queue_))) {
      REXLOG_INFO("[N09-D3D12] InfoQueue attached");
    }

    D3D12_COMMAND_QUEUE_DESC qdesc{};
    qdesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr = device_->CreateCommandQueue(&qdesc, IID_PPV_ARGS(&queue_));
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("CreateCommandQueue", hr));
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
    rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv_desc.NumDescriptors = kRtvHeapSize;
    hr = device_->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv_heap_));
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("CreateDescriptorHeap(RTV)", hr));
    }
    rtv_inc_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_DESCRIPTOR_HEAP_DESC srv_desc{};
    srv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srv_desc.NumDescriptors = kSrvHeapSize;
    srv_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = device_->CreateDescriptorHeap(&srv_desc, IID_PPV_ARGS(&srv_heap_));
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("CreateDescriptorHeap(SRV)", hr));
    }
    srv_inc_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    free_srv_slots_.clear();
    for (u32 s = kSrvHeapSize - 1; s >= 1; --s) {
      free_srv_slots_.push_back(s);
    }

    for (u32 i = 0; i < kFrameCount; ++i) {
      hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                           IID_PPV_ARGS(&frames_[i].allocator));
      if (FAILED(hr)) {
        return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("CreateCommandAllocator", hr));
      }
      frames_[i].rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
      frames_[i].rtv.ptr += static_cast<SIZE_T>(i) * rtv_inc_;
    }

    hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                    frames_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&cmd_list_));
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("CreateCommandList", hr));
    }
    cmd_list_->Close();

    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("CreateFence", hr));
    }
    fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!fence_event_) {
      return rex::Err(rex::ErrorCategory::kRuntime, "CreateEventW failed for D3D12 fence");
    }

    if (auto ov_res = InitOverlayPipeline(); !ov_res) {
      return ov_res;
    }

    initialized_ = true;
    REXLOG_INFO("[N09-D3D12] Initialized Phase 1 driver on '{}' ({} MB VRAM, tearing={})",
                adapter_name_, adapter_vram_mb_, tearing_supported_);
    return {};
  }

  void Shutdown() override {
    DetachTitle();
    if (device_ && queue_ && fence_ && fence_event_) {
      WaitForGpuIdle();
    }
    ReleaseSwapchainResources();
    overlay_textures_.clear();
    retired_.clear();
    fallback_white_tex_.Reset();
    ov_pso_.Reset();
    ov_root_sig_.Reset();
    for (auto& f : frames_) {
      f.ov_vb.Reset();
      f.ov_ib.Reset();
      f.allocator.Reset();
      f.ov_vb_cap = 0;
      f.ov_ib_cap = 0;
    }
    cmd_list_.Reset();
    srv_heap_.Reset();
    rtv_heap_.Reset();
    fence_.Reset();
    if (fence_event_) {
      CloseHandle(fence_event_);
      fence_event_ = nullptr;
    }
    queue_.Reset();
    info_queue_.Reset();
    device_.Reset();
    factory_.Reset();
    initialized_ = false;
  }

  rex::Result<void> SetSurface(const rex::NativeWindow& window) override {
    WaitForGpuIdle();
    ReleaseSwapchainResources();
    hwnd_ = nullptr;
    surface_valid_ = false;

    if (window.type != rex::NativeWindow::Type::kWin32 || !window.window) {
      return {};
    }

    HWND hwnd = static_cast<HWND>(window.window);
    RECT cr{};
    GetClientRect(hwnd, &cr);
    u32 w = static_cast<u32>(std::max<LONG>(1, cr.right - cr.left));
    u32 h = static_cast<u32>(std::max<LONG>(1, cr.bottom - cr.top));
    if (w == 1 && h == 1) {
      w = 1280;
      h = 720;
    }

    DXGI_SWAP_CHAIN_DESC1 sc_desc{};
    sc_desc.Width = w;
    sc_desc.Height = h;
    sc_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sc_desc.BufferCount = kFrameCount;
    sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc_desc.SampleDesc.Count = 1;
    sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sc_desc.Scaling = DXGI_SCALING_STRETCH;
    sc_desc.Flags = tearing_supported_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = factory_->CreateSwapChainForHwnd(queue_.Get(), hwnd, &sc_desc, nullptr, nullptr,
                                                  &sc1);
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("CreateSwapChainForHwnd", hr));
    }
    factory_->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    hr = sc1.As(&swapchain_);
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("QueryInterface(IDXGISwapChain4)", hr));
    }

    hwnd_ = hwnd;
    surface_w_ = w;
    surface_h_ = h;
    if (!CreateBackbufferRtvs()) {
      return rex::Err(rex::ErrorCategory::kRuntime, "Failed to create backbuffer RTVs");
    }
    surface_valid_ = true;
    REXLOG_INFO("[N09-D3D12] Created DXGI FLIP_DISCARD swapchain {}x{} (buffers={}, tearing={})",
                w, h, kFrameCount, tearing_supported_);
    return {};
  }

  void ResizeSurface(u32 width, u32 height) override {
    if (!swapchain_) return;
    if (width == 0 || height == 0) {
      surface_valid_ = false;
      return;
    }
    if (surface_valid_ && width == surface_w_ && height == surface_h_) return;

    WaitForGpuIdle();
    for (auto& f : frames_) {
      f.backbuffer.Reset();
    }
    const UINT flags = tearing_supported_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    const HRESULT hr = swapchain_->ResizeBuffers(kFrameCount, width, height,
                                                 DXGI_FORMAT_R8G8B8A8_UNORM, flags);
    if (FAILED(hr)) {
      REXLOG_ERROR("[N09-D3D12] ResizeBuffers({}x{}) failed (0x{:08X})", width, height,
                   static_cast<u32>(hr));
      surface_valid_ = false;
      return;
    }
    surface_w_ = width;
    surface_h_ = height;
    surface_valid_ = CreateBackbufferRtvs();
  }

  rex::Result<void> AttachTitle(const rex::TitleInfo& info, rex::IPhysicalMemory& memory,
                                rex::IPhysicalWriteWatch& watch,
                                rex::IGuestInterrupts& interrupts) override {
    DetachTitle();
    title_info_ = info;
    memory_ = &memory;
    write_watch_ = &watch;
    interrupts_ = &interrupts;
    swap_seq_ = 0;
    last_presented_seq_ = 0;
    present_count_.store(0, std::memory_order_relaxed);
    vblank_count_.store(0, std::memory_order_relaxed);
    overlay_draws_.store(0, std::memory_order_relaxed);

    auto pm4_res = pm4_.Start(info, memory, watch, interrupts,
                              [this](u32, u32, u32) {
                                {
                                  std::lock_guard<std::mutex> lock(frame_mutex_);
                                  ++swap_seq_;
                                }
                                frame_cv_.notify_one();
                              });
    if (!pm4_res) {
      memory_ = nullptr;
      write_watch_ = nullptr;
      interrupts_ = nullptr;
      return pm4_res;
    }

    vsync_running_.store(true, std::memory_order_release);
    auto thread = interrupts_->StartHostThread("N09 VSync", [this](std::stop_token stop) {
      HANDLE hr_timer = CreateWaitableTimerExW(nullptr, nullptr,
                                               CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                               TIMER_ALL_ACCESS);
      f64 hz = static_cast<f64>(title_info_.video_mode.refresh_rate);
      if (hz < 1.0) hz = 60.0;
      auto next_tick = std::chrono::steady_clock::now();
      while (vsync_running_.load(std::memory_order_acquire) && !stop.stop_requested()) {
        f64 target_hz = hz;
        if (auto* gs = REX_GRAPHICS()) {
          const f64 override_hz = gs->GetSettings().vblank_rate.Get();
          if (override_hz >= 1.0) target_hz = override_hz;
        }
        const auto period = std::chrono::nanoseconds(static_cast<i64>(1e9 / target_hz));
        next_tick += period;
        const auto now = std::chrono::steady_clock::now();
        if (now > next_tick + period * 2) {
          next_tick = now + period;
        }
        if (next_tick > now) {
          const i64 wait_ns =
              std::chrono::duration_cast<std::chrono::nanoseconds>(next_tick - now).count();
          if (hr_timer && wait_ns >= 100000) {
            LARGE_INTEGER due{};
            due.QuadPart = -(wait_ns / 100);
            if (SetWaitableTimer(hr_timer, &due, 0, nullptr, nullptr, FALSE)) {
              WaitForSingleObject(hr_timer, INFINITE);
            } else {
              std::this_thread::sleep_until(next_tick);
            }
          } else {
            std::this_thread::sleep_until(next_tick);
          }
        }
        if (!vsync_running_.load(std::memory_order_acquire) || stop.stop_requested()) break;
        if (interrupts_) {
          (void)interrupts_->RaiseGraphicsInterrupt(0, 2);
        }
        vblank_count_.fetch_add(1, std::memory_order_relaxed);
      }
      if (hr_timer) CloseHandle(hr_timer);
    });
    if (!thread) {
      vsync_running_.store(false, std::memory_order_release);
      pm4_.Stop();
      memory_ = nullptr;
      write_watch_ = nullptr;
      interrupts_ = nullptr;
      return rex::Err(rex::ErrorCategory::kRuntime,
                      std::format("Unable to start N09 VSync thread: {}", thread.error().message));
    }
    vsync_thread_ = std::move(*thread);

    REXLOG_INFO("[N09-D3D12] Attached title {:08X} (window={}x{})", info.title_id, surface_w_,
                surface_h_);
    return {};
  }

  void DetachTitle() override {
    const bool had_title = (interrupts_ != nullptr || memory_ != nullptr ||
                            vsync_running_.load(std::memory_order_relaxed));
    vsync_running_.store(false, std::memory_order_release);
    frame_cv_.notify_all();
    vsync_thread_ = rex::ScopeGuard{};
    pm4_.Stop();
    DrainInfoQueue();
    if (had_title) {
      const auto snap = pm4_.GetSnapshot();
      REXLOG_INFO(
          "[N09-D3D12] Stats: presents={} vblanks={} real_swaps={} overlay_draws={} "
          "draws={} resolves={} unique_vs={} unique_ps={}",
          present_count_.load(std::memory_order_relaxed),
          vblank_count_.load(std::memory_order_relaxed), snap.swaps,
          overlay_draws_.load(std::memory_order_relaxed), snap.draws, snap.resolves,
          snap.unique_vs, snap.unique_ps);
    }
    memory_ = nullptr;
    write_watch_ = nullptr;
    interrupts_ = nullptr;
  }

  // Real-swap pacing: only reports new_frame=true when PM4_XE_SWAP actually executed.
  rex::gpu::FrameStatus WaitForFrame(u32 timeout_ms) override {
    std::unique_lock<std::mutex> lock(frame_mutex_);
    if (swap_seq_ == last_presented_seq_) {
      frame_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                         [this] { return swap_seq_ != last_presented_seq_ || !vsync_running_; });
    }
    const bool is_new = (swap_seq_ != last_presented_seq_);
    last_presented_seq_ = swap_seq_;
    return rex::gpu::FrameStatus{is_new};
  }

  bool BeginPresent() override {
    if (!initialized_ || !surface_valid_ || !swapchain_ || !cmd_list_) return false;

    frame_idx_ = swapchain_->GetCurrentBackBufferIndex();
    FrameResources& f = frames_[frame_idx_];
    WaitForFence(f.fence_value);
    ReclaimRetiredResources();

    if (FAILED(f.allocator->Reset())) return false;
    if (FAILED(cmd_list_->Reset(f.allocator.Get(), nullptr))) return false;

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = f.backbuffer.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmd_list_->ResourceBarrier(1, &barrier);

    constexpr float kClearColor[4] = {0.051f, 0.063f, 0.090f, 1.0f};
    cmd_list_->ClearRenderTargetView(f.rtv, kClearColor, 0, nullptr);
    cmd_list_->OMSetRenderTargets(1, &f.rtv, FALSE, nullptr);

    D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(surface_w_), static_cast<float>(surface_h_),
                      0.0f, 1.0f};
    D3D12_RECT sc{0, 0, static_cast<LONG>(surface_w_), static_cast<LONG>(surface_h_)};
    cmd_list_->RSSetViewports(1, &vp);
    cmd_list_->RSSetScissorRects(1, &sc);
    in_present_ = true;
    return true;
  }

  void RenderOverlays(ImDrawData& draw_data) override {
    if (!in_present_ || !ov_pso_ || !ov_root_sig_ || !srv_heap_) return;

    const u64 active_fence = next_fence_value_;
    UpdateOverlayTextures(draw_data, active_fence);

    if (draw_data.CmdListsCount == 0 || draw_data.TotalVtxCount == 0 ||
        draw_data.TotalIdxCount == 0 || draw_data.DisplaySize.x <= 0.0f ||
        draw_data.DisplaySize.y <= 0.0f) {
      return;
    }

    FrameResources& f = frames_[frame_idx_];
    const size_t vb_bytes = static_cast<size_t>(draw_data.TotalVtxCount) * sizeof(ImDrawVert);
    const size_t ib_bytes = static_cast<size_t>(draw_data.TotalIdxCount) * sizeof(ImDrawIdx);
    if (!EnsureUploadBuffer(f.ov_vb, f.ov_vb_cap, vb_bytes) ||
        !EnsureUploadBuffer(f.ov_ib, f.ov_ib_cap, ib_bytes)) {
      return;
    }

    void* vb_ptr = nullptr;
    void* ib_ptr = nullptr;
    D3D12_RANGE no_read{0, 0};
    if (FAILED(f.ov_vb->Map(0, &no_read, &vb_ptr)) || FAILED(f.ov_ib->Map(0, &no_read, &ib_ptr))) {
      if (vb_ptr) f.ov_vb->Unmap(0, nullptr);
      return;
    }
    auto* vtx_dst = static_cast<ImDrawVert*>(vb_ptr);
    auto* idx_dst = static_cast<ImDrawIdx*>(ib_ptr);
    for (const ImDrawList* list : draw_data.CmdLists) {
      std::memcpy(vtx_dst, list->VtxBuffer.Data,
                  static_cast<size_t>(list->VtxBuffer.Size) * sizeof(ImDrawVert));
      std::memcpy(idx_dst, list->IdxBuffer.Data,
                  static_cast<size_t>(list->IdxBuffer.Size) * sizeof(ImDrawIdx));
      vtx_dst += list->VtxBuffer.Size;
      idx_dst += list->IdxBuffer.Size;
    }
    f.ov_vb->Unmap(0, nullptr);
    f.ov_ib->Unmap(0, nullptr);

    cmd_list_->OMSetRenderTargets(1, &f.rtv, FALSE, nullptr);
    const float L = draw_data.DisplayPos.x;
    const float R = draw_data.DisplayPos.x + draw_data.DisplaySize.x;
    const float T = draw_data.DisplayPos.y;
    const float B = draw_data.DisplayPos.y + draw_data.DisplaySize.y;
    const float mvp[4][4] = {
        {2.0f / (R - L), 0.0f, 0.0f, 0.0f},
        {0.0f, 2.0f / (T - B), 0.0f, 0.0f},
        {0.0f, 0.0f, 0.5f, 0.0f},
        {(R + L) / (L - R), (T + B) / (B - T), 0.5f, 1.0f},
    };

    D3D12_VIEWPORT vp{};
    vp.Width = draw_data.DisplaySize.x * draw_data.FramebufferScale.x;
    vp.Height = draw_data.DisplaySize.y * draw_data.FramebufferScale.y;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    if (vp.Width <= 0.0f) vp.Width = static_cast<float>(surface_w_);
    if (vp.Height <= 0.0f) vp.Height = static_cast<float>(surface_h_);
    cmd_list_->RSSetViewports(1, &vp);

    ID3D12DescriptorHeap* heaps[] = {srv_heap_.Get()};
    cmd_list_->SetDescriptorHeaps(1, heaps);
    cmd_list_->SetGraphicsRootSignature(ov_root_sig_.Get());
    cmd_list_->SetPipelineState(ov_pso_.Get());
    cmd_list_->SetGraphicsRoot32BitConstants(0, 16, mvp, 0);
    cmd_list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    D3D12_VERTEX_BUFFER_VIEW vbv{};
    vbv.BufferLocation = f.ov_vb->GetGPUVirtualAddress();
    vbv.StrideInBytes = sizeof(ImDrawVert);
    vbv.SizeInBytes = static_cast<UINT>(vb_bytes);
    cmd_list_->IASetVertexBuffers(0, 1, &vbv);

    D3D12_INDEX_BUFFER_VIEW ibv{};
    ibv.BufferLocation = f.ov_ib->GetGPUVirtualAddress();
    ibv.SizeInBytes = static_cast<UINT>(ib_bytes);
    ibv.Format = sizeof(ImDrawIdx) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
    cmd_list_->IASetIndexBuffer(&ibv);

    const ImVec2 clip_off = draw_data.DisplayPos;
    const ImVec2 clip_scale = draw_data.FramebufferScale;
    u32 global_vtx = 0;
    u32 global_idx = 0;
    u64 draws = 0;
    const D3D12_GPU_DESCRIPTOR_HANDLE srv_base = srv_heap_->GetGPUDescriptorHandleForHeapStart();

    for (const ImDrawList* list : draw_data.CmdLists) {
      for (const ImDrawCmd& cmd : list->CmdBuffer) {
        if (cmd.UserCallback != nullptr || cmd.ElemCount == 0) continue;
        LONG sx0 = std::clamp<LONG>(static_cast<LONG>((cmd.ClipRect.x - clip_off.x) * clip_scale.x),
                                    0, static_cast<LONG>(surface_w_));
        LONG sy0 = std::clamp<LONG>(static_cast<LONG>((cmd.ClipRect.y - clip_off.y) * clip_scale.y),
                                    0, static_cast<LONG>(surface_h_));
        LONG sx1 = std::clamp<LONG>(static_cast<LONG>((cmd.ClipRect.z - clip_off.x) * clip_scale.x),
                                    0, static_cast<LONG>(surface_w_));
        LONG sy1 = std::clamp<LONG>(static_cast<LONG>((cmd.ClipRect.w - clip_off.y) * clip_scale.y),
                                    0, static_cast<LONG>(surface_h_));
        if (sx1 <= sx0 || sy1 <= sy0) continue;

        D3D12_RECT sc{sx0, sy0, sx1, sy1};
        cmd_list_->RSSetScissorRects(1, &sc);

        u32 slot = 0;
        const ImTextureID tid = cmd.GetTexID();
        if (tid != ImTextureID_Invalid) {
          const u64 enc = static_cast<u64>(tid);
          if (enc > 0 && enc <= kSrvHeapSize) slot = static_cast<u32>(enc - 1);
        }
        D3D12_GPU_DESCRIPTOR_HANDLE h = srv_base;
        h.ptr += static_cast<SIZE_T>(slot) * srv_inc_;
        cmd_list_->SetGraphicsRootDescriptorTable(1, h);
        cmd_list_->DrawIndexedInstanced(cmd.ElemCount, 1, global_idx + cmd.IdxOffset,
                                        static_cast<INT>(global_vtx + cmd.VtxOffset), 0);
        ++draws;
      }
      global_vtx += static_cast<u32>(list->VtxBuffer.Size);
      global_idx += static_cast<u32>(list->IdxBuffer.Size);
    }
    overlay_draws_.fetch_add(draws, std::memory_order_relaxed);
  }

  void EndPresent() override {
    if (!in_present_) return;
    in_present_ = false;
    FrameResources& f = frames_[frame_idx_];

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = f.backbuffer.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cmd_list_->ResourceBarrier(1, &barrier);

    HRESULT hr = S_OK;
    {
      std::lock_guard<std::mutex> ql(queue_mutex_);
      if (SUCCEEDED(cmd_list_->Close())) {
        ID3D12CommandList* lists[] = {cmd_list_.Get()};
        queue_->ExecuteCommandLists(1, lists);
      }
      bool vsync = true;
      if (auto* gs = REX_GRAPHICS()) vsync = gs->GetSettings().vsync.Get();
      const UINT sync_interval = vsync ? 1u : 0u;
      const UINT flags = (!vsync && tearing_supported_) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
      hr = swapchain_->Present(sync_interval, flags);
      const u64 sig = next_fence_value_++;
      queue_->Signal(fence_.Get(), sig);
      f.fence_value = sig;
    }
    if (FAILED(hr) && present_fail_count_.fetch_add(1, std::memory_order_relaxed) < 3) {
      REXLOG_WARN("[N09-D3D12] Present failed (0x{:08X}, removed=0x{:08X})", static_cast<u32>(hr),
                  static_cast<u32>(device_ ? device_->GetDeviceRemovedReason() : S_OK));
    }
    DrainInfoQueue();
    present_count_.fetch_add(1, std::memory_order_relaxed);
  }

  // IXenosGraphicsDriver -> N09Pm4Processor
  void InitializeRingBuffer(u32 address, u32 size_log2) override {
    pm4_.InitializeRingBuffer(address, size_log2);
  }

  void EnableReadPointerWriteBack(u32 address, u32 block_size_log2) override {
    pm4_.EnableReadPointerWriteBack(address, block_size_log2);
  }

  u32 ReadRegister(u32 index) override { return pm4_.ReadRegister(index); }

  void WriteRegister(u32 index, u32 value) override { pm4_.WriteRegister(index, value); }

 private:
  void DrainInfoQueue() {
    if (!info_queue_) return;
    const UINT64 count = info_queue_->GetNumStoredMessages();
    const UINT64 limit = std::min<UINT64>(count, 32ULL);
    for (UINT64 i = 0; i < limit; ++i) {
      SIZE_T len = 0;
      info_queue_->GetMessage(i, nullptr, &len);
      if (len == 0) continue;
      std::vector<u8> buf(len);
      auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
      if (SUCCEEDED(info_queue_->GetMessage(i, msg, &len)) && msg->pDescription) {
        REXLOG_ERROR("[N09-D3D12][MSG] {}", msg->pDescription);
      }
    }
    if (count > 0) info_queue_->ClearStoredMessages();
  }

  bool CreateBackbufferRtvs() {
    for (u32 i = 0; i < kFrameCount; ++i) {
      frames_[i].backbuffer.Reset();
      if (FAILED(swapchain_->GetBuffer(i, IID_PPV_ARGS(&frames_[i].backbuffer)))) return false;
      device_->CreateRenderTargetView(frames_[i].backbuffer.Get(), nullptr, frames_[i].rtv);
    }
    return true;
  }

  void ReleaseSwapchainResources() {
    for (auto& f : frames_) f.backbuffer.Reset();
    swapchain_.Reset();
    surface_valid_ = false;
  }

  void WaitForFence(u64 value) {
    if (value == 0 || !fence_ || !fence_event_) return;
    if (fence_->GetCompletedValue() < value) {
      if (SUCCEEDED(fence_->SetEventOnCompletion(value, fence_event_))) {
        WaitForSingleObject(fence_event_, INFINITE);
      }
    }
  }

  void WaitForGpuIdle() {
    if (!queue_ || !fence_ || !fence_event_) return;
    u64 sig = 0;
    bool signaled = false;
    {
      std::lock_guard<std::mutex> ql(queue_mutex_);
      sig = next_fence_value_++;
      signaled = SUCCEEDED(queue_->Signal(fence_.Get(), sig));
    }
    if (signaled) WaitForFence(sig);
  }

  void ReclaimRetiredResources() {
    if (!fence_) return;
    const u64 done = fence_->GetCompletedValue();
    while (!retired_.empty() && retired_.front().fence_value <= done) {
      if (retired_.front().srv_slot != UINT32_MAX && retired_.front().srv_slot >= 1) {
        free_srv_slots_.push_back(retired_.front().srv_slot);
      }
      retired_.pop_front();
    }
  }

  bool EnsureUploadBuffer(ComPtr<ID3D12Resource>& buf, size_t& cap, size_t needed) {
    if (buf && cap >= needed) return true;
    if (buf) {
      retired_.push_back({next_fence_value_, std::move(buf), UINT32_MAX});
      cap = 0;
    }
    const size_t alloc_sz = std::max<size_t>(needed, 64 * 1024);
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = alloc_sz;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                IID_PPV_ARGS(&buf)))) {
      return false;
    }
    cap = alloc_sz;
    return true;
  }

  void WriteTextureSrv(u32 slot, ID3D12Resource* tex) {
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE dst = srv_heap_->GetCPUDescriptorHandleForHeapStart();
    dst.ptr += static_cast<SIZE_T>(slot) * srv_inc_;
    device_->CreateShaderResourceView(tex, &srv, dst);
  }

  rex::Result<void> InitOverlayPipeline() {
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    range.BaseShaderRegister = 0;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.Num32BitValues = 16;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC samp{};
    samp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samp.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samp.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rs_desc{};
    rs_desc.NumParameters = 2;
    rs_desc.pParameters = params;
    rs_desc.NumStaticSamplers = 1;
    rs_desc.pStaticSamplers = &samp;
    rs_desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> sig_blob, err_blob;
    HRESULT hr = D3D12SerializeRootSignature(&rs_desc, D3D_ROOT_SIGNATURE_VERSION_1, &sig_blob,
                                             &err_blob);
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime,
                      FormatHr("D3D12SerializeRootSignature(Overlay)", hr));
    }
    hr = device_->CreateRootSignature(0, sig_blob->GetBufferPointer(), sig_blob->GetBufferSize(),
                                      IID_PPV_ARGS(&ov_root_sig_));
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("CreateRootSignature(Overlay)", hr));
    }

    ComPtr<ID3DBlob> vs_blob, ps_blob;
    const size_t hlsl_len = std::strlen(kOverlayHlsl);
    hr = D3DCompile(kOverlayHlsl, hlsl_len, "overlay.hlsl", nullptr, nullptr, "VSMain", "vs_5_0",
                    0, 0, &vs_blob, &err_blob);
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("D3DCompile(Overlay VS)", hr));
    }
    hr = D3DCompile(kOverlayHlsl, hlsl_len, "overlay.hlsl", nullptr, nullptr, "PSMain", "ps_5_0",
                    0, 0, &ps_blob, &err_blob);
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime, FormatHr("D3DCompile(Overlay PS)", hr));
    }

    D3D12_INPUT_ELEMENT_DESC il[3] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, static_cast<UINT>(offsetof(ImDrawVert, pos)),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, static_cast<UINT>(offsetof(ImDrawVert, uv)),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, static_cast<UINT>(offsetof(ImDrawVert, col)),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = ov_root_sig_.Get();
    pso.VS = {vs_blob->GetBufferPointer(), vs_blob->GetBufferSize()};
    pso.PS = {ps_blob->GetBufferPointer(), ps_blob->GetBufferSize()};
    pso.InputLayout = {il, 3};
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pso.SampleDesc.Count = 1;
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.DepthClipEnable = TRUE;
    pso.DepthStencilState.DepthEnable = FALSE;
    pso.DepthStencilState.StencilEnable = FALSE;
    auto& rt0 = pso.BlendState.RenderTarget[0];
    rt0.BlendEnable = TRUE;
    rt0.SrcBlend = D3D12_BLEND_SRC_ALPHA;
    rt0.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    rt0.BlendOp = D3D12_BLEND_OP_ADD;
    rt0.SrcBlendAlpha = D3D12_BLEND_ONE;
    rt0.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    rt0.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    rt0.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    hr = device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&ov_pso_));
    if (FAILED(hr)) {
      return rex::Err(rex::ErrorCategory::kRuntime,
                      FormatHr("CreateGraphicsPipelineState(Overlay)", hr));
    }

    const u32 white_px = 0xFFFFFFFFu;
    if (FAILED(frames_[0].allocator->Reset()) ||
        FAILED(cmd_list_->Reset(frames_[0].allocator.Get(), nullptr))) {
      return rex::Err(rex::ErrorCategory::kRuntime, "Failed to reset cmdlist for white texture");
    }
    ComPtr<ID3D12Resource> up;
    if (!UploadRgbaTexture(1, 1, reinterpret_cast<const u8*>(&white_px), fallback_white_tex_, up)) {
      cmd_list_->Close();
      return rex::Err(rex::ErrorCategory::kRuntime, "Failed to upload overlay fallback texture");
    }
    cmd_list_->Close();
    {
      std::lock_guard<std::mutex> ql(queue_mutex_);
      ID3D12CommandList* lists[] = {cmd_list_.Get()};
      queue_->ExecuteCommandLists(1, lists);
    }
    WaitForGpuIdle();
    WriteTextureSrv(0, fallback_white_tex_.Get());
    return {};
  }

  bool UploadRgbaTexture(u32 w, u32 h, const u8* rgba, ComPtr<ID3D12Resource>& out_tex,
                         ComPtr<ID3D12Resource>& out_upload) {
    D3D12_HEAP_PROPERTIES hp_def{};
    hp_def.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = w;
    td.Height = h;
    td.DepthOrArraySize = 1;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    if (FAILED(device_->CreateCommittedResource(&hp_def, D3D12_HEAP_FLAG_NONE, &td,
                                                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                IID_PPV_ARGS(&out_tex)))) {
      return false;
    }

    const UINT row_pitch = (w * 4u + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) &
                           ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
    const size_t up_size = static_cast<size_t>(row_pitch) * h;
    D3D12_HEAP_PROPERTIES hp_up{};
    hp_up.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC ud{};
    ud.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    ud.Width = up_size;
    ud.Height = 1;
    ud.DepthOrArraySize = 1;
    ud.MipLevels = 1;
    ud.SampleDesc.Count = 1;
    ud.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device_->CreateCommittedResource(&hp_up, D3D12_HEAP_FLAG_NONE, &ud,
                                                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                IID_PPV_ARGS(&out_upload)))) {
      out_tex.Reset();
      return false;
    }

    void* dst = nullptr;
    D3D12_RANGE no_read{0, 0};
    if (FAILED(out_upload->Map(0, &no_read, &dst))) {
      out_tex.Reset();
      out_upload.Reset();
      return false;
    }
    auto* dst_b = static_cast<u8*>(dst);
    for (u32 y = 0; y < h; ++y) {
      std::memcpy(dst_b + static_cast<size_t>(y) * row_pitch,
                  rgba + static_cast<size_t>(y) * w * 4u, static_cast<size_t>(w) * 4u);
    }
    out_upload->Unmap(0, nullptr);

    D3D12_TEXTURE_COPY_LOCATION copy_dst{};
    copy_dst.pResource = out_tex.Get();
    copy_dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION copy_src{};
    copy_src.pResource = out_upload.Get();
    copy_src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    copy_src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    copy_src.PlacedFootprint.Footprint.Width = w;
    copy_src.PlacedFootprint.Footprint.Height = h;
    copy_src.PlacedFootprint.Footprint.Depth = 1;
    copy_src.PlacedFootprint.Footprint.RowPitch = row_pitch;
    cmd_list_->CopyTextureRegion(&copy_dst, 0, 0, 0, &copy_src, nullptr);

    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = out_tex.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    cmd_list_->ResourceBarrier(1, &b);
    return true;
  }

  void UpdateOverlayTextures(ImDrawData& draw_data, u64 retire_fence) {
    if (!draw_data.Textures) return;
    for (ImTextureData* tex : *draw_data.Textures) {
      if (!tex) continue;
      switch (tex->Status) {
        case ImTextureStatus_WantCreate:
        case ImTextureStatus_WantUpdates: {
          const u32 w = static_cast<u32>(tex->Width);
          const u32 h = static_cast<u32>(tex->Height);
          if (!tex->Pixels || w == 0 || h == 0) break;

          std::vector<u8> expanded;
          const u8* rgba = static_cast<const u8*>(tex->GetPixels());
          if (tex->Format == ImTextureFormat_Alpha8) {
            expanded.resize(static_cast<size_t>(w) * h * 4u);
            for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
              expanded[i * 4 + 0] = 0xFF;
              expanded[i * 4 + 1] = 0xFF;
              expanded[i * 4 + 2] = 0xFF;
              expanded[i * 4 + 3] = rgba[i];
            }
            rgba = expanded.data();
          }

          auto it = overlay_textures_.find(tex);
          u32 slot = UINT32_MAX;
          if (it != overlay_textures_.end()) {
            retired_.push_back({retire_fence, std::move(it->second.texture), UINT32_MAX});
            slot = it->second.srv_slot;
          } else if (!free_srv_slots_.empty()) {
            slot = free_srv_slots_.back();
            free_srv_slots_.pop_back();
          }
          if (slot == UINT32_MAX) break;

          ComPtr<ID3D12Resource> gpu_tex, up_buf;
          if (!UploadRgbaTexture(w, h, rgba, gpu_tex, up_buf)) {
            if (it == overlay_textures_.end()) free_srv_slots_.push_back(slot);
            break;
          }
          WriteTextureSrv(slot, gpu_tex.Get());
          overlay_textures_[tex] = OverlayTextureSlot{std::move(gpu_tex), slot, w, h};
          retired_.push_back({retire_fence, std::move(up_buf), UINT32_MAX});
          tex->SetTexID(static_cast<ImTextureID>(slot + 1u));
          tex->SetStatus(ImTextureStatus_OK);
          break;
        }
        case ImTextureStatus_WantDestroy: {
          auto it = overlay_textures_.find(tex);
          if (it != overlay_textures_.end()) {
            retired_.push_back({retire_fence, std::move(it->second.texture), it->second.srv_slot});
            overlay_textures_.erase(it);
          }
          tex->SetTexID(ImTextureID_Invalid);
          tex->SetStatus(ImTextureStatus_Destroyed);
          break;
        }
        default:
          break;
      }
    }
  }

  bool initialized_ = false;
  bool tearing_supported_ = false;
  bool surface_valid_ = false;
  bool in_present_ = false;
  HWND hwnd_ = nullptr;
  u32 surface_w_ = 1280;
  u32 surface_h_ = 720;
  std::string adapter_name_;
  u64 adapter_vram_mb_ = 0;

  ComPtr<IDXGIFactory6> factory_;
  ComPtr<ID3D12Device> device_;
  ComPtr<ID3D12InfoQueue> info_queue_;
  ComPtr<ID3D12CommandQueue> queue_;
  std::mutex queue_mutex_;
  ComPtr<IDXGISwapChain4> swapchain_;
  ComPtr<ID3D12DescriptorHeap> rtv_heap_;
  ComPtr<ID3D12DescriptorHeap> srv_heap_;
  UINT rtv_inc_ = 0;
  UINT srv_inc_ = 0;
  ComPtr<ID3D12GraphicsCommandList> cmd_list_;
  ComPtr<ID3D12Fence> fence_;
  HANDLE fence_event_ = nullptr;
  u64 next_fence_value_ = 1;
  u32 frame_idx_ = 0;
  std::array<FrameResources, kFrameCount> frames_{};

  ComPtr<ID3D12RootSignature> ov_root_sig_;
  ComPtr<ID3D12PipelineState> ov_pso_;
  ComPtr<ID3D12Resource> fallback_white_tex_;
  std::vector<u32> free_srv_slots_;
  std::unordered_map<ImTextureData*, OverlayTextureSlot> overlay_textures_;
  std::deque<RetiredResource> retired_;

  rex::TitleInfo title_info_{};
  rex::IPhysicalMemory* memory_ = nullptr;
  rex::IPhysicalWriteWatch* write_watch_ = nullptr;
  rex::IGuestInterrupts* interrupts_ = nullptr;
  N09Pm4Processor pm4_;

  std::atomic<bool> vsync_running_{false};
  rex::ScopeGuard vsync_thread_;
  std::mutex frame_mutex_;
  std::condition_variable frame_cv_;
  u64 swap_seq_ = 0;
  u64 last_presented_seq_ = 0;

  std::atomic<u64> present_count_{0};
  std::atomic<u32> present_fail_count_{0};
  std::atomic<u64> vblank_count_{0};
  std::atomic<u64> overlay_draws_{0};
};

}  // namespace

std::unique_ptr<rex::IDriver> CreateN09D3D12Driver() {
  return std::make_unique<N09D3D12Driver>();
}

}  // namespace n09::native_gpu

#endif  // defined(_WIN32)
