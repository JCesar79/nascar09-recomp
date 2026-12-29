// nascar09 - Phase 2A: NASCAR 09-tailored Xenos microcode -> HLSL translator

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <rex/types.h>
#include <rex/xenos/ucode.h>

namespace n09::native_gpu {

enum class ShaderStage : u8 {
  kVertex = 0,
  kPixel = 1,
};

struct VfetchBinding {
  u32 xenos_slot = 0;    // Xenos vertex fetch constant slot [0..95] (typically 95 or 94)
  u32 hlsl_srv_slot = 0; // HLSL ByteAddressBuffer register(t<slot>, space0)
  u32 stride_dwords = 0; // First observed stride in dwords (0 if dynamic/mini-only)
};

struct TextureBinding {
  u32 xenos_slot = 0; // Xenos texture fetch constant slot [0..31] (N09 uses 0..9)
  rex::xenos::FetchOpDimension dim = rex::xenos::FetchOpDimension::k2D;
};

struct TranslateOptions {
  ShaderStage stage = ShaderStage::kVertex;
  // If 0, auto-detect live-in r0..r15 in pixel shaders (registers read before written).
  // At runtime in Phase 2B, pass exact interpolator bitmask from SQ_PROGRAM_CNTL / VS output.
  u32 ps_interpolator_mask = 0;
  // If >= 0 && < 16, initialize that PS register with float4(SV_Position.xy, 0, is_front ? 1 : -1).
  i32 ps_param_gen_pos = -1;
  // Emit Xenos CF / ALU / Fetch disassembly comments in generated HLSL.
  bool emit_debug_comments = false;
};

struct TranslatedShader {
  bool ok = false;
  std::string error;
  std::string hlsl;
  ShaderStage stage = ShaderStage::kVertex;

  u32 max_temp_reg = 0;
  u32 min_float_const = 256;
  u32 max_float_const = 0;
  bool uses_relative_const = false;
  bool uses_bool_const = false;

  u32 vs_interpolator_export_mask = 0; // bits 0..15 for o0..o15
  u32 ps_interpolator_input_mask = 0;  // bits 0..15 for r0..r15 inputs
  u32 ps_color_export_mask = 0;        // bits 0..3 for SV_Target0..3
  bool ps_writes_depth = false;
  bool ps_uses_discard = false;

  bool uses_predication = false;
  bool uses_address_reg = false;
  bool has_cond_jmp = false;
  bool has_backward_jumps = false;
  bool has_loops = false;
  bool has_vfetch_mini = false;
  bool has_cube_op = false;
  bool has_set_tex_lod = false;
  bool has_tex_offset = false;

  u32 cf_count = 0;
  u32 alu_count = 0;
  u32 fetch_count = 0;

  std::vector<VfetchBinding> vfetch_bindings;
  std::vector<TextureBinding> texture_bindings;
};

// Translates Xenos shader microcode where each u32 is already in host byte order
// (i.e. byte-swapped from guest big-endian memory).
TranslatedShader TranslateXenosMicrocode(const u32* ucode_host_dwords, u32 dword_count,
                                         const TranslateOptions& opts);

// Translates raw big-endian Xenos microcode bytes (as stored in qkl_boot.ast / .xsh / RAM).
TranslatedShader TranslateXenosMicrocodeBE(const u8* ucode_be_bytes, u32 byte_count,
                                           const TranslateOptions& opts);

}  // namespace n09::native_gpu
