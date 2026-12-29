// nascar09 - ReXGlue Recompiled Project

#include <filesystem>
#include <string>
#include <vector>

#include <rex/app/title_app.h>
#include <rex/filesystem/file_system.h>
#include <rex/filesystem/mount.h>
#include <rex/logging/log_category.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>

#include "generated/default/nascar09_init.h"
#include "gpu/native/n09_native_module.h"
#include "gpu/nvapi_profile.h"
#include "gpu/shader_precompile.h"
#include "n09_settings.h"

#ifdef _WIN32
#include <windows.h>
#include <dxgi.h>
#include <d3d12.h>

// Note: NvOptimusEnablement and AmdPowerXpressRequestHighPerformance are
// already exported by ReXGlue's generated nascar09_optimus.cpp.
#endif

class Nascar09App : public rex::app::TitleApp {
 public:
  Nascar09App() : TitleApp("nascar09", GetRecompiledModule()) {
#ifdef _WIN32
    // Keep static PE imports for dxgi.dll and d3d12.dll alive without calling
    // them so overlays (NVIDIA Overlay / FrameView, Discord, RTSS, OBS, Game
    // Bar) attach at process load time before ReXGlue creates the swapchain.
    if (volatile bool anchor = false; anchor) {
      IDXGIFactory1* fac = nullptr;
      (void)CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac));
      (void)D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr);
    }
#endif
    nvapi_drs_result_ = n09::EnsureNvidiaDrsProfile();
    settings_.BindAtomics(setting_guards_);
  }

  ~Nascar09App() override {
    if (settings_registered_) {
      REX_SETTINGS().Unregister(settings_);
    }
  }

 protected:
  void OnRegisterModules(std::vector<rex::IModule*>& modules) override {
    TitleApp::OnRegisterModules(modules);
    modules.push_back(n09::GetN09NativeGraphicsModule());
  }

  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    auto res = TitleApp::OnConfigure(settings);
    if (!res) return res;
    if (!settings_registered_) {
      if (auto reg = settings.Register(settings_); !reg) return reg;
      settings_registered_ = true;
    }
    (void)settings.SetText(rex::SettingLayer::kTitle, "ui.title", "NASCAR 09");
    (void)settings.SetText(rex::SettingLayer::kTitle, "gpu.d3d12.render_target_path", "rtv");
    (void)settings.SetText(rex::SettingLayer::kTitle, "gpu.xenos.readback_resolve", "full");
    (void)settings.SetText(rex::SettingLayer::kTitle, "gpu.xenos.readback_resolve_format", "36");
    return {};
  }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    const std::filesystem::path cache_dir = REX_PATHS().user_root.Get() / "cache_partition";
    std::error_code ec;
    std::filesystem::create_directories(cache_dir, ec);
    if (ec) {
      REXLOG_WARN("[N09] Failed to create cache partition dir '{}': {}", cache_dir.string(),
                  ec.message());
    }

    auto& fs = title.GetFileSystem();
    if (!fs.FindLink("cache:").has_value()) {
      rex::filesystem::MountEntry cache_mount{};
      cache_mount.path = "\\Device\\Cache";
      cache_mount.type = rex::filesystem::ProviderType::kHostDirectory;
      cache_mount.source = cache_dir;
      cache_mount.flags = rex::filesystem::MountFlags::kWritable;
      if (auto mr = fs.Mount(cache_mount); !mr) {
        REXLOG_WARN("[N09] Failed to mount \\Device\\Cache at '{}': {}", cache_dir.string(),
                    mr.error().GetDescription());
      }
      if (auto lr = fs.Link("cache:", "\\Device\\Cache"); !lr) {
        REXLOG_WARN("[N09] Failed to link cache: -> \\Device\\Cache: {}",
                    lr.error().GetDescription());
      } else {
        REXLOG_INFO("[N09] Mounted writable cache: -> '{}'", cache_dir.string());
      }
    }

    n09::SetQuitCallback([this]() { this->RequestShutdown(); });
    REXLOG_INFO("[N09] NVAPI DRS profile: {} (rc={})", nvapi_drs_result_.detail,
                nvapi_drs_result_.nvapi_status);
    std::string active_driver;
    if (auto drv = REX_SETTINGS().Find("gpu.driver"); drv && *drv) {
      active_driver = (*drv)->GetText();
    }
    if (active_driver == "n09_d3d12") {
      REXLOG_INFO("[N09] Native D3D12 driver active — skipping Xenos shader precompile cache");
    } else {
      n09::PrepareShaderPrecompileCache(title);
    }

    if (n09::g_aspect_ratio_auto.load(std::memory_order_relaxed)) {
      f32 resolved = 0.0f;
      if (auto ui_ar = REX_SETTINGS().Find("ui.aspect_ratio"); ui_ar && *ui_ar) {
        const std::string text = (*ui_ar)->GetText();
        if (!n09::EqualsIgnoreCase(text, "stretch") && !n09::EqualsIgnoreCase(text, "16:9")) {
          resolved = n09::ParseFixedAspectRatio(text);
        }
      }
      n09::g_aspect_ratio_override.store(resolved, std::memory_order_relaxed);
    }

    REXLOG_INFO(
        "[N09] Phase 2 native hooks: crt_math={} inflate={} vp6={} rwac_dsp={}",
        n09::g_native_crt_math.load(std::memory_order_relaxed),
        n09::g_native_inflate.load(std::memory_order_relaxed),
        n09::g_native_vp6.load(std::memory_order_relaxed),
        n09::g_native_rwac_dsp.load(std::memory_order_relaxed));
    REXLOG_INFO(
        "[N09] Stage 3B threading: spin_pauses={} smart_frame_wait={} native_threading={} "
        "native_job_sync={} hdr_lum_stabilize={} targeted_hdr_readback={} render_fps={} "
        "ui_60fps={}",
        n09::g_spin_pauses.load(std::memory_order_relaxed),
        n09::g_smart_frame_wait.load(std::memory_order_relaxed),
        n09::g_native_threading.load(std::memory_order_relaxed),
        n09::g_native_job_sync.load(std::memory_order_relaxed),
        n09::g_hdr_lum_stabilize.load(std::memory_order_relaxed),
        n09::g_targeted_hdr_readback.load(std::memory_order_relaxed),
        n09::g_render_fps.load(std::memory_order_relaxed),
        n09::g_ui_60fps.load(std::memory_order_relaxed));
    REXLOG_INFO(
        "[N09] PC QoL: apt_quit_menu={} shader_precompile={} aspect_ratio={} (override={:.4f}) "
        "input_preset={} force_wheel={} profile_name='{}'",
        n09::g_apt_quit_menu.load(std::memory_order_relaxed),
        n09::g_shader_precompile.load(std::memory_order_relaxed),
        settings_.aspect_ratio.Get(),
        n09::g_aspect_ratio_override.load(std::memory_order_relaxed),
        n09::InputPresetName(
            static_cast<n09::InputPreset>(n09::g_input_preset.load(std::memory_order_relaxed))),
        n09::g_force_wheel_mode.load(std::memory_order_relaxed),
        n09::GetProfileName());

    {
      std::string batch;
      int count = 0;
      for (const rex::SettingBase* s : REX_SETTINGS().Enumerate()) {
        if (!s) continue;
        const std::string& name = s->GetName();
        if (!name.starts_with("gpu.")) continue;
        const std::string val = s->GetText();
        const std::string def = s->GetDefaultText();
        if (!batch.empty()) batch += "  ";
        batch += name;
        batch += '=';
        batch += val;
        if (val != def) {
          batch += " (default=";
          batch += def;
          batch += ')';
        }
        if (++count == 6) {
          REXLOG_INFO("[N09] GPU settings: {}", batch);
          batch.clear();
          count = 0;
        }
      }
      if (!batch.empty()) {
        REXLOG_INFO("[N09] GPU settings: {}", batch);
      }
    }

    return TitleApp::OnTitleLaunch(title);
  }

  void OnTitleUnload(rex::kernel::TitleRuntime& title) override {
    n09::SetQuitCallback({});
    n09::LogIoStats();
    n09::LogVideoStats();
    n09::LogAudioDspStats();
    n09::LogThreadingStats();
    n09::LogGraphicsStats();
    n09::LogInputStats();
    n09::LogProfileStats();
    n09::LogAiStats();
    TitleApp::OnTitleUnload(title);
  }

 private:
  n09::N09Settings settings_;
  n09::NvDrsRegisterResult nvapi_drs_result_{};
  bool settings_registered_ = false;
  std::vector<rex::ScopeGuard> setting_guards_;
};

REX_TITLE_APP(Nascar09App)
