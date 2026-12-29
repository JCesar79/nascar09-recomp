// nascar09 - Phase 1: In-process ReXGlue IDriverModule registering gpu.driver = "n09_d3d12"

#include "gpu/native/n09_native_module.h"
#include "gpu/native/n09_d3d12_driver.h"

#include <array>

#include <rex/driver_module.h>

namespace n09 {
namespace {

constexpr std::array<rex::DriverRegistration, 1> kN09NativeDrivers = {
    rex::DriverRegistration{
        rex::DriverType::kGraphics,
        "n09_d3d12",
        rex::GraphicsFamily::kXenos,
        &n09::native_gpu::CreateN09D3D12Driver,
    },
};

class N09NativeGraphicsModule final : public rex::Module, public rex::IDriverModule {
 public:
  REX_MODULE_NAME("rexgpu-xenos-n09-d3d12")
  REX_SERVES(rex::IDriverModule)

  std::span<const rex::DriverRegistration> GetDrivers() const override {
    return kN09NativeDrivers;
  }
};

N09NativeGraphicsModule g_n09_native_graphics_module;

}  // namespace

rex::IModule* GetN09NativeGraphicsModule() {
  return &g_n09_native_graphics_module;
}

}  // namespace n09
