// nascar09 - Phase 5B-2B: ImGui Overlay Renderer Bridge (Plume D3D12 + Vulkan)
// Supports Dear ImGui 1.92 ImTextureData dynamic texture updates.

#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include <rex/types.h>

#include "plume_render_interface.h"

struct ImDrawData;

namespace n09::gpu {

class ImGuiOverlayRenderer {
 public:
  ImGuiOverlayRenderer() = default;
  ~ImGuiOverlayRenderer();

  ImGuiOverlayRenderer(const ImGuiOverlayRenderer&) = delete;
  ImGuiOverlayRenderer& operator=(const ImGuiOverlayRenderer&) = delete;

  bool Initialize(plume::RenderDevice* device, bool is_vulkan, rex::u32 frames_in_flight);
  void Shutdown();

  // Draws ImGui overlays directly into the active swapchain framebuffer.
  // Re-binds swap_fb automatically on Vulkan if any ImTextureData uploads occurred.
  void Render(plume::RenderCommandList* cmd, const plume::RenderFramebuffer* swap_fb,
              rex::u32 frame_slot, rex::u32 fb_w, rex::u32 fb_h, ImDrawData& draw_data);

 private:
  static constexpr rex::u64 kUploadRingBytes = 4ull * 1024ull * 1024ull;

  struct OverlayTex {
    std::unique_ptr<plume::RenderTexture> tex;
    std::unique_ptr<plume::RenderDescriptorSet> set;
    plume::RenderTextureLayout layout = plume::RenderTextureLayout::UNKNOWN;
    int width = 0;
    int height = 0;
  };

  struct UploadAlloc {
    void* cpu = nullptr;
    rex::u64 offset = 0;
    const plume::RenderBuffer* buffer = nullptr;
  };

  UploadAlloc AllocUpload(rex::u32 slot, rex::u64& cursor, rex::u64 bytes, rex::u64 align);

  plume::RenderDevice* device_ = nullptr;
  bool is_vulkan_ = false;
  bool initialized_ = false;
  rex::u32 frames_in_flight_ = 0;

  std::unique_ptr<plume::RenderPipelineLayout> layout_;
  std::unique_ptr<plume::RenderDescriptorSet> samp_set_;
  plume::RenderDescriptorSetDesc tex_set_desc_{};
  plume::RenderDescriptorRange tex_range_{};
  std::unique_ptr<plume::RenderSampler> sampler_;
  std::unique_ptr<plume::RenderShader> vs_;
  std::unique_ptr<plume::RenderShader> ps_;
  std::unique_ptr<plume::RenderPipeline> pso_;

  std::vector<std::unique_ptr<plume::RenderBuffer>> upload_rings_;
  std::vector<void*> upload_ptrs_;
  std::vector<std::vector<std::unique_ptr<OverlayTex>>> retired_;

  std::unordered_map<rex::u64, std::unique_ptr<OverlayTex>> textures_;
  rex::u64 next_tex_id_ = 1;
};

}  // namespace n09::gpu
