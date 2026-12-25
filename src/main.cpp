// nascar09 - ReXGlue Recompiled Project

#include <vector>

#include <rex/app/title_app.h>
#include <rex/logging/log_category.h>

#include "generated/default/nascar09_init.h"
#include "n09_settings.h"

class Nascar09App : public rex::app::TitleApp {
 public:
  Nascar09App() : TitleApp("nascar09", GetRecompiledModule()) {
    settings_.BindAtomics(setting_guards_);
  }

 protected:
  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    REXLOG_INFO(
        "[N09] Phase 2 native hooks: crt_math={} inflate={} vp6={} rwac_dsp={}",
        n09::g_native_crt_math.load(std::memory_order_relaxed),
        n09::g_native_inflate.load(std::memory_order_relaxed),
        n09::g_native_vp6.load(std::memory_order_relaxed),
        n09::g_native_rwac_dsp.load(std::memory_order_relaxed));
    return TitleApp::OnTitleLaunch(title);
  }

  void OnTitleUnload(rex::kernel::TitleRuntime& title) override {
    n09::LogIoStats();
    n09::LogVideoStats();
    n09::LogAudioDspStats();
    TitleApp::OnTitleUnload(title);
  }

 private:
  n09::N09Settings settings_;
  std::vector<rex::ScopeGuard> setting_guards_;
};

REX_TITLE_APP(Nascar09App)
