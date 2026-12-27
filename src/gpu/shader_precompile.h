// nascar09 - Stage A: Automatic startup Xenos shader cache & .xpso pre-compilation.

#pragma once

#include <rex/kernel/title_runtime.h>

namespace n09 {

/**
 * Reconstructs missing Xenos shader microcode entries in shareable/45410845.xsh from the user's
 * own qkl_boot.ast and loaded default.xex guest memory (via data/shaders/n09_xsh_recipe.bin),
 * preserves shader entries across D3D12 <-> Vulkan .xsh header version differences, and
 * non-destructively merges all four shipped hash-only .xpso pipeline manifests (RTV, ROV, FBO, FSI).
 */
void PrepareShaderPrecompileCache(rex::kernel::TitleRuntime& title);

}  // namespace n09
