// nascar09 - Phase 1: In-process ReXGlue IDriverModule for n09_d3d12

#pragma once

namespace rex {
class IModule;
}

namespace n09 {

rex::IModule* GetN09NativeGraphicsModule();

}  // namespace n09
