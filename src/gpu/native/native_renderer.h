// nascar09 - Phase 5B-2A: Native Plume Renderer (D3D12 + Vulkan)
// Consumes ReXGlue's precompiled rex::xenos::ShaderCache (DXIL / SPIR-V) directly.

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/types.h>
#include <rex/xenos/shader_cache.h>

#include "plume_render_interface.h"

namespace n09::gpu {

struct NativeDrawParams {
  rex::u32 dev_va = 0;
  rex::u32 prim_type = 0;
  rex::i32 base_vertex = 0;
  rex::u32 start_vertex = 0;
  rex::u32 vertex_count = 0;
  rex::u32 start_index = 0;
  rex::u32 index_count = 0;
  rex::u32 up_data_va = 0;
  rex::u32 up_stride = 0;
};

// Marks a guest texture's 4 KB physical page base as freshly written by CPU (e.g. VP6 Y/U/V).
void MarkGuestTextureDirty(rex::u32 guest_va) noexcept;

class NativeRenderer {
 public:
  NativeRenderer() = default;
  ~NativeRenderer();

  NativeRenderer(const NativeRenderer&) = delete;
  NativeRenderer& operator=(const NativeRenderer&) = delete;

  // queue_mutex must be a leaf mutex acquired only around queue_/swapchain_ calls.
  bool Initialize(plume::RenderDevice* device, plume::RenderCommandQueue* queue,
                  std::mutex* queue_mutex, bool is_vulkan);
  void Shutdown();

  bool IsInitialized() const noexcept { return initialized_; }
  bool HasRenderedFrame() const noexcept {
    return has_rendered_frame_.load(std::memory_order_acquire);
  }

  // Called by NativeGraphicsDriver::BeginPresent() under gpu_mutex_ (lock-free w.r.t. mutex_).
  // Draws the latest triple-buffered present_color_ texture onto the swapchain framebuffer.
  void BlitToSwapchain(plume::RenderCommandList* present_cmd, rex::u32 dst_w, rex::u32 dst_h);

  // Guest D3D9 callbacks (invoked from d3d9_hooks.cpp with guest memory base).
  void OnCreateShader(rex::u32 guest_obj_va, rex::u64 hash, bool is_vs);
  void OnClear(rex::u32 dev_va, rex::u32 flags, const float rgba[4], float z, rex::u32 stencil,
               rex::u8* base);
  void OnDraw(const NativeDrawParams& params, rex::u8* base);
  void OnResolve(rex::u32 dev_va, rex::u32 flags, rex::u32 dst_tex_va, rex::u8* base);
  void OnSwap(rex::u32 dev_va, rex::u32 front_tex_va, rex::u8* base);

  void LogStats() const;

 private:
  static constexpr rex::u32 kGuestSlots = 2;
  static constexpr rex::u32 kPresentBuffers = 3;
  static constexpr rex::u32 kOffscreenW = 1280;
  static constexpr rex::u32 kOffscreenH = 720;
  static constexpr rex::u64 kUploadRingBytes = 32ull * 1024ull * 1024ull;

  static constexpr rex::u32 kMaxTex2DSlots = 2048;
  static constexpr rex::u32 kMaxTex3DSlots = 64;
  static constexpr rex::u32 kMaxTexCubeSlots = 128;
  static constexpr rex::u32 kMaxTexArraySlots = 64;
  static constexpr rex::u32 kMaxExact2DSlots = 256;
  static constexpr rex::u32 kMaxExact3DSlots = 32;
  static constexpr rex::u32 kMaxExactCubeSlots = 32;
  static constexpr rex::u32 kMaxExactArraySlots = 32;
  static constexpr rex::u32 kMaxSamplerSlots = 256;
  static constexpr rex::u32 kMaxVbDescSlots = 64;

  struct ShaderKey {
    rex::u64 hash = 0;
    bool is_vs = false;
    bool operator==(const ShaderKey& o) const noexcept { return hash == o.hash && is_vs == o.is_vs; }
  };
  struct ShaderKeyHash {
    size_t operator()(const ShaderKey& k) const noexcept {
      return std::hash<rex::u64>{}(k.hash ^ (k.is_vs ? 0x9E3779B97F4A7C15ull : 0ull));
    }
  };

  struct ShaderRegInfo {
    rex::u64 hash = 0;
    bool is_vs = false;
    rex::u32 vertex_buffer_inputs = 0;
  };

  struct PsoKey {
    rex::u64 vs_hash = 0;
    rex::u64 ps_hash = 0;
    rex::u64 vdecl_hash = 0;
    rex::u32 rb_depth = 0;
    rex::u32 rb_stencil_refmask = 0;
    rex::u32 rb_blend0 = 0;
    rex::u32 color_mask = 0xFu;
    rex::u32 cull_face = 0;
    plume::RenderPrimitiveTopology topology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
    plume::RenderFormat rt_format = plume::RenderFormat::R8G8B8A8_UNORM;
    plume::RenderFormat ds_format = plume::RenderFormat::D32_FLOAT_S8_UINT;
    bool has_ps = true;
    bool operator==(const PsoKey& o) const noexcept;
  };
  struct PsoKeyHash {
    size_t operator()(const PsoKey& k) const noexcept;
  };

  struct CachedTex2D {
    std::unique_ptr<plume::RenderTexture> texture;
    std::unique_ptr<plume::RenderTextureView> view;
    rex::u32 desc_index = 0;
    rex::u32 width = 0;
    rex::u32 height = 0;
    rex::u32 data_format = 0;
    rex::u32 phys_key = 0;
    bool tiled = false;
    bool dynamic_linear = false;
    plume::RenderFormat format = plume::RenderFormat::UNKNOWN;
    plume::RenderTextureLayout layout = plume::RenderTextureLayout::UNKNOWN;
    rex::u64 fingerprint = 0;
    rex::u64 uploaded_gen = 0;
  };

  struct SamplerKey {
    rex::u32 min_filter = 0;
    rex::u32 mag_filter = 0;
    rex::u32 mip_filter = 0;
    rex::u32 clamp_x = 0;
    rex::u32 clamp_y = 0;
    rex::u32 clamp_z = 0;
    rex::u32 border = 0;
    bool operator==(const SamplerKey& o) const noexcept;
  };
  struct SamplerKeyHash {
    size_t operator()(const SamplerKey& k) const noexcept;
  };
  struct CachedSampler {
    std::unique_ptr<plume::RenderSampler> sampler;
    rex::u32 desc_index = 0;
  };

  struct UploadAlloc {
    void* cpu = nullptr;
    rex::u64 offset = 0;
    rex::u64 gpu_addr = 0;
    const plume::RenderBuffer* buffer = nullptr;
  };

  bool CreatePipelineLayouts();
  bool CreateDummyResources();
  bool CreatePresentBlitPipeline();
  bool CreateOffscreenTargets();
  void InitSnapshotConfig();
  void WriteSnapshotPPM(rex::u64 swap_num);
  bool BeginGuestCmdLocked();
  void CopyOffscreenToPresentLocked();
  void SubmitGuestCmdLocked();
  void WaitFenceLocked(plume::RenderCommandFence* fence);
  UploadAlloc AllocUploadLocked(rex::u64 bytes, rex::u64 align);

  plume::RenderShader* GetOrCreateShaderLocked(rex::u64 hash, bool is_vs);
  plume::RenderPipeline* GetOrCreatePsoLocked(
      const PsoKey& key, plume::RenderShader* vs, plume::RenderShader* ps,
      const std::vector<plume::RenderInputElement>& elements,
      const std::vector<plume::RenderInputSlot>& slots);
  rex::u32 GetOrUploadTex2DLocked(rex::u32 tex_va, const rex::u32 fetch_words[6], rex::u8* base);
  rex::u32 GetOrCreateSamplerLocked(const rex::u32 fetch_words[6]);
  void TransitionTextureLocked(plume::RenderCommandList* cmd, plume::RenderTexture* tex,
                               plume::RenderTextureLayout& cur, plume::RenderTextureLayout next);
  bool UploadTextureDataLocked(plume::RenderTexture* tex, plume::RenderTextureLayout& cur_layout,
                               const rex::u32 fetch_words[6], rex::u32 width, rex::u32 height,
                               plume::RenderFormat dst_fmt, rex::u8* base);

  plume::RenderDevice* device_ = nullptr;
  plume::RenderCommandQueue* queue_ = nullptr;
  std::mutex* queue_mutex_ = nullptr;
  bool is_vulkan_ = false;
  bool initialized_ = false;
  std::mutex mutex_;

  // Loaded shader cache payloads
  rex::xenos::ShaderObjects dxil_objects_;
  rex::xenos::ShaderObjects spirv_objects_;

  // Main Xenos pipeline layout & descriptor sets
  std::unique_ptr<plume::RenderPipelineLayout> main_layout_;
  // D3D12: 10 sets (space0..space9). Vulkan: 4 sets (set0..set3).
  std::vector<std::unique_ptr<plume::RenderDescriptorSet>> main_sets_;

  // Present blit pipeline (triple-buffered descriptor sets, immutable after init)
  std::unique_ptr<plume::RenderPipelineLayout> blit_layout_;
  std::unique_ptr<plume::RenderDescriptorSet> blit_tex_sets_[kPresentBuffers];
  std::unique_ptr<plume::RenderDescriptorSet> blit_samp_set_;
  std::unique_ptr<plume::RenderShader> blit_vs_;
  std::unique_ptr<plume::RenderShader> blit_ps_;
  std::unique_ptr<plume::RenderPipeline> blit_pso_;
  std::unique_ptr<plume::RenderSampler> blit_sampler_;

  // Dummy textures / sampler for unused descriptor slots
  std::unique_ptr<plume::RenderTexture> dummy_2d_;
  std::unique_ptr<plume::RenderTextureView> dummy_2d_view_;
  std::unique_ptr<plume::RenderTexture> dummy_3d_;
  std::unique_ptr<plume::RenderTextureView> dummy_3d_view_;
  std::unique_ptr<plume::RenderTexture> dummy_cube_;
  std::unique_ptr<plume::RenderTextureView> dummy_cube_view_;
  std::unique_ptr<plume::RenderTexture> dummy_array_;
  std::unique_ptr<plume::RenderTextureView> dummy_array_view_;
  std::unique_ptr<plume::RenderTexture> dummy_exact_2d_;
  std::unique_ptr<plume::RenderTextureView> dummy_exact_2d_view_;
  std::unique_ptr<plume::RenderTexture> dummy_exact_3d_;
  std::unique_ptr<plume::RenderTextureView> dummy_exact_3d_view_;
  std::unique_ptr<plume::RenderTexture> dummy_exact_cube_;
  std::unique_ptr<plume::RenderTextureView> dummy_exact_cube_view_;
  std::unique_ptr<plume::RenderSampler> default_sampler_;

  // Offscreen guest render targets (1280x720)
  std::unique_ptr<plume::RenderTexture> offscreen_color_;
  std::unique_ptr<plume::RenderTexture> offscreen_depth_;
  std::unique_ptr<plume::RenderFramebuffer> offscreen_fb_;
  plume::RenderTextureLayout offscreen_color_layout_ = plume::RenderTextureLayout::UNKNOWN;
  plume::RenderTextureLayout offscreen_depth_layout_ = plume::RenderTextureLayout::UNKNOWN;

  // Triple-buffered present textures (written on guest swap/resolve, read lock-free by blit)
  std::unique_ptr<plume::RenderTexture> present_color_[kPresentBuffers];
  plume::RenderTextureLayout present_color_layout_[kPresentBuffers]{};
  rex::u32 present_write_idx_ = 0;
  std::atomic<rex::u32> present_read_idx_{0};
  std::atomic<bool> has_rendered_frame_{false};
  bool frame_resolved_ = false;

  // Optional snapshot capture (env: N09_SNAPSHOT_SWAPS, N09_SNAPSHOT_DIR)
  std::unordered_set<rex::u64> snapshot_swaps_;
  std::string snapshot_dir_;
  std::unique_ptr<plume::RenderBuffer> readback_buf_;

  // Resolved texture VA tracking (if game resolves offscreen RT and re-samples it)
  std::unordered_set<rex::u32> resolved_vas_;
  rex::u32 resolved_color_desc_index_ = 0;

  // Per-frame guest recording command lists + upload rings
  std::unique_ptr<plume::RenderCommandList> guest_cmds_[kGuestSlots];
  std::unique_ptr<plume::RenderCommandFence> guest_fences_[kGuestSlots];
  std::unique_ptr<plume::RenderBuffer> upload_rings_[kGuestSlots];
  void* upload_ptrs_[kGuestSlots]{};
  rex::u64 upload_addrs_[kGuestSlots]{};
  bool guest_submitted_[kGuestSlots]{};
  rex::u32 guest_slot_ = 0;
  rex::u64 upload_cursor_ = 0;
  bool cmd_open_ = false;
  bool fb_bound_ = false;

  // Caches
  std::unordered_map<rex::u32, ShaderRegInfo> shader_reg_;
  std::unordered_map<ShaderKey, std::unique_ptr<plume::RenderShader>, ShaderKeyHash> shader_cache_;
  std::unordered_set<ShaderKey, ShaderKeyHash> failed_shaders_;
  std::unordered_map<PsoKey, std::unique_ptr<plume::RenderPipeline>, PsoKeyHash> pso_cache_;
  std::unordered_set<PsoKey, PsoKeyHash> failed_psos_;
  std::unordered_map<rex::u64, CachedTex2D> tex2d_cache_;
  std::unordered_map<SamplerKey, CachedSampler, SamplerKeyHash> sampler_cache_;
  rex::u32 next_tex2d_slot_ = 2;    // 0 = dummy, 1 = offscreen_color_ (for resolved RT sampling)
  rex::u32 next_sampler_slot_ = 1;  // 0 = default_sampler_

  // Counters
  std::atomic<rex::u64> stat_draws_{0};
  std::atomic<rex::u64> stat_skipped_vb_fetch_{0};
  std::atomic<rex::u64> stat_skipped_no_shader_{0};
  std::atomic<rex::u64> stat_skipped_no_pso_{0};
  std::atomic<rex::u64> stat_clears_{0};
  std::atomic<rex::u64> stat_resolves_{0};
  std::atomic<rex::u64> stat_swaps_{0};
  std::atomic<rex::u64> stat_shaders_created_{0};
  std::atomic<rex::u64> stat_psos_created_{0};
  std::atomic<rex::u64> stat_textures_uploaded_{0};
  std::atomic<rex::u64> stat_dynamic_reuploads_{0};
  std::atomic<rex::u64> stat_dirty_reuploads_{0};
  std::atomic<rex::u64> stat_blits_{0};
};

// Global active renderer pointer managed by NativeGraphicsDriver.
NativeRenderer* GetActiveNativeRenderer() noexcept;
void SetActiveNativeRenderer(NativeRenderer* renderer) noexcept;

}  // namespace n09::gpu
