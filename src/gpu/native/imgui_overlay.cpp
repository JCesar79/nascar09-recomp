// nascar09 - Phase 5B-2B: ImGui Overlay Renderer Bridge (Plume D3D12 + Vulkan)

#include "gpu/native/imgui_overlay.h"

#include <algorithm>
#include <cstring>

#include <imgui.h>
#include <rex/logging/log_category.h>

#ifdef N09_HAS_SHADER_CACHE
#include "imgui_overlay_embed.h"
#endif

namespace n09::gpu {
namespace {

inline rex::u64 AlignUpU64(rex::u64 v, rex::u64 a) noexcept {
  return (v + (a - 1ull)) & ~(a - 1ull);
}

inline rex::u32 AlignUpU32(rex::u32 v, rex::u32 a) noexcept {
  return (v + (a - 1u)) & ~(a - 1u);
}

}  // namespace

ImGuiOverlayRenderer::~ImGuiOverlayRenderer() {
  Shutdown();
}

bool ImGuiOverlayRenderer::Initialize(plume::RenderDevice* device, bool is_vulkan,
                                      rex::u32 frames_in_flight) {
  Shutdown();
#ifdef N09_HAS_SHADER_CACHE
  device_ = device;
  is_vulkan_ = is_vulkan;
  frames_in_flight_ = frames_in_flight;
  if (!device_ || frames_in_flight_ == 0) {
    return false;
  }

  tex_range_ = plume::RenderDescriptorRange(plume::RenderDescriptorRangeType::TEXTURE, 0, 1);
  plume::RenderDescriptorRange samp_range(plume::RenderDescriptorRangeType::SAMPLER, 0, 1);
  tex_set_desc_ = {&tex_range_, 1, false, 0};
  plume::RenderDescriptorSetDesc set_descs[] = {
      tex_set_desc_,
      {&samp_range, 1, false, 0},
  };
  plume::RenderPushConstantRange push_range(0, is_vulkan_ ? 0u : 2u, 0, 16,
                                            plume::RenderShaderStageFlag::VERTEX);

  plume::RenderPipelineLayoutDesc layout_desc{};
  layout_desc.pushConstantRanges = &push_range;
  layout_desc.pushConstantRangesCount = 1;
  layout_desc.descriptorSetDescs = set_descs;
  layout_desc.descriptorSetDescsCount = 2;
  layout_desc.allowInputLayout = true;
  layout_ = device_->createPipelineLayout(layout_desc);
  if (!layout_) {
    REXLOG_WARN("[IMGUI-OVERLAY] createPipelineLayout failed");
    Shutdown();
    return false;
  }

  samp_set_ = device_->createDescriptorSet(set_descs[1]);
  plume::RenderSamplerDesc samp_desc{};
  samp_desc.minFilter = plume::RenderFilter::LINEAR;
  samp_desc.magFilter = plume::RenderFilter::LINEAR;
  samp_desc.mipmapMode = plume::RenderMipmapMode::LINEAR;
  samp_desc.addressU = plume::RenderTextureAddressMode::CLAMP;
  samp_desc.addressV = plume::RenderTextureAddressMode::CLAMP;
  samp_desc.addressW = plume::RenderTextureAddressMode::CLAMP;
  sampler_ = device_->createSampler(samp_desc);
  if (!samp_set_ || !sampler_) {
    REXLOG_WARN("[IMGUI-OVERLAY] createSampler/set failed");
    Shutdown();
    return false;
  }
  samp_set_->setSampler(0, sampler_.get());

  if (is_vulkan_) {
    vs_ = device_->createShader(imgui_shaders::kVsSpirv, sizeof(imgui_shaders::kVsSpirv), "VSMain",
                                plume::RenderShaderFormat::SPIRV);
    ps_ = device_->createShader(imgui_shaders::kPsSpirv, sizeof(imgui_shaders::kPsSpirv), "PSMain",
                                plume::RenderShaderFormat::SPIRV);
  } else {
    vs_ = device_->createShader(imgui_shaders::kVsDxil, sizeof(imgui_shaders::kVsDxil), "VSMain",
                                plume::RenderShaderFormat::DXIL);
    ps_ = device_->createShader(imgui_shaders::kPsDxil, sizeof(imgui_shaders::kPsDxil), "PSMain",
                                plume::RenderShaderFormat::DXIL);
  }
  if (!vs_ || !ps_) {
    REXLOG_WARN("[IMGUI-OVERLAY] createShader failed (vs={} ps={})", vs_ != nullptr,
                ps_ != nullptr);
    Shutdown();
    return false;
  }

  plume::RenderInputSlot slot0(0, sizeof(ImDrawVert));
  plume::RenderInputElement elems[] = {
      {"POSITION", 0, 0, plume::RenderFormat::R32G32_FLOAT, 0, offsetof(ImDrawVert, pos)},
      {"TEXCOORD", 0, 1, plume::RenderFormat::R32G32_FLOAT, 0, offsetof(ImDrawVert, uv)},
      {"COLOR", 0, 2, plume::RenderFormat::R8G8B8A8_UNORM, 0, offsetof(ImDrawVert, col)},
  };

  plume::RenderGraphicsPipelineDesc pso_desc{};
  pso_desc.pipelineLayout = layout_.get();
  pso_desc.vertexShader = vs_.get();
  pso_desc.pixelShader = ps_.get();
  pso_desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
  pso_desc.cullMode = plume::RenderCullMode::NONE;
  pso_desc.frontFace = plume::RenderFrontFace::CLOCKWISE;
  pso_desc.depthEnabled = false;
  pso_desc.depthWriteEnabled = false;
  pso_desc.renderTargetCount = 1;
  pso_desc.renderTargetFormat[0] = plume::RenderFormat::B8G8R8A8_UNORM;
  pso_desc.renderTargetBlend[0].blendEnabled = true;
  pso_desc.renderTargetBlend[0].srcBlend = plume::RenderBlend::SRC_ALPHA;
  pso_desc.renderTargetBlend[0].dstBlend = plume::RenderBlend::INV_SRC_ALPHA;
  pso_desc.renderTargetBlend[0].blendOp = plume::RenderBlendOperation::ADD;
  pso_desc.renderTargetBlend[0].srcBlendAlpha = plume::RenderBlend::ONE;
  pso_desc.renderTargetBlend[0].dstBlendAlpha = plume::RenderBlend::INV_SRC_ALPHA;
  pso_desc.renderTargetBlend[0].blendOpAlpha = plume::RenderBlendOperation::ADD;
  pso_desc.renderTargetBlend[0].renderTargetWriteMask = 0xFu;
  pso_desc.inputSlots = &slot0;
  pso_desc.inputSlotsCount = 1;
  pso_desc.inputElements = elems;
  pso_desc.inputElementsCount = 3;
  pso_ = device_->createGraphicsPipeline(pso_desc);
  if (!pso_) {
    REXLOG_WARN("[IMGUI-OVERLAY] createGraphicsPipeline failed");
    Shutdown();
    return false;
  }

  upload_rings_.resize(frames_in_flight_);
  upload_ptrs_.assign(frames_in_flight_, nullptr);
  retired_.resize(frames_in_flight_);
  for (rex::u32 i = 0; i < frames_in_flight_; ++i) {
    plume::RenderBufferDesc rdesc = plume::RenderBufferDesc::UploadBuffer(
        kUploadRingBytes, plume::RenderBufferFlag::VERTEX | plume::RenderBufferFlag::INDEX);
    upload_rings_[i] = device_->createBuffer(rdesc);
    if (!upload_rings_[i]) {
      REXLOG_WARN("[IMGUI-OVERLAY] Failed to create upload ring {}", i);
      Shutdown();
      return false;
    }
    upload_ptrs_[i] = upload_rings_[i]->map();
    if (!upload_ptrs_[i]) {
      REXLOG_WARN("[IMGUI-OVERLAY] Failed to map upload ring {}", i);
      Shutdown();
      return false;
    }
  }

  initialized_ = true;
  REXLOG_INFO("[IMGUI-OVERLAY] Initialized Plume '{}' ImGui overlay renderer",
              is_vulkan_ ? "Vulkan" : "D3D12");
  return true;
#else
  (void)device;
  (void)is_vulkan;
  (void)frames_in_flight;
  return false;
#endif
}

void ImGuiOverlayRenderer::Shutdown() {
  textures_.clear();
  retired_.clear();
  for (size_t i = 0; i < upload_rings_.size(); ++i) {
    if (upload_rings_[i] && i < upload_ptrs_.size() && upload_ptrs_[i]) {
      upload_rings_[i]->unmap();
    }
  }
  upload_ptrs_.clear();
  upload_rings_.clear();
  pso_.reset();
  vs_.reset();
  ps_.reset();
  samp_set_.reset();
  sampler_.reset();
  layout_.reset();
  initialized_ = false;
  device_ = nullptr;
  frames_in_flight_ = 0;
}

ImGuiOverlayRenderer::UploadAlloc ImGuiOverlayRenderer::AllocUpload(rex::u32 slot,
                                                                    rex::u64& cursor,
                                                                    rex::u64 bytes,
                                                                    rex::u64 align) {
  UploadAlloc out{};
  if (slot >= upload_rings_.size() || !upload_ptrs_[slot] || bytes == 0) {
    return out;
  }
  const rex::u64 off = AlignUpU64(cursor, align);
  if (off + bytes > kUploadRingBytes) {
    return out;
  }
  out.cpu = static_cast<rex::u8*>(upload_ptrs_[slot]) + off;
  out.offset = off;
  out.buffer = upload_rings_[slot].get();
  cursor = off + bytes;
  return out;
}

void ImGuiOverlayRenderer::Render(plume::RenderCommandList* cmd,
                                  const plume::RenderFramebuffer* swap_fb, rex::u32 frame_slot,
                                  rex::u32 fb_w, rex::u32 fb_h, ImDrawData& draw_data) {
  if (!initialized_ || !cmd || !swap_fb || fb_w == 0 || fb_h == 0 ||
      frame_slot >= frames_in_flight_) {
    return;
  }

  // Caller already waited on fences_[frame_slot], so retired textures from that slot are safe.
  retired_[frame_slot].clear();

  rex::u64 upload_cursor = 0;
  bool any_tex_upload = false;

  // 1. Handle Dear ImGui 1.92 dynamic texture updates.
  if (draw_data.Textures != nullptr) {
    for (ImTextureData* tex_data : *draw_data.Textures) {
      if (!tex_data) {
        continue;
      }
      if (tex_data->Status == ImTextureStatus_WantCreate ||
          tex_data->Status == ImTextureStatus_WantUpdates) {
        const int tw = tex_data->Width;
        const int th = tex_data->Height;
        if (tw <= 0 || th <= 0 || !tex_data->Pixels) {
          continue;
        }
        OverlayTex* ot = nullptr;
        rex::u64 tid = 0;
        bool full_upload = (tex_data->Status == ImTextureStatus_WantCreate);
        if (!full_upload) {
          tid = static_cast<rex::u64>(tex_data->GetTexID());
          auto it = textures_.find(tid);
          if (it == textures_.end() || it->second->width != tw || it->second->height != th) {
            if (it != textures_.end()) {
              retired_[frame_slot].push_back(std::move(it->second));
              textures_.erase(it);
            }
            full_upload = true;
          } else {
            ot = it->second.get();
          }
        }
        if (full_upload) {
          auto new_ot = std::make_unique<OverlayTex>();
          new_ot->width = tw;
          new_ot->height = th;
          new_ot->tex = device_->createTexture(plume::RenderTextureDesc::Texture2D(
              static_cast<rex::u32>(tw), static_cast<rex::u32>(th), 1,
              plume::RenderFormat::R8G8B8A8_UNORM));
          new_ot->set = device_->createDescriptorSet(tex_set_desc_);
          if (!new_ot->tex || !new_ot->set) {
            REXLOG_WARN("[IMGUI-OVERLAY] Failed to allocate {}x{} overlay texture", tw, th);
            continue;
          }
          new_ot->set->setTexture(0, new_ot->tex.get(), plume::RenderTextureLayout::SHADER_READ);
          tid = next_tex_id_++;
          ot = new_ot.get();
          textures_.emplace(tid, std::move(new_ot));
          tex_data->SetTexID(static_cast<ImTextureID>(tid));
        }

        // Determine upload rectangle (full on create, bounding UpdateRect on partial update).
        int ux = 0, uy = 0, uw = tw, uh = th;
        if (!full_upload && tex_data->UpdateRect.w > 0 && tex_data->UpdateRect.h > 0) {
          ux = std::clamp<int>(tex_data->UpdateRect.x, 0, tw - 1);
          uy = std::clamp<int>(tex_data->UpdateRect.y, 0, th - 1);
          uw = std::clamp<int>(tex_data->UpdateRect.w, 1, tw - ux);
          uh = std::clamp<int>(tex_data->UpdateRect.h, 1, th - uy);
        }

        const rex::u32 row_pitch = AlignUpU32(static_cast<rex::u32>(uw) * 4u, 256u);
        const rex::u64 upload_bytes = static_cast<rex::u64>(row_pitch) * static_cast<rex::u64>(uh);
        const UploadAlloc up = AllocUpload(frame_slot, upload_cursor, upload_bytes, 512u);
        if (!up.cpu) {
          REXLOG_WARN("[IMGUI-OVERLAY] Upload ring full for {}x{} texture update", uw, uh);
          continue;
        }

        for (int y = 0; y < uh; ++y) {
          rex::u8* dst_row = static_cast<rex::u8*>(up.cpu) + static_cast<size_t>(y) * row_pitch;
          if (tex_data->Format == ImTextureFormat_Alpha8) {
            const rex::u8* src_row =
                static_cast<const rex::u8*>(tex_data->GetPixelsAt(ux, uy + y));
            for (int x = 0; x < uw; ++x) {
              dst_row[x * 4 + 0] = 255;
              dst_row[x * 4 + 1] = 255;
              dst_row[x * 4 + 2] = 255;
              dst_row[x * 4 + 3] = src_row[x];
            }
          } else {
            const rex::u8* src_row =
                static_cast<const rex::u8*>(tex_data->GetPixelsAt(ux, uy + y));
            std::memcpy(dst_row, src_row, static_cast<size_t>(uw) * 4u);
          }
        }

        if (ot->layout != plume::RenderTextureLayout::COPY_DEST) {
          cmd->barriers(plume::RenderBarrierStage::COPY,
                        plume::RenderTextureBarrier(ot->tex.get(),
                                                    plume::RenderTextureLayout::COPY_DEST));
          ot->layout = plume::RenderTextureLayout::COPY_DEST;
        }
        const plume::RenderBox sbox(0, 0, uw, uh, 0, 1);
        cmd->copyTextureRegion(
            plume::RenderTextureCopyLocation::Subresource(ot->tex.get(), 0, 0),
            plume::RenderTextureCopyLocation::PlacedFootprint(
                up.buffer, plume::RenderFormat::R8G8B8A8_UNORM, static_cast<rex::u32>(uw),
                static_cast<rex::u32>(uh), 1, row_pitch / 4u, up.offset),
            static_cast<rex::u32>(ux), static_cast<rex::u32>(uy), 0, &sbox);
        cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                      plume::RenderTextureBarrier(ot->tex.get(),
                                                  plume::RenderTextureLayout::SHADER_READ));
        ot->layout = plume::RenderTextureLayout::SHADER_READ;
        any_tex_upload = true;
        tex_data->SetStatus(ImTextureStatus_OK);
      } else if (tex_data->Status == ImTextureStatus_WantDestroy) {
        const rex::u64 tid = static_cast<rex::u64>(tex_data->GetTexID());
        auto it = textures_.find(tid);
        if (it != textures_.end()) {
          retired_[frame_slot].push_back(std::move(it->second));
          textures_.erase(it);
        }
        tex_data->SetTexID(ImTextureID_Invalid);
        tex_data->SetStatus(ImTextureStatus_Destroyed);
      }
    }
  }

  // On Vulkan, barriers/copies end the active render pass; re-enter swap_fb before drawing.
  if (any_tex_upload) {
    cmd->setFramebuffer(swap_fb);
  }

  // 2. Skip draw pass if nothing to render.
  if (draw_data.TotalVtxCount <= 0 || draw_data.TotalIdxCount <= 0 ||
      draw_data.DisplaySize.x <= 0.0f || draw_data.DisplaySize.y <= 0.0f) {
    return;
  }

  const rex::u64 vtx_bytes =
      static_cast<rex::u64>(draw_data.TotalVtxCount) * sizeof(ImDrawVert);
  const rex::u64 idx_bytes =
      static_cast<rex::u64>(draw_data.TotalIdxCount) * sizeof(ImDrawIdx);
  const UploadAlloc vb_alloc = AllocUpload(frame_slot, upload_cursor, vtx_bytes, 16u);
  const UploadAlloc ib_alloc = AllocUpload(frame_slot, upload_cursor, idx_bytes, 16u);
  if (!vb_alloc.cpu || !ib_alloc.cpu) {
    REXLOG_WARN("[IMGUI-OVERLAY] Upload ring full for vertices/indices ({} / {} B)", vtx_bytes,
                idx_bytes);
    return;
  }

  ImDrawVert* vtx_dst = static_cast<ImDrawVert*>(vb_alloc.cpu);
  ImDrawIdx* idx_dst = static_cast<ImDrawIdx*>(ib_alloc.cpu);
  for (int n = 0; n < draw_data.CmdListsCount; ++n) {
    const ImDrawList* cmd_list = draw_data.CmdLists[n];
    std::memcpy(vtx_dst, cmd_list->VtxBuffer.Data,
                static_cast<size_t>(cmd_list->VtxBuffer.Size) * sizeof(ImDrawVert));
    std::memcpy(idx_dst, cmd_list->IdxBuffer.Data,
                static_cast<size_t>(cmd_list->IdxBuffer.Size) * sizeof(ImDrawIdx));
    vtx_dst += cmd_list->VtxBuffer.Size;
    idx_dst += cmd_list->IdxBuffer.Size;
  }

  struct PushData {
    float scale[2];
    float translate[2];
  } push{};
  push.scale[0] = 2.0f / draw_data.DisplaySize.x;
  push.scale[1] = -2.0f / draw_data.DisplaySize.y;
  push.translate[0] = -1.0f - draw_data.DisplayPos.x * push.scale[0];
  push.translate[1] = 1.0f - draw_data.DisplayPos.y * push.scale[1];

  const plume::RenderInputSlot slot0(0, sizeof(ImDrawVert));
  const plume::RenderVertexBufferView vb_view(vb_alloc.buffer->at(vb_alloc.offset),
                                              static_cast<rex::u32>(vtx_bytes));
  const plume::RenderIndexBufferView ib_view(ib_alloc.buffer->at(ib_alloc.offset),
                                             static_cast<rex::u32>(idx_bytes),
                                             sizeof(ImDrawIdx) == 2
                                                 ? plume::RenderFormat::R16_UINT
                                                 : plume::RenderFormat::R32_UINT);

  auto bind_state = [&]() {
    if (is_vulkan_) {
      cmd->setViewports(plume::RenderViewport(0.0f, static_cast<float>(fb_h),
                                              static_cast<float>(fb_w), -static_cast<float>(fb_h),
                                              0.0f, 1.0f));
    } else {
      cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, static_cast<float>(fb_w),
                                              static_cast<float>(fb_h), 0.0f, 1.0f));
    }
    cmd->setGraphicsPipelineLayout(layout_.get());
    cmd->setPipeline(pso_.get());
    cmd->setGraphicsDescriptorSet(samp_set_.get(), 1);
    cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
    cmd->setVertexBuffers(0, &vb_view, 1, &slot0);
    cmd->setIndexBuffer(&ib_view);
  };
  bind_state();

  const ImVec2 clip_off = draw_data.DisplayPos;
  const ImVec2 clip_scale = draw_data.FramebufferScale;
  rex::u32 global_vtx_offset = 0;
  rex::u32 global_idx_offset = 0;
  rex::u64 bound_tex_id = 0;

  for (int n = 0; n < draw_data.CmdListsCount; ++n) {
    const ImDrawList* cmd_list = draw_data.CmdLists[n];
    for (int i = 0; i < cmd_list->CmdBuffer.Size; ++i) {
      const ImDrawCmd& pcmd = cmd_list->CmdBuffer[i];
      if (pcmd.UserCallback != nullptr) {
        if (pcmd.UserCallback == ImDrawCallback_ResetRenderState) {
          bind_state();
          bound_tex_id = 0;
        } else {
          pcmd.UserCallback(cmd_list, &pcmd);
        }
        continue;
      }

      const float cmin_x = (pcmd.ClipRect.x - clip_off.x) * clip_scale.x;
      const float cmin_y = (pcmd.ClipRect.y - clip_off.y) * clip_scale.y;
      const float cmax_x = (pcmd.ClipRect.z - clip_off.x) * clip_scale.x;
      const float cmax_y = (pcmd.ClipRect.w - clip_off.y) * clip_scale.y;
      const int32_t x1 = std::max(0, static_cast<int32_t>(cmin_x));
      const int32_t y1 = std::max(0, static_cast<int32_t>(cmin_y));
      const int32_t x2 = std::min(static_cast<int32_t>(fb_w), static_cast<int32_t>(cmax_x));
      const int32_t y2 = std::min(static_cast<int32_t>(fb_h), static_cast<int32_t>(cmax_y));
      if (x2 <= x1 || y2 <= y1) {
        continue;
      }

      const rex::u64 tid = static_cast<rex::u64>(pcmd.GetTexID());
      auto it = textures_.find(tid);
      if (it == textures_.end()) {
        continue;
      }
      if (tid != bound_tex_id) {
        cmd->setGraphicsDescriptorSet(it->second->set.get(), 0);
        bound_tex_id = tid;
      }
      cmd->setScissors(plume::RenderRect(x1, y1, x2, y2));
      cmd->drawIndexedInstanced(pcmd.ElemCount, 1, global_idx_offset + pcmd.IdxOffset,
                                static_cast<int32_t>(global_vtx_offset + pcmd.VtxOffset), 0);
    }
    global_vtx_offset += static_cast<rex::u32>(cmd_list->VtxBuffer.Size);
    global_idx_offset += static_cast<rex::u32>(cmd_list->IdxBuffer.Size);
  }
}

}  // namespace n09::gpu
