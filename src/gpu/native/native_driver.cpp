// nascar09 - Phase 5: Pluggable Native Graphics Driver (Plume D3D12 / Vulkan)

#include "gpu/native/native_driver.h"
#include "gpu/native/native_renderer.h"
#include "gpu/native/imgui_overlay.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

#include <rex/driver_module.h>
#include <rex/gpu/xenos_graphics_driver.h>
#include <rex/logging/log_category.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#include "plume_d3d12.h"
#endif
#include "plume_vulkan.h"

namespace n09::gpu {
namespace {

constexpr rex::u32 kFramesInFlight = 3;
constexpr rex::u32 kRegCpRbRptrAddr = 0x01C3u;
constexpr rex::u32 kRegCpRbRptr = 0x01C4u;
constexpr rex::u32 kRegCpRbWptr = 0x01C5u;

std::atomic<bool> g_native_active{false};
std::atomic<bool> g_native_ever_active{false};
std::atomic<rex::u64> g_guest_swaps{0};
std::atomic<rex::u64> g_presented_frames{0};

std::mutex g_frame_mutex;
std::condition_variable g_frame_cv;
bool g_frame_ready = false;

void SignalGuestFrame() noexcept {
  g_guest_swaps.fetch_add(1, std::memory_order_relaxed);
  {
    std::lock_guard lock(g_frame_mutex);
    g_frame_ready = true;
  }
  g_frame_cv.notify_all();
}

enum class BackendKind {
  kD3D12,
  kVulkan,
};

class NativeGraphicsDriver final : public rex::gpu::IXenosGraphicsDriver {
 public:
  explicit NativeGraphicsDriver(BackendKind backend)
      : backend_(backend),
        name_(backend == BackendKind::kVulkan ? "native-vulkan" : "native") {}

  ~NativeGraphicsDriver() override { Shutdown(); }

  std::string_view GetName() const override { return name_; }

  rex::Result<void> Initialize(rex::IDriverContext&) override {
    g_native_active.store(true, std::memory_order_release);
    g_native_ever_active.store(true, std::memory_order_release);
    REXLOG_INFO("[NATIVE-GPU] Driver '{}' initialized (Stage 5A Plume skeleton)", name_);
    return {};
  }

  void Shutdown() override {
    if (g_native_active.load(std::memory_order_acquire)) {
      REXLOG_INFO("[NATIVE-GPU] Driver '{}' shutting down (guest_swaps={} presented={})", name_,
                  g_guest_swaps.load(std::memory_order_relaxed),
                  g_presented_frames.load(std::memory_order_relaxed));
    }
    ReleasePlume();
    DetachTitle();
    g_native_active.store(false, std::memory_order_release);
  }

  rex::Result<void> SetSurface(const rex::NativeWindow& window) override {
    std::lock_guard lock(gpu_mutex_);
    ReleasePlume();

    if (window.type == rex::NativeWindow::Type::kNone || !window.window) {
      REXLOG_INFO("[NATIVE-GPU] Surface cleared");
      return {};
    }

#ifdef _WIN32
    if (window.type != rex::NativeWindow::Type::kWin32) {
      return std::unexpected(rex::Error{rex::ErrorCategory::kPlatform,
                                        "Native Plume driver expects a Win32 HWND on Windows"});
    }
    plume::RenderWindow plume_win = reinterpret_cast<HWND>(window.window);
#else
    plume::RenderWindow plume_win = {};
#endif

    if (backend_ == BackendKind::kD3D12) {
#ifdef _WIN32
      auto iface = std::make_unique<plume::D3D12Interface>();
      if (!iface->isValid()) {
        return std::unexpected(rex::Error{rex::ErrorCategory::kPlatform,
                                          "Failed to create Plume D3D12Interface"});
      }
      iface_ = std::move(iface);
#else
      return std::unexpected(rex::Error{rex::ErrorCategory::kNotImplemented,
                                        "Plume D3D12 is only available on Windows"});
#endif
    } else {
      auto iface = std::make_unique<plume::VulkanInterface>();
      if (!iface->isValid()) {
        return std::unexpected(rex::Error{rex::ErrorCategory::kPlatform,
                                          "Failed to create Plume VulkanInterface"});
      }
      iface_ = std::move(iface);
    }

    const auto& names = iface_->getDeviceNames();
    const std::string preferred = names.empty() ? std::string{} : names.front();
    device_ = iface_->createDevice(preferred);
    if (!device_) {
      ReleasePlume();
      return std::unexpected(rex::Error{rex::ErrorCategory::kPlatform,
                                        "Failed to create Plume RenderDevice"});
    }
    REXLOG_INFO("[NATIVE-GPU] Plume '{}' device created: '{}'",
                backend_ == BackendKind::kD3D12 ? "D3D12" : "Vulkan",
                device_->getDescription().name);

    queue_ = device_->createCommandQueue(plume::RenderCommandListType::DIRECT);
    if (!queue_) {
      ReleasePlume();
      return std::unexpected(rex::Error{rex::ErrorCategory::kPlatform,
                                        "Failed to create Plume DIRECT command queue"});
    }

    plume::RenderSwapChainDesc sc_desc(plume_win, plume::RenderFormat::B8G8R8A8_UNORM,
                                       kFramesInFlight, false, kFramesInFlight);
    swapchain_ = queue_->createSwapChain(sc_desc);
    if (!swapchain_) {
      ReleasePlume();
      return std::unexpected(rex::Error{rex::ErrorCategory::kPlatform,
                                        "Failed to create Plume RenderSwapChain"});
    }
    swapchain_->setVsyncEnabled(true);
    if (swapchain_->isEmpty() || swapchain_->needsResize()) {
      (void)swapchain_->resize();
    }
    RebuildSwapchainFramebuffers();

    for (rex::u32 i = 0; i < kFramesInFlight; ++i) {
      cmd_lists_[i] = queue_->createCommandList();
      fences_[i] = device_->createCommandFence();
      acquire_sems_[i] = device_->createCommandSemaphore();
      present_sems_[i] = device_->createCommandSemaphore();
      if (!cmd_lists_[i] || !fences_[i] || !acquire_sems_[i] || !present_sems_[i]) {
        ReleasePlume();
        return std::unexpected(rex::Error{rex::ErrorCategory::kPlatform,
                                          "Failed to allocate Plume per-frame sync objects"});
      }
    }

    REXLOG_INFO("[NATIVE-GPU] Swapchain ready: {}x{} ({} buffers)", swapchain_->getWidth(),
                swapchain_->getHeight(), swapchain_->getTextureCount());

    renderer_ = std::make_unique<NativeRenderer>();
    if (!renderer_->Initialize(device_.get(), queue_.get(), &queue_mutex_,
                               backend_ == BackendKind::kVulkan)) {
      REXLOG_WARN("[NATIVE-GPU] NativeRenderer failed to initialize (falling back to clear)");
      renderer_.reset();
    }
    overlay_ = std::make_unique<ImGuiOverlayRenderer>();
    if (!overlay_->Initialize(device_.get(), backend_ == BackendKind::kVulkan, kFramesInFlight)) {
      REXLOG_WARN("[NATIVE-GPU] ImGuiOverlayRenderer failed to initialize");
      overlay_.reset();
    }
    return {};
  }

  rex::Result<void> AttachTitle(const rex::TitleInfo& info, rex::IPhysicalMemory& memory,
                                rex::IPhysicalWriteWatch&,
                                rex::IGuestInterrupts& interrupts) override {
    vblank_thread_.Reset();
    memory_ = &memory;
    interrupts_ = &interrupts;
    rptr_writeback_addr_.store(0, std::memory_order_release);
    rb_wptr_.store(0, std::memory_order_release);
    vblank_ticks_.store(0, std::memory_order_relaxed);

    auto thr_res = interrupts_->StartHostThread(
        "NativeVBlank", [this](std::stop_token st) {
          constexpr auto kPeriod = std::chrono::nanoseconds(16'666'667);  // 60.00 Hz
#ifdef _WIN32
          HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr,
                                                 CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                 TIMER_ALL_ACCESS);
          if (!timer) {
            timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
          }
#endif
          auto next_tick = std::chrono::steady_clock::now() + kPeriod;
          while (!st.stop_requested()) {
            const auto now = std::chrono::steady_clock::now();
            if (next_tick > now) {
              const auto rem_ns =
                  std::chrono::duration_cast<std::chrono::nanoseconds>(next_tick - now).count();
#ifdef _WIN32
              if (timer) {
                LARGE_INTEGER due{};
                due.QuadPart = -std::max<long long>(1, rem_ns / 100);
                if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
                  WaitForSingleObject(timer, INFINITE);
                } else {
                  std::this_thread::sleep_until(next_tick);
                }
              } else {
                std::this_thread::sleep_until(next_tick);
              }
#else
              std::this_thread::sleep_until(next_tick);
#endif
            }
            if (st.stop_requested()) {
              break;
            }
            if (interrupts_) {
              (void)interrupts_->RaiseGraphicsInterrupt(0, 2);
              vblank_ticks_.fetch_add(1, std::memory_order_relaxed);
            }
            next_tick += kPeriod;
            const auto after = std::chrono::steady_clock::now();
            if (after > next_tick + kPeriod) {
              next_tick = after + kPeriod;
            }
          }
#ifdef _WIN32
          if (timer) {
            CloseHandle(timer);
          }
#endif
        });
    if (thr_res) {
      vblank_thread_ = std::move(*thr_res);
    } else {
      REXLOG_WARN("[NATIVE-GPU] Failed to start NativeVBlank thread: {}",
                  thr_res.error().GetDescription());
    }

    REXLOG_INFO("[NATIVE-GPU] Attached title 0x{:08X} ({}x{} @ {:.1f} Hz)", info.title_id,
                info.video_mode.width, info.video_mode.height, info.video_mode.refresh_rate);
    return {};
  }

  void DetachTitle() override {
    vblank_thread_.Reset();
    if (memory_ || interrupts_) {
      REXLOG_INFO("[NATIVE-GPU] Detached title (vblank_ticks={})",
                  vblank_ticks_.load(std::memory_order_relaxed));
    }
    memory_ = nullptr;
    interrupts_ = nullptr;
    rptr_writeback_addr_.store(0, std::memory_order_release);
  }

  rex::gpu::FrameStatus WaitForFrame(rex::u32 timeout_ms) override {
    std::unique_lock lock(g_frame_mutex);
    const bool ready = g_frame_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                           [] { return g_frame_ready; });
    if (ready) {
      g_frame_ready = false;
    }
    return rex::gpu::FrameStatus{ready};
  }

  void ResizeSurface(rex::u32 width, rex::u32 height) override {
    std::lock_guard lock(gpu_mutex_);
    if (!swapchain_ || width == 0 || height == 0) {
      return;
    }
    WaitAllFrames();
    swap_fbs_.clear();
    swapchain_->resize();
    RebuildSwapchainFramebuffers();
  }

  bool BeginPresent() override {
    std::lock_guard lock(gpu_mutex_);
    if (!swapchain_ || swapchain_->isEmpty() || !queue_) {
      return false;
    }
    if (swapchain_->needsResize()) {
      WaitAllFrames();
      swap_fbs_.clear();
      if (!swapchain_->resize()) {
        return false;
      }
      RebuildSwapchainFramebuffers();
    }

    const rex::u32 slot = frame_index_ % kFramesInFlight;
    if (frame_submitted_[slot]) {
      {
        std::lock_guard qlock(queue_mutex_);
        queue_->waitForCommandFence(fences_[slot].get());
      }
      frame_submitted_[slot] = false;
    }

    rex::u32 tex_idx = 0;
    {
      std::lock_guard qlock(queue_mutex_);
      if (!swapchain_->acquireTexture(acquire_sems_[slot].get(), &tex_idx)) {
        return false;
      }
    }
    if (tex_idx >= swap_fbs_.size() || !swap_fbs_[tex_idx]) {
      return false;
    }

    current_slot_ = slot;
    current_tex_idx_ = tex_idx;

    plume::RenderCommandList* cmd = cmd_lists_[slot].get();
    plume::RenderTexture* bb = swapchain_->getTexture(tex_idx);
    cmd->begin();
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(bb, plume::RenderTextureLayout::COLOR_WRITE));
    cmd->setFramebuffer(swap_fbs_[tex_idx].get());
    cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, static_cast<float>(swapchain_->getWidth()),
                                            static_cast<float>(swapchain_->getHeight())));
    cmd->setScissors(plume::RenderRect(0, 0, static_cast<int32_t>(swapchain_->getWidth()),
                                       static_cast<int32_t>(swapchain_->getHeight())));
    // Fallback clear if no guest frame has been rendered yet; otherwise blit offscreen RT.
    if (renderer_ && renderer_->HasRenderedFrame()) {
      cmd->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 1.0f));
      renderer_->BlitToSwapchain(cmd, swapchain_->getWidth(), swapchain_->getHeight());
    } else {
      cmd->clearColor(0, plume::RenderColor(0.07f, 0.11f, 0.18f, 1.0f));
    }
    return true;
  }

  void RenderOverlays(ImDrawData& draw_data) override {
    std::lock_guard lock(gpu_mutex_);
    if (!overlay_ || !swapchain_ || swapchain_->isEmpty() ||
        current_tex_idx_ >= swap_fbs_.size() || !swap_fbs_[current_tex_idx_]) {
      return;
    }
    overlay_->Render(cmd_lists_[current_slot_].get(), swap_fbs_[current_tex_idx_].get(),
                     current_slot_, swapchain_->getWidth(), swapchain_->getHeight(), draw_data);
  }

  void EndPresent() override {
    std::lock_guard lock(gpu_mutex_);
    if (!swapchain_ || !queue_) {
      return;
    }
    const rex::u32 slot = current_slot_;
    const rex::u32 tex_idx = current_tex_idx_;
    plume::RenderCommandList* cmd = cmd_lists_[slot].get();
    plume::RenderTexture* bb = swapchain_->getTexture(tex_idx);
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(bb, plume::RenderTextureLayout::PRESENT));
    cmd->end();

    const plume::RenderCommandList* list_ptr = cmd;
    plume::RenderCommandSemaphore* wait_sem = acquire_sems_[slot].get();
    plume::RenderCommandSemaphore* sig_sem = present_sems_[slot].get();
    {
      std::lock_guard qlock(queue_mutex_);
      queue_->executeCommandLists(&list_ptr, 1, &wait_sem, 1, &sig_sem, 1, fences_[slot].get());
      frame_submitted_[slot] = true;
      swapchain_->present(tex_idx, &sig_sem, 1);
    }

    ++frame_index_;
    g_presented_frames.fetch_add(1, std::memory_order_relaxed);
  }

  // Minimal IXenosGraphicsDriver stubs so guest Vd* / ring-buffer calls complete cleanly.
  void InitializeRingBuffer(rex::u32, rex::u32) override {
    rb_wptr_.store(0, std::memory_order_release);
  }

  void EnableReadPointerWriteBack(rex::u32 address, rex::u32) override {
    rptr_writeback_addr_.store(address, std::memory_order_release);
    WriteBackReadPointer(rb_wptr_.load(std::memory_order_acquire));
  }

  rex::u32 ReadRegister(rex::u32 index) override {
    if (index == kRegCpRbRptr || index == kRegCpRbWptr) {
      return rb_wptr_.load(std::memory_order_acquire);
    }
    if (index == kRegCpRbRptrAddr) {
      return rptr_writeback_addr_.load(std::memory_order_acquire);
    }
    return 0;
  }

  void WriteRegister(rex::u32 index, rex::u32 value) override {
    if (index == kRegCpRbWptr) {
      rb_wptr_.store(value, std::memory_order_release);
      WriteBackReadPointer(value);
    } else if (index == kRegCpRbRptrAddr) {
      rptr_writeback_addr_.store(value, std::memory_order_release);
    }
  }

 private:
  void WriteBackReadPointer(rex::u32 value) {
    const rex::u32 addr = rptr_writeback_addr_.load(std::memory_order_acquire);
    if (memory_ && addr != 0) {
      (void)memory_->StoreRelease32(addr, value);
    }
  }

  void RebuildSwapchainFramebuffers() {
    swap_fbs_.clear();
    if (!device_ || !swapchain_ || swapchain_->isEmpty()) {
      return;
    }
    const rex::u32 count = swapchain_->getTextureCount();
    swap_fbs_.reserve(count);
    for (rex::u32 i = 0; i < count; ++i) {
      const plume::RenderTexture* tex = swapchain_->getTexture(i);
      plume::RenderFramebufferDesc fb_desc(&tex, 1);
      swap_fbs_.push_back(device_->createFramebuffer(fb_desc));
    }
  }

  void WaitAllFrames() {
    if (!queue_) {
      return;
    }
    for (rex::u32 i = 0; i < kFramesInFlight; ++i) {
      if (frame_submitted_[i] && fences_[i]) {
        std::lock_guard qlock(queue_mutex_);
        queue_->waitForCommandFence(fences_[i].get());
        frame_submitted_[i] = false;
      }
    }
  }

  void ReleasePlume() {
    WaitAllFrames();
    if (overlay_) {
      overlay_->Shutdown();
      overlay_.reset();
    }
    if (renderer_) {
      renderer_->Shutdown();
      renderer_.reset();
    }
    swap_fbs_.clear();
    for (rex::u32 i = 0; i < kFramesInFlight; ++i) {
      cmd_lists_[i].reset();
      fences_[i].reset();
      acquire_sems_[i].reset();
      present_sems_[i].reset();
      frame_submitted_[i] = false;
    }
    swapchain_.reset();
    queue_.reset();
    device_.reset();
    iface_.reset();
    frame_index_ = 0;
  }

  BackendKind backend_;
  std::string_view name_;
  std::mutex gpu_mutex_;
  std::mutex queue_mutex_;  // Leaf mutex: strictly gpu_mutex_ -> queue_mutex_ or renderer::mutex_ -> queue_mutex_

  std::unique_ptr<plume::RenderInterface> iface_;
  std::unique_ptr<plume::RenderDevice> device_;
  std::unique_ptr<plume::RenderCommandQueue> queue_;
  std::unique_ptr<plume::RenderSwapChain> swapchain_;
  std::unique_ptr<NativeRenderer> renderer_;
  std::unique_ptr<ImGuiOverlayRenderer> overlay_;
  std::vector<std::unique_ptr<plume::RenderFramebuffer>> swap_fbs_;
  std::unique_ptr<plume::RenderCommandList> cmd_lists_[kFramesInFlight];
  std::unique_ptr<plume::RenderCommandFence> fences_[kFramesInFlight];
  std::unique_ptr<plume::RenderCommandSemaphore> acquire_sems_[kFramesInFlight];
  std::unique_ptr<plume::RenderCommandSemaphore> present_sems_[kFramesInFlight];
  bool frame_submitted_[kFramesInFlight]{};
  rex::u32 frame_index_ = 0;
  rex::u32 current_slot_ = 0;
  rex::u32 current_tex_idx_ = 0;

  rex::IPhysicalMemory* memory_ = nullptr;
  rex::IGuestInterrupts* interrupts_ = nullptr;
  rex::ScopeGuard vblank_thread_;
  std::atomic<rex::u64> vblank_ticks_{0};
  std::atomic<rex::u32> rptr_writeback_addr_{0};
  std::atomic<rex::u32> rb_wptr_{0};
};

std::unique_ptr<rex::IDriver> CreateNativeD3D12Driver() {
#ifdef _WIN32
  return std::make_unique<NativeGraphicsDriver>(BackendKind::kD3D12);
#else
  return std::make_unique<NativeGraphicsDriver>(BackendKind::kVulkan);
#endif
}

std::unique_ptr<rex::IDriver> CreateNativeVulkanDriver() {
  return std::make_unique<NativeGraphicsDriver>(BackendKind::kVulkan);
}

class NativeGraphicsDriverModule final : public rex::Module, public rex::IDriverModule {
 public:
  REX_MODULE_NAME("nascar09-native-gpu")
  REX_SERVES(rex::IDriverModule)

  std::span<const rex::DriverRegistration> GetDrivers() const override {
    static const rex::DriverRegistration kDrivers[] = {
        {rex::DriverType::kGraphics, "native", rex::GraphicsFamily::kXenos,
         &CreateNativeD3D12Driver},
        {rex::DriverType::kGraphics, "native-vulkan", rex::GraphicsFamily::kXenos,
         &CreateNativeVulkanDriver},
    };
    return kDrivers;
  }
};

NativeGraphicsDriverModule g_driver_module;

}  // namespace

bool IsNativeRendererActive() noexcept {
  return g_native_active.load(std::memory_order_relaxed);
}

rex::IModule* GetNativeGraphicsDriverModule() {
  return &g_driver_module;
}

void NotifyNativeGuestSwap() noexcept {
  SignalGuestFrame();
}

}  // namespace n09::gpu
