// nascar09 - Phase 1: Native Direct3D 12 Graphics Driver factory

#pragma once

#include <memory>

namespace rex {
class IDriver;
}

namespace n09::native_gpu {

std::unique_ptr<rex::IDriver> CreateN09D3D12Driver();

}  // namespace n09::native_gpu
