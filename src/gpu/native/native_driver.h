// nascar09 - Phase 5: Pluggable Native Graphics Driver (Plume D3D12 / Vulkan)

#pragma once

#include <rex/module.h>

namespace n09::gpu {

// Fast lock-free check used by D3D9 hooks and WaitOnGpu.
bool IsNativeRendererActive() noexcept;

// Returns the static driver module serving "native" (Plume D3D12 on Windows,
// Vulkan elsewhere) and "native-vulkan" (Plume Vulkan).
rex::IModule* GetNativeGraphicsDriverModule();

// Called by the D3D9 Swap hook when native rendering is active.
void NotifyNativeGuestSwap() noexcept;

}  // namespace n09::gpu
