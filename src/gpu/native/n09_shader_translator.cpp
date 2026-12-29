// nascar09 - Phase 2A: NASCAR 09-tailored Xenos microcode -> HLSL translator

#include "gpu/native/n09_shader_translator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>

namespace n09::native_gpu {
namespace {

using rex::xenos::FetchOpDimension;
using rex::xenos::VertexFormat;
using rex::xenos::ucode::AddressingMode;
using rex::xenos::ucode::AllocType;
using rex::xenos::ucode::AluInstruction;
using rex::xenos::ucode::AluScalarOpcode;
using rex::xenos::ucode::AluVectorOpcode;
using rex::xenos::ucode::ControlFlowInstruction;
using rex::xenos::ucode::ControlFlowOpcode;
using rex::xenos::ucode::ExportRegister;
using rex::xenos::ucode::FetchDestinationSwizzle;
using rex::xenos::ucode::FetchInstruction;
using rex::xenos::ucode::FetchOpcode;
using rex::xenos::ucode::GetFetchDestinationComponentSwizzle;
using rex::xenos::ucode::IsControlFlowOpcodeEnd;
using rex::xenos::ucode::IsControlFlowOpcodeExec;
using rex::xenos::ucode::TextureFetchInstruction;
using rex::xenos::ucode::UnpackControlFlowInstructions;
using rex::xenos::ucode::VertexFetchInstruction;

constexpr char kCompChars[4] = {'x', 'y', 'z', 'w'};
constexpr u32 kEndPc = 0xFFFFFFFFu;

inline u32 ReadBE32(const u8* p) noexcept {
  return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) |
         (static_cast<u32>(p[2]) << 8) | static_cast<u32>(p[3]);
}

inline std::string FormatFloat(float v) {
  if (std::isnan(v)) return "0.0";
  if (std::isinf(v)) return v < 0 ? "-3.402823466e+38" : "3.402823466e+38";
  std::string s = std::format("{:.8g}", v);
  if (s.find_first_of(".eE") == std::string::npos) {
    s += ".0";
  }
  return s;
}

inline u32 VectorOpOperandCount(AluVectorOpcode op) noexcept {
  switch (op) {
    case AluVectorOpcode::kFrc:
    case AluVectorOpcode::kTrunc:
    case AluVectorOpcode::kFloor:
    case AluVectorOpcode::kMax4:
      return 1;
    case AluVectorOpcode::kMad:
    case AluVectorOpcode::kCndEq:
    case AluVectorOpcode::kCndGe:
    case AluVectorOpcode::kCndGt:
    case AluVectorOpcode::kDp2Add:
      return 3;
    default:
      return 2;
  }
}

inline bool VectorOpHasSideEffect(AluVectorOpcode op) noexcept {
  switch (op) {
    case AluVectorOpcode::kSetpEqPush:
    case AluVectorOpcode::kSetpNePush:
    case AluVectorOpcode::kSetpGtPush:
    case AluVectorOpcode::kSetpGePush:
    case AluVectorOpcode::kKillEq:
    case AluVectorOpcode::kKillGt:
    case AluVectorOpcode::kKillGe:
    case AluVectorOpcode::kKillNe:
    case AluVectorOpcode::kMaxA:
      return true;
    default:
      return false;
  }
}

inline u32 ScalarOpOperandCount(AluScalarOpcode op) noexcept {
  switch (op) {
    case AluScalarOpcode::kSetpClr:
    case AluScalarOpcode::kRetainPrev:
      return 0;
    case AluScalarOpcode::kMulsc0:
    case AluScalarOpcode::kMulsc1:
    case AluScalarOpcode::kAddsc0:
    case AluScalarOpcode::kAddsc1:
    case AluScalarOpcode::kSubsc0:
    case AluScalarOpcode::kSubsc1:
      return 2;
    default:
      return 1;
  }
}

inline bool ScalarOpIsTwoComponent(AluScalarOpcode op) noexcept {
  switch (op) {
    case AluScalarOpcode::kAdds:
    case AluScalarOpcode::kMuls:
    case AluScalarOpcode::kMulsPrev2:
    case AluScalarOpcode::kMaxs:
    case AluScalarOpcode::kMins:
    case AluScalarOpcode::kMaxAs:
    case AluScalarOpcode::kMaxAsf:
    case AluScalarOpcode::kSubs:
      return true;
    default:
      return false;
  }
}

inline bool ScalarOpHasSideEffect(AluScalarOpcode op) noexcept {
  switch (op) {
    case AluScalarOpcode::kMaxAs:
    case AluScalarOpcode::kMaxAsf:
    case AluScalarOpcode::kSetpEq:
    case AluScalarOpcode::kSetpNe:
    case AluScalarOpcode::kSetpGt:
    case AluScalarOpcode::kSetpGe:
    case AluScalarOpcode::kSetpInv:
    case AluScalarOpcode::kSetpPop:
    case AluScalarOpcode::kSetpClr:
    case AluScalarOpcode::kSetpRstr:
    case AluScalarOpcode::kKillsEq:
    case AluScalarOpcode::kKillsGt:
    case AluScalarOpcode::kKillsGe:
    case AluScalarOpcode::kKillsNe:
    case AluScalarOpcode::kKillsOne:
      return true;
    default:
      return false;
  }
}

inline bool ScalarOpWritesPredicate(AluScalarOpcode op) noexcept {
  switch (op) {
    case AluScalarOpcode::kSetpEq:
    case AluScalarOpcode::kSetpNe:
    case AluScalarOpcode::kSetpGt:
    case AluScalarOpcode::kSetpGe:
    case AluScalarOpcode::kSetpInv:
    case AluScalarOpcode::kSetpPop:
    case AluScalarOpcode::kSetpClr:
    case AluScalarOpcode::kSetpRstr:
      return true;
    default:
      return false;
  }
}

inline bool VectorOpWritesPredicate(AluVectorOpcode op) noexcept {
  switch (op) {
    case AluVectorOpcode::kSetpEqPush:
    case AluVectorOpcode::kSetpNePush:
    case AluVectorOpcode::kSetpGtPush:
    case AluVectorOpcode::kSetpGePush:
      return true;
    default:
      return false;
  }
}

inline bool IsCfCondExec(ControlFlowOpcode op) noexcept {
  return op == ControlFlowOpcode::kCondExec || op == ControlFlowOpcode::kCondExecEnd ||
         op == ControlFlowOpcode::kCondExecPredClean ||
         op == ControlFlowOpcode::kCondExecPredCleanEnd;
}

inline bool IsCfCondExecPred(ControlFlowOpcode op) noexcept {
  return op == ControlFlowOpcode::kCondExecPred || op == ControlFlowOpcode::kCondExecPredEnd;
}

inline std::string SwizzleStr(const std::array<u32, 4>& comps, u32 count) {
  std::string s;
  s.reserve(count);
  for (u32 i = 0; i < count; ++i) {
    s.push_back(kCompChars[comps[i] & 3u]);
  }
  return s;
}

inline std::string MaskStr(u32 mask) {
  std::string s;
  for (u32 i = 0; i < 4; ++i) {
    if (mask & (1u << i)) s.push_back(kCompChars[i]);
  }
  return s;
}

struct ParsedOp {
  bool is_temp = false;
  bool is_abs = false;
  bool is_neg = false;
  bool is_rel = false;
  bool rel_a0 = false; // true = a0, false = aL
  u32 index = 0;
  std::array<u32, 4> comps = {0, 1, 2, 3};
};

ParsedOp DecodeAluOperand(const AluInstruction& alu, size_t op_idx) {
  ParsedOp p;
  p.is_neg = alu.IsSrcNegated(op_idx);
  const u32 raw_reg = alu.GetSrcReg(op_idx);
  if (alu.IsSrcTemp(op_idx)) {
    p.is_temp = true;
    p.index = AluInstruction::GetSrcTempReg(raw_reg);
    p.is_abs = AluInstruction::IsSrcTempValueAbsolute(raw_reg);
    p.is_rel = AluInstruction::IsSrcTempRelative(raw_reg);
    p.rel_a0 = false;
  } else {
    p.is_temp = false;
    p.index = raw_reg;
    p.is_abs = alu.HasAbsConstants();
    p.is_rel = alu.IsSrcConstAddressed(op_idx);
    p.rel_a0 = alu.IsConstAddressRegisterRelative();
  }
  const u32 sw = alu.GetSrcSwizzle(op_idx);
  for (u32 c = 0; c < 4; ++c) {
    p.comps[c] = AluInstruction::GetSwizzledComponentIndex(sw, c);
  }
  return p;
}

struct TranslatorState {
  const u32* dwords = nullptr;
  u32 dword_count = 0;
  u32 total_slots = 0;
  TranslateOptions opts{};
  TranslatedShader out{};

  std::vector<ControlFlowInstruction> cfs;
  std::set<u32> reachable_cfs;
  std::unordered_map<u32, AllocType> cf_alloc;

  // Discovered resource usage
  std::map<u32, u32> vfetch_slot_to_srv; // xenos vf slot -> hlsl t<idx>
  std::set<std::pair<u32, FetchOpDimension>> tex_bindings_set;
  std::set<u32> sampler_slots_set;
  bool uses_vfetch = false;
  bool uses_tfetch = false;
  bool uses_prev_scalar = false;
  bool uses_loop_counter = false;
  bool uses_exp_adjust_vfetch = false;
  bool uses_cube_helper = false;
  bool uses_pwl_gamma = false;
  bool uses_discard = false;

  // Tracked per-shader register declarations
  std::array<bool, 64> temp_used{};
  std::array<bool, 16> ps_live_in{};
  std::array<bool, 16> ps_written_any{};

  // Active vfetch_mini inheritance state
  u32 last_vfetch_const = 0;
  u32 last_vfetch_stride = 0;
  u32 last_vfetch_src_reg = 0;
  u32 last_vfetch_src_swiz = 0;
  bool last_vfetch_src_rel = false;
  bool has_last_vfetch = false;

  // Export tracking
  u32 vs_export_mask = 0;
  bool vs_writes_pos = false;
  bool vs_writes_pts = false;
  u32 ps_color_mask = 0;
  bool ps_writes_depth = false;

  // Helper to emit a line with indentation
  std::ostringstream body;
  int indent = 1;
  u32 temp_counter = 0;

  void Indent() {
    for (int i = 0; i < indent; ++i) body << "  ";
  }
  void Line(std::string_view s) {
    Indent();
    body << s << '\n';
  }
  void Fail(std::string msg) {
    out.ok = false;
    out.error = std::move(msg);
  }

  void MarkTempRead(u32 reg, bool is_rel) {
    if (is_rel) {
      // Mark conservative range r0..r63 if ever hit (N09 has 0 used temp_rel).
      for (u32 i = 0; i < 64; ++i) temp_used[i] = true;
      out.max_temp_reg = 63;
      return;
    }
    if (reg < 64) {
      temp_used[reg] = true;
      if (reg > out.max_temp_reg) out.max_temp_reg = reg;
      if (opts.stage == ShaderStage::kPixel && reg < 16 && !ps_written_any[reg]) {
        ps_live_in[reg] = true;
      }
    }
  }

  void MarkTempWrite(u32 reg, bool is_rel) {
    if (is_rel) {
      for (u32 i = 0; i < 64; ++i) temp_used[i] = true;
      out.max_temp_reg = 63;
      return;
    }
    if (reg < 64) {
      temp_used[reg] = true;
      if (reg > out.max_temp_reg) out.max_temp_reg = reg;
      if (opts.stage == ShaderStage::kPixel && reg < 16) {
        ps_written_any[reg] = true;
      }
    }
  }

  void MarkConstRead(u32 idx, bool is_rel) {
    if (is_rel) {
      out.uses_relative_const = true;
      out.min_float_const = 0;
      out.max_float_const = 255;
      return;
    }
    if (idx < out.min_float_const) out.min_float_const = idx;
    if (idx > out.max_float_const) out.max_float_const = idx;
  }

  u32 GetOrAddVfetchSrv(u32 xenos_slot, u32 stride_dwords) {
    auto it = vfetch_slot_to_srv.find(xenos_slot);
    if (it != vfetch_slot_to_srv.end()) {
      for (auto& b : out.vfetch_bindings) {
        if (b.xenos_slot == xenos_slot && b.stride_dwords == 0 && stride_dwords != 0) {
          b.stride_dwords = stride_dwords;
        }
      }
      return it->second;
    }
    const u32 srv = static_cast<u32>(vfetch_slot_to_srv.size());
    vfetch_slot_to_srv.emplace(xenos_slot, srv);
    out.vfetch_bindings.push_back(VfetchBinding{xenos_slot, srv, stride_dwords});
    return srv;
  }

  std::string RegExpr(u32 reg, bool is_rel) const {
    if (is_rel) {
      return std::format("r[clamp(aL + {}, 0, {})]", static_cast<i32>(reg), out.max_temp_reg);
    }
    return std::format("r{}", reg);
  }

  std::string ConstExpr(u32 idx, bool is_rel, bool rel_a0) const {
    if (is_rel) {
      return std::format("n09_const({} + {})", rel_a0 ? "a0" : "aL", static_cast<i32>(idx));
    }
    return std::format("c[{}]", idx);
  }

  std::string FormatOp(const ParsedOp& op, u32 count,
                       const std::array<u32, 4>* override_comps = nullptr) const {
    const auto& comps = override_comps ? *override_comps : op.comps;
    std::string base = op.is_temp ? RegExpr(op.index, op.is_rel)
                                  : ConstExpr(op.index, op.is_rel, op.rel_a0);
    std::string expr = std::format("{}.{}", base, SwizzleStr(comps, count));
    if (op.is_abs) expr = std::format("abs({})", expr);
    if (op.is_neg) expr = std::format("(-({}))", expr);
    return expr;
  }

  std::string FormatOpComp(const ParsedOp& op, u32 comp_idx) const {
    std::string base = op.is_temp ? RegExpr(op.index, op.is_rel)
                                  : ConstExpr(op.index, op.is_rel, op.rel_a0);
    std::string expr = std::format("{}.{}", base, kCompChars[comp_idx & 3u]);
    if (op.is_abs) expr = std::format("abs({})", expr);
    if (op.is_neg) expr = std::format("(-({}))", expr);
    return expr;
  }

  std::string ExportTargetName(AllocType alloc, u32 vdest) {
    if (opts.stage == ShaderStage::kVertex) {
      if (vdest == static_cast<u32>(ExportRegister::kVSPosition) ||
          alloc == AllocType::kVsPosition) {
        if (vdest == static_cast<u32>(ExportRegister::kVSPointSizeEdgeFlagKillVertex)) {
          vs_writes_pts = true;
          return "oPts";
        }
        vs_writes_pos = true;
        return "oPos";
      }
      if (vdest == static_cast<u32>(ExportRegister::kVSPointSizeEdgeFlagKillVertex)) {
        vs_writes_pts = true;
        return "oPts";
      }
      if (vdest < 16) {
        vs_export_mask |= (1u << vdest);
        return std::format("o{}", vdest);
      }
      // Fallback for unmapped VS export (e.g. memexport stub)
      vs_writes_pts = true;
      return "oPts";
    } else {
      if (vdest == static_cast<u32>(ExportRegister::kPSDepth)) {
        ps_writes_depth = true;
        return "oDepthVec";
      }
      if (vdest < 4) {
        ps_color_mask |= (1u << vdest);
        return std::format("oC{}", vdest);
      }
      ps_color_mask |= 1u;
      return "oC0";
    }
  }

  // ---- Pass 1: Unpack CF table & CFG analysis ----
  bool ParseControlFlow() {
    u32 min_exec_slot = total_slots;
    cfs.clear();
    u32 slot = 0;
    while (slot < min_exec_slot) {
      ControlFlowInstruction pair[2]{};
      UnpackControlFlowInstructions(dwords + slot * 3, pair);
      for (int sub = 0; sub < 2; ++sub) {
        const auto& cf = pair[sub];
        const auto op = cf.GetOpcode();
        cfs.push_back(cf);
        if (IsControlFlowOpcodeExec(op)) {
          const u32 addr = cf.exec.GetAddress();
          const u32 cnt = cf.exec.GetCount();
          if (cnt > 0 && addr > slot && addr < min_exec_slot) {
            min_exec_slot = addr;
          }
        }
      }
      ++slot;
    }

    if (cfs.empty()) {
      Fail("Empty control flow table");
      return false;
    }

    // BFS reachability and AllocType propagation
    struct Node {
      u32 idx;
      AllocType alloc;
    };
    std::queue<Node> q;
    q.push({0, AllocType::kNone});
    cf_alloc[0] = AllocType::kNone;
    reachable_cfs.insert(0);

    auto push_edge = [&](u32 next, AllocType alloc) {
      if (next >= cfs.size()) return;
      auto it = cf_alloc.find(next);
      if (it == cf_alloc.end() || (it->second == AllocType::kNone && alloc != AllocType::kNone)) {
        cf_alloc[next] = alloc;
        if (reachable_cfs.insert(next).second) {
          q.push({next, alloc});
        } else if (alloc != AllocType::kNone) {
          q.push({next, alloc});
        }
      }
    };

    while (!q.empty()) {
      Node cur = q.front();
      q.pop();
      const auto& cf = cfs[cur.idx];
      const auto op = cf.GetOpcode();
      AllocType next_alloc = cur.alloc;

      if (op == ControlFlowOpcode::kAlloc) {
        next_alloc = cf.alloc.GetAllocType();
        push_edge(cur.idx + 1, next_alloc);
      } else if (op == ControlFlowOpcode::kExecEnd) {
        // Unconditional end
      } else if (op == ControlFlowOpcode::kCondJmp) {
        out.has_cond_jmp = true;
        const u32 tgt = cf.cond_jmp.GetAddress();
        if (tgt <= cur.idx) out.has_backward_jumps = true;
        if (!cf.cond_jmp.IsUnconditional() && !cf.cond_jmp.IsPredicated()) {
          out.uses_bool_const = true;
        }
        if (!cf.cond_jmp.IsUnconditional() && cf.cond_jmp.IsPredicated()) {
          out.uses_predication = true;
        }
        push_edge(tgt, next_alloc);
        if (!cf.cond_jmp.IsUnconditional()) {
          push_edge(cur.idx + 1, next_alloc);
        }
      } else if (op == ControlFlowOpcode::kCondCall) {
        out.has_loops = true;
        out.has_backward_jumps = true;
        push_edge(cf.cond_call.GetAddress(), next_alloc);
        push_edge(cur.idx + 1, next_alloc);
      } else if (op == ControlFlowOpcode::kReturn) {
        // Handled dynamically
      } else if (op == ControlFlowOpcode::kLoopStart) {
        out.has_loops = true;
        out.has_backward_jumps = true;
        uses_loop_counter = true;
        push_edge(cf.loop_start.GetAddress(), next_alloc);
        push_edge(cur.idx + 1, next_alloc);
      } else if (op == ControlFlowOpcode::kLoopEnd) {
        out.has_loops = true;
        out.has_backward_jumps = true;
        uses_loop_counter = true;
        push_edge(cf.loop_end.GetAddress(), next_alloc);
        push_edge(cur.idx + 1, next_alloc);
      } else {
        if (IsCfCondExec(op)) out.uses_bool_const = true;
        if (IsCfCondExecPred(op)) out.uses_predication = true;
        if (op == ControlFlowOpcode::kCondExecEnd || op == ControlFlowOpcode::kCondExecPredEnd ||
            op == ControlFlowOpcode::kCondExecPredCleanEnd) {
          out.has_cond_jmp = true; // Use basic-block PC path for conditional early exit.
        }
        push_edge(cur.idx + 1, next_alloc);
      }
    }
    return true;
  }

  // ---- Pass 2: Scan reachable instructions to collect declarations, live-ins & bindings ----
  bool PreScan() {
    if (opts.stage == ShaderStage::kVertex) {
      temp_used[0] = true; // r0.x receives vertex index
    }
    if (opts.stage == ShaderStage::kPixel && opts.ps_param_gen_pos >= 0 &&
        opts.ps_param_gen_pos < 16) {
      temp_used[opts.ps_param_gen_pos] = true;
      ps_written_any[opts.ps_param_gen_pos] = true;
    }

    for (u32 ci : reachable_cfs) {
      const auto& cf = cfs[ci];
      const auto op = cf.GetOpcode();
      if (!IsControlFlowOpcodeExec(op)) continue;

      const u32 addr = cf.exec.GetAddress();
      const u32 cnt = cf.exec.GetCount();
      const u32 seq = cf.exec.GetSequence();
      const AllocType cur_alloc = cf_alloc[ci];

      if (op == ControlFlowOpcode::kExec || op == ControlFlowOpcode::kExecEnd) {
        // plain exec
      }

      for (u32 j = 0; j < cnt; ++j) {
        const u32 slot = addr + j;
        if (slot >= total_slots) {
          Fail(std::format("EXEC out of bounds at slot {} >= {}", slot, total_slots));
          return false;
        }
        const bool is_fetch = ((seq >> (j * 2)) & 1u) != 0u;
        const u32* inst = dwords + slot * 3;
        if (is_fetch) {
          ++out.fetch_count;
          FetchInstruction fi{};
          std::memcpy(&fi, inst, sizeof(fi));
          const FetchOpcode fop = fi.GetOpcode();
          if (fi.IsPredicated()) out.uses_predication = true;
          if (fop == FetchOpcode::kVertexFetch) {
            uses_vfetch = true;
            const auto& vf = fi.GetVertexFetch();
            if (vf.IsMiniFetch()) {
              out.has_vfetch_mini = true;
              if (!has_last_vfetch) {
                Fail(std::format("vfetch_mini without preceding vfetch_full at slot {}", slot));
                return false;
              }
            } else {
              last_vfetch_const = vf.GetFetchConstantIndex();
              last_vfetch_stride = vf.GetStride();
              last_vfetch_src_reg = vf.GetSrcReg();
              last_vfetch_src_swiz = vf.GetSrcSwizzle();
              last_vfetch_src_rel = vf.IsSrcRelative();
              has_last_vfetch = true;
              GetOrAddVfetchSrv(last_vfetch_const, last_vfetch_stride);
              MarkTempRead(last_vfetch_src_reg, last_vfetch_src_rel);
            }
            if (vf.GetExpAdjust() != 0) uses_exp_adjust_vfetch = true;
            if (vf.GetDestSwizzle() != 0xFFFu) { // not all kKeep
              MarkTempWrite(vf.GetDest(), vf.IsDestRelative());
            }
          } else if (fop == FetchOpcode::kTextureFetch) {
            uses_tfetch = true;
            const auto& tf = fi.GetTextureFetch();
            const u32 tex_slot = tf.GetFetchConstantIndex();
            const FetchOpDimension dim = tf.GetDimension();
            tex_bindings_set.insert({tex_slot, dim});
            sampler_slots_set.insert(tex_slot);
            if (tf.GetOffsetX() != 0.0f || tf.GetOffsetY() != 0.0f || tf.GetOffsetZ() != 0.0f) {
              out.has_tex_offset = true;
            }
            uses_pwl_gamma = true;
            MarkTempRead(tf.GetSrcReg(), tf.IsSrcRelative());
            MarkTempWrite(tf.GetDest(), tf.IsDestRelative());
          } else if (fop == FetchOpcode::kSetTextureLOD) {
            out.has_set_tex_lod = true;
            uses_tfetch = true;
            MarkTempRead(fi.GetSrcReg(), fi.IsSrcRelative());
          } else if (fop == FetchOpcode::kSetTextureGradientsHorz ||
                     fop == FetchOpcode::kSetTextureGradientsVert) {
            MarkTempRead(fi.GetSrcReg(), fi.IsSrcRelative());
          } else if (fop == FetchOpcode::kGetTextureBorderColorFrac ||
                     fop == FetchOpcode::kGetTextureComputedLOD ||
                     fop == FetchOpcode::kGetTextureGradients ||
                     fop == FetchOpcode::kGetTextureWeights) {
            MarkTempRead(fi.GetSrcReg(), fi.IsSrcRelative());
            MarkTempWrite(fi.GetDest(), fi.IsDestRelative());
          } else {
            Fail(std::format("Unsupported fetch opcode {} at slot {}", static_cast<u32>(fop),
                             slot));
            return false;
          }
        } else {
          ++out.alu_count;
          AluInstruction alu{};
          std::memcpy(&alu, inst, sizeof(alu));
          if (alu.IsPredicated()) out.uses_predication = true;

          const auto vop = alu.GetVectorOpcode();
          const auto sop = alu.GetScalarOpcode();
          const u32 vwm = alu.GetVectorWriteMask();
          const u32 swm = alu.GetScalarWriteMask();
          const bool v_active = (vwm != 0) || VectorOpHasSideEffect(vop);
          const bool s_active = (swm != 0) || ScalarOpHasSideEffect(sop);
          const bool is_exp = alu.IsExport();

          if (v_active) {
            if (vop == AluVectorOpcode::kCube) {
              uses_cube_helper = true;
              out.has_cube_op = true;
            }
            if (vop == AluVectorOpcode::kMaxA) out.uses_address_reg = true;
            if (VectorOpWritesPredicate(vop)) out.uses_predication = true;
            if (vop == AluVectorOpcode::kKillEq || vop == AluVectorOpcode::kKillGt ||
                vop == AluVectorOpcode::kKillGe || vop == AluVectorOpcode::kKillNe) {
              if (opts.stage == ShaderStage::kPixel) uses_discard = true;
            }
            const u32 vcnt = VectorOpOperandCount(vop);
            for (u32 k = 1; k <= vcnt; ++k) {
              ParsedOp po = DecodeAluOperand(alu, k);
              if (po.is_temp) {
                MarkTempRead(po.index, po.is_rel);
                if (po.is_rel) uses_loop_counter = true;
              } else {
                MarkConstRead(po.index, po.is_rel);
                if (po.is_rel) {
                  if (po.rel_a0) out.uses_address_reg = true;
                  else uses_loop_counter = true;
                }
              }
            }
            if (is_exp) {
              ExportTargetName(cur_alloc, alu.GetVectorDest());
            } else if (vwm != 0) {
              MarkTempWrite(alu.GetVectorDest(), alu.IsVectorDestRelative());
              if (alu.IsVectorDestRelative()) uses_loop_counter = true;
            }
          }

          if (s_active) {
            if (sop == AluScalarOpcode::kAddsPrev || sop == AluScalarOpcode::kMulsPrev ||
                sop == AluScalarOpcode::kMulsPrev2 || sop == AluScalarOpcode::kSubsPrev ||
                sop == AluScalarOpcode::kRetainPrev) {
              uses_prev_scalar = true;
            }
            if (sop == AluScalarOpcode::kMaxAs || sop == AluScalarOpcode::kMaxAsf) {
              out.uses_address_reg = true;
            }
            if (ScalarOpWritesPredicate(sop)) out.uses_predication = true;
            if (sop == AluScalarOpcode::kKillsEq || sop == AluScalarOpcode::kKillsGt ||
                sop == AluScalarOpcode::kKillsGe || sop == AluScalarOpcode::kKillsNe ||
                sop == AluScalarOpcode::kKillsOne) {
              if (opts.stage == ShaderStage::kPixel) uses_discard = true;
            }
            const u32 scnt = ScalarOpOperandCount(sop);
            if (scnt == 1) {
              ParsedOp po = DecodeAluOperand(alu, 3);
              if (po.is_temp) {
                MarkTempRead(po.index, po.is_rel);
                if (po.is_rel) uses_loop_counter = true;
              } else {
                MarkConstRead(po.index, po.is_rel);
                if (po.is_rel) {
                  if (po.rel_a0) out.uses_address_reg = true;
                  else uses_loop_counter = true;
                }
              }
            } else if (scnt == 2) {
              MarkConstRead(alu.GetSrcReg(3), alu.IsSrcConstAddressed(3));
              if (alu.IsSrcConstAddressed(3)) {
                if (alu.IsConstAddressRegisterRelative()) out.uses_address_reg = true;
                else uses_loop_counter = true;
              }
              MarkTempRead(alu.GetScalarConstRegOpSrcTempReg(), false);
            }
            if (is_exp) {
              if (alu.GetScalarOpResultWriteMask() != 0 || alu.GetConstant0WriteMask() != 0 ||
                  alu.GetConstant1WriteMask() != 0) {
                ExportTargetName(cur_alloc, alu.GetVectorDest());
              }
            } else if (swm != 0) {
              MarkTempWrite(alu.GetScalarDest(), alu.IsScalarDestRelative());
              if (alu.IsScalarDestRelative()) uses_loop_counter = true;
            }
            // Note: ps is updated whenever scalar op executes (even if swm == 0)
            if (sop != AluScalarOpcode::kRetainPrev) {
              uses_prev_scalar = true;
            }
          }
        }
      }
    }

    // Build sorted texture binding list
    out.texture_bindings.clear();
    for (const auto& [slot, dim] : tex_bindings_set) {
      out.texture_bindings.push_back(TextureBinding{slot, dim});
    }

    // Determine PS interpolator input mask
    if (opts.stage == ShaderStage::kPixel) {
      if (opts.ps_interpolator_mask != 0) {
        out.ps_interpolator_input_mask = opts.ps_interpolator_mask & 0xFFFFu;
      } else {
        u32 mask = 0;
        for (u32 i = 0; i < 16; ++i) {
          if (ps_live_in[i]) mask |= (1u << i);
        }
        out.ps_interpolator_input_mask = mask;
      }
      for (u32 i = 0; i < 16; ++i) {
        if (out.ps_interpolator_input_mask & (1u << i)) {
          temp_used[i] = true;
          if (i > out.max_temp_reg) out.max_temp_reg = i;
        }
      }
    }

    out.vs_interpolator_export_mask = vs_export_mask;
    out.ps_color_export_mask = ps_color_mask;
    out.ps_writes_depth = ps_writes_depth;
    out.ps_uses_discard = uses_discard;
    return true;
  }

  // ---- Fetch instruction emitters ----
  void EmitVfetchUnpack(const VertexFetchInstruction& vf, u32 srv_idx, const std::string& dst_var,
                        const std::string& base_dw_expr) {
    const VertexFormat fmt = vf.GetDataFormat();
    const bool is_signed = vf.IsSigned();
    const bool is_norm = vf.IsNormalized();
    const bool srf_minus_one =
        (vf.GetSignedRFMode() == rex::xenos::SignedRepeatingFractionMode::kNoZero);
    const std::string buf = std::format("n09_vb{}", srv_idx);
    const std::string info = std::format("n09_vfetch_info[{}]", srv_idx);

    auto load_w = [&](u32 dw) {
      return std::format("n09_vfetch_load({}, {}, {} + {}u)", buf, info, base_dw_expr, dw);
    };

    switch (fmt) {
      case VertexFormat::k_32_FLOAT:
        Line(std::format("float4 {} = float4(asfloat({}), 0.0, 0.0, 1.0);", dst_var, load_w(0)));
        break;
      case VertexFormat::k_32_32_FLOAT:
        Line(std::format("float4 {} = float4(asfloat({}), asfloat({}), 0.0, 1.0);", dst_var,
                         load_w(0), load_w(1)));
        break;
      case VertexFormat::k_32_32_32_FLOAT:
        Line(std::format("float4 {} = float4(asfloat({}), asfloat({}), asfloat({}), 1.0);", dst_var,
                         load_w(0), load_w(1), load_w(2)));
        break;
      case VertexFormat::k_32_32_32_32_FLOAT:
        Line(std::format(
            "float4 {} = float4(asfloat({}), asfloat({}), asfloat({}), asfloat({}));", dst_var,
            load_w(0), load_w(1), load_w(2), load_w(3)));
        break;
      case VertexFormat::k_16_16_FLOAT: {
        const std::string w = std::format("w{}", temp_counter++);
        Line(std::format("uint {} = {};", w, load_w(0)));
        Line(std::format("float4 {} = float4(f16tof32({} & 0xFFFFu), f16tof32({} >> 16), 0.0, 1.0);",
                         dst_var, w, w));
        break;
      }
      case VertexFormat::k_16_16_16_16_FLOAT: {
        const std::string w0 = std::format("w{}", temp_counter++);
        const std::string w1 = std::format("w{}", temp_counter++);
        Line(std::format("uint {} = {};", w0, load_w(0)));
        Line(std::format("uint {} = {};", w1, load_w(1)));
        Line(std::format(
            "float4 {} = float4(f16tof32({} & 0xFFFFu), f16tof32({} >> 16), f16tof32({} & 0xFFFFu), f16tof32({} >> 16));",
            dst_var, w0, w0, w1, w1));
        break;
      }
      case VertexFormat::k_8_8_8_8: {
        const std::string w = std::format("w{}", temp_counter++);
        Line(std::format("uint {} = {};", w, load_w(0)));
        if (is_signed) {
          const std::string s = std::format("s{}", temp_counter++);
          Line(std::format(
              "int4 {} = int4(int({} << 24) >> 24, int({} << 16) >> 24, int({} << 8) >> 24, int({}) >> 24);",
              s, w, w, w, w));
          if (is_norm) {
            if (srf_minus_one) {
              Line(std::format("float4 {} = (float4({}) + 0.5) * (1.0 / 127.5);", dst_var, s));
            } else {
              Line(std::format("float4 {} = max(-1.0, float4({}) * (1.0 / 127.0));", dst_var, s));
            }
          } else {
            Line(std::format("float4 {} = float4({});", dst_var, s));
          }
        } else {
          const std::string u = std::format("u{}", temp_counter++);
          Line(std::format(
              "uint4 {} = uint4({} & 0xFFu, ({} >> 8) & 0xFFu, ({} >> 16) & 0xFFu, ({} >> 24) & 0xFFu);",
              u, w, w, w, w));
          if (is_norm) {
            Line(std::format("float4 {} = float4({}) * (1.0 / 255.0);", dst_var, u));
          } else {
            Line(std::format("float4 {} = float4({});", dst_var, u));
          }
        }
        break;
      }
      case VertexFormat::k_2_10_10_10: {
        const std::string w = std::format("w{}", temp_counter++);
        Line(std::format("uint {} = {};", w, load_w(0)));
        if (is_signed) {
          const std::string s = std::format("s{}", temp_counter++);
          Line(std::format(
              "int4 {} = int4(int({} << 22) >> 22, int({} << 12) >> 22, int({} << 2) >> 22, int({}) >> 30);",
              s, w, w, w, w));
          if (is_norm) {
            if (srf_minus_one) {
              Line(std::format(
                  "float4 {} = float4((float3({}.xyz) + 0.5) * (1.0 / 511.5), (float({}.w) + 0.5) * (1.0 / 1.5));",
                  dst_var, s, s));
            } else {
              Line(std::format(
                  "float4 {} = float4(max(-1.0, float3({}.xyz) * (1.0 / 511.0)), clamp(float({}.w), -1.0, 1.0));",
                  dst_var, s, s));
            }
          } else {
            Line(std::format("float4 {} = float4({});", dst_var, s));
          }
        } else {
          const std::string u = std::format("u{}", temp_counter++);
          Line(std::format(
              "uint4 {} = uint4({} & 0x3FFu, ({} >> 10) & 0x3FFu, ({} >> 20) & 0x3FFu, ({} >> 30) & 0x3u);",
              u, w, w, w, w));
          if (is_norm) {
            Line(std::format(
                "float4 {} = float4(float3({}.xyz) * (1.0 / 1023.0), float({}.w) * (1.0 / 3.0));",
                dst_var, u, u));
          } else {
            Line(std::format("float4 {} = float4({});", dst_var, u));
          }
        }
        break;
      }
      case VertexFormat::k_16_16: {
        const std::string w = std::format("w{}", temp_counter++);
        Line(std::format("uint {} = {};", w, load_w(0)));
        if (is_signed) {
          const std::string s = std::format("s{}", temp_counter++);
          Line(std::format("int2 {} = int2(int({} << 16) >> 16, int({}) >> 16);", s, w, w));
          Line(is_norm ? std::format("float4 {} = float4(max(-1.0, float2({}) * (1.0 / 32767.0)), 0.0, 1.0);", dst_var, s)
                       : std::format("float4 {} = float4(float2({}), 0.0, 1.0);", dst_var, s));
        } else {
          const std::string u = std::format("u{}", temp_counter++);
          Line(std::format("uint2 {} = uint2({} & 0xFFFFu, {} >> 16);", u, w, w));
          Line(is_norm ? std::format("float4 {} = float4(float2({}) * (1.0 / 65535.0), 0.0, 1.0);", dst_var, u)
                       : std::format("float4 {} = float4(float2({}), 0.0, 1.0);", dst_var, u));
        }
        break;
      }
      case VertexFormat::k_16_16_16_16: {
        const std::string w0 = std::format("w{}", temp_counter++);
        const std::string w1 = std::format("w{}", temp_counter++);
        Line(std::format("uint {} = {};", w0, load_w(0)));
        Line(std::format("uint {} = {};", w1, load_w(1)));
        if (is_signed) {
          const std::string s = std::format("s{}", temp_counter++);
          Line(std::format("int4 {} = int4(int({} << 16) >> 16, int({}) >> 16, int({} << 16) >> 16, int({}) >> 16);",
                           s, w0, w0, w1, w1));
          Line(is_norm ? std::format("float4 {} = max(-1.0, float4({}) * (1.0 / 32767.0));", dst_var, s)
                       : std::format("float4 {} = float4({});", dst_var, s));
        } else {
          const std::string u = std::format("u{}", temp_counter++);
          Line(std::format("uint4 {} = uint4({} & 0xFFFFu, {} >> 16, {} & 0xFFFFu, {} >> 16);",
                           u, w0, w0, w1, w1));
          Line(is_norm ? std::format("float4 {} = float4({}) * (1.0 / 65535.0);", dst_var, u)
                       : std::format("float4 {} = float4({});", dst_var, u));
        }
        break;
      }
      case VertexFormat::k_10_11_11: {
        const std::string w = std::format("w{}", temp_counter++);
        Line(std::format("uint {} = {};", w, load_w(0)));
        if (is_signed) {
          Line(std::format(
              "float4 {} = float4(max(-1.0, float(int({} << 21) >> 21) * (1.0 / 1023.0)), max(-1.0, float(int({} << 10) >> 21) * (1.0 / 1023.0)), max(-1.0, float(int({}) >> 22) * (1.0 / 511.0)), 1.0);",
              dst_var, w, w, w));
        } else {
          Line(std::format(
              "float4 {} = float4(float({} & 0x7FFu) * (1.0 / 2047.0), float(({} >> 11) & 0x7FFu) * (1.0 / 2047.0), float(({} >> 22) & 0x3FFu) * (1.0 / 1023.0), 1.0);",
              dst_var, w, w, w));
        }
        break;
      }
      case VertexFormat::k_11_11_10: {
        const std::string w = std::format("w{}", temp_counter++);
        Line(std::format("uint {} = {};", w, load_w(0)));
        if (is_signed) {
          Line(std::format(
              "float4 {} = float4(max(-1.0, float(int({} << 22) >> 22) * (1.0 / 511.0)), max(-1.0, float(int({} << 11) >> 21) * (1.0 / 1023.0)), max(-1.0, float(int({}) >> 21) * (1.0 / 1023.0)), 1.0);",
              dst_var, w, w, w));
        } else {
          Line(std::format(
              "float4 {} = float4(float({} & 0x3FFu) * (1.0 / 1023.0), float(({} >> 10) & 0x7FFu) * (1.0 / 2047.0), float(({} >> 21) & 0x7FFu) * (1.0 / 2047.0), 1.0);",
              dst_var, w, w, w));
        }
        break;
      }
      case VertexFormat::k_32:
        Line(std::format("float4 {} = float4({}({}), 0.0, 0.0, 1.0);", dst_var,
                         is_signed ? "float(asint" : "float", load_w(0) + ")"));
        break;
      case VertexFormat::k_32_32:
        if (is_signed) {
          Line(std::format("float4 {} = float4(float(asint({})), float(asint({})), 0.0, 1.0);",
                           dst_var, load_w(0), load_w(1)));
        } else {
          Line(std::format("float4 {} = float4(float({}), float({}), 0.0, 1.0);", dst_var,
                           load_w(0), load_w(1)));
        }
        break;
      case VertexFormat::k_32_32_32_32:
        if (is_signed) {
          Line(std::format(
              "float4 {} = float4(float(asint({})), float(asint({})), float(asint({})), float(asint({})));",
              dst_var, load_w(0), load_w(1), load_w(2), load_w(3)));
        } else {
          Line(std::format("float4 {} = float4(float({}), float({}), float({}), float({}));",
                           dst_var, load_w(0), load_w(1), load_w(2), load_w(3)));
        }
        break;
      default:
        // Unpatched FX9 template slot (VertexFormat::kUndefined == 0) fallback
        Line(std::format(
            "float4 {} = float4(asfloat({}), asfloat({}), asfloat({}), asfloat({})); /* fmt={} */",
            dst_var, load_w(0), load_w(1), load_w(2), load_w(3), static_cast<u32>(fmt)));
        break;
    }

    if (vf.GetExpAdjust() != 0) {
      const float scale = std::ldexp(1.0f, vf.GetExpAdjust());
      Line(std::format("{} *= {};", dst_var, FormatFloat(scale)));
    }
  }

  void ApplyFetchDestSwizzle(const std::string& dst_reg_expr, u32 dst_swiz,
                             const std::string& src_var) {
    for (u32 c = 0; c < 4; ++c) {
      const FetchDestinationSwizzle sw = GetFetchDestinationComponentSwizzle(dst_swiz, c);
      if (sw == FetchDestinationSwizzle::kKeep) continue;
      const char dc = kCompChars[c];
      switch (sw) {
        case FetchDestinationSwizzle::kX:
          Line(std::format("{}.{} = {}.x;", dst_reg_expr, dc, src_var));
          break;
        case FetchDestinationSwizzle::kY:
          Line(std::format("{}.{} = {}.y;", dst_reg_expr, dc, src_var));
          break;
        case FetchDestinationSwizzle::kZ:
          Line(std::format("{}.{} = {}.z;", dst_reg_expr, dc, src_var));
          break;
        case FetchDestinationSwizzle::kW:
          Line(std::format("{}.{} = {}.w;", dst_reg_expr, dc, src_var));
          break;
        case FetchDestinationSwizzle::k0:
          Line(std::format("{}.{} = 0.0;", dst_reg_expr, dc));
          break;
        case FetchDestinationSwizzle::k1:
          Line(std::format("{}.{} = 1.0;", dst_reg_expr, dc));
          break;
        default:
          break;
      }
    }
  }

  bool EmitFetchInstruction(const FetchInstruction& fi, u32 slot) {
    const FetchOpcode fop = fi.GetOpcode();
    const bool pred = fi.IsPredicated();
    if (pred) {
      Line(std::format("if ({}) {{", fi.GetPredicateCondition() ? "p0" : "!p0"));
      ++indent;
    }

    if (opts.emit_debug_comments) {
      Line(std::format("// [fetch slot {}] op={}", slot, static_cast<u32>(fop)));
    }

    if (fop == FetchOpcode::kVertexFetch) {
      const auto& vf = fi.GetVertexFetch();
      if (!vf.IsMiniFetch()) {
        last_vfetch_const = vf.GetFetchConstantIndex();
        last_vfetch_stride = vf.GetStride();
        last_vfetch_src_reg = vf.GetSrcReg();
        last_vfetch_src_swiz = vf.GetSrcSwizzle();
        last_vfetch_src_rel = vf.IsSrcRelative();
        has_last_vfetch = true;
      }
      const u32 srv_idx = vfetch_slot_to_srv.at(last_vfetch_const);
      const std::string src_f = std::format("{}.{}", RegExpr(last_vfetch_src_reg, last_vfetch_src_rel),
                                            kCompChars[last_vfetch_src_swiz & 3u]);
      const std::string idx_expr = vf.IsIndexRounded()
                                       ? std::format("uint(max(0.0, floor({} + 0.5)))", src_f)
                                       : std::format("uint(max(0.0, floor({})))", src_f);
      const i32 dw_offset = vf.GetOffset();
      const std::string base_dw = std::format("({} * {}u + uint({}))", idx_expr,
                                              last_vfetch_stride, dw_offset);
      const std::string tmp = std::format("vf{}", temp_counter++);
      EmitVfetchUnpack(vf, srv_idx, tmp, base_dw);
      ApplyFetchDestSwizzle(RegExpr(vf.GetDest(), vf.IsDestRelative()), vf.GetDestSwizzle(), tmp);
    } else if (fop == FetchOpcode::kTextureFetch) {
      const auto& tf = fi.GetTextureFetch();
      const u32 s = tf.GetFetchConstantIndex();
      const FetchOpDimension dim = tf.GetDimension();
      const std::string src_reg = RegExpr(tf.GetSrcReg(), tf.IsSrcRelative());
      const u32 sw = tf.GetSrcSwizzle();
      const char sx = kCompChars[(sw >> 0) & 3u];
      const char sy = kCompChars[(sw >> 2) & 3u];
      const char sz = kCompChars[(sw >> 4) & 3u];
      const float ox = tf.GetOffsetX();
      const float oy = tf.GetOffsetY();
      const float oz = tf.GetOffsetZ();
      const float bias = tf.GetLODBias();

      std::string bias_expr = std::format("n09_tex_inv_size[{}].w", s);
      if (bias != 0.0f) {
        bias_expr = std::format("({} + {})", FormatFloat(bias), bias_expr);
      }

      std::string tex_name;
      std::string coord_expr;
      switch (dim) {
        case FetchOpDimension::k1D:
          tex_name = std::format("n09_tex1d_{}", s);
          coord_expr = std::format("{}.{}", src_reg, sx);
          if (ox != 0.0f) {
            coord_expr = std::format("({} + {} * n09_tex_inv_size[{}].x)", coord_expr,
                                     FormatFloat(ox), s);
          }
          break;
        case FetchOpDimension::k2D:
          tex_name = std::format("n09_tex2d_{}", s);
          coord_expr = std::format("{}.{}{}", src_reg, sx, sy);
          if (ox != 0.0f || oy != 0.0f) {
            coord_expr = std::format("({} + float2({}, {}) * n09_tex_inv_size[{}].xy)", coord_expr,
                                     FormatFloat(ox), FormatFloat(oy), s);
          }
          break;
        case FetchOpDimension::k3DOrStacked:
          tex_name = std::format("n09_tex3d_{}", s);
          coord_expr = std::format("{}.{}{}{}", src_reg, sx, sy, sz);
          if (ox != 0.0f || oy != 0.0f || oz != 0.0f) {
            coord_expr = std::format("({} + float3({}, {}, {}) * n09_tex_inv_size[{}].xyz)",
                                     coord_expr, FormatFloat(ox), FormatFloat(oy), FormatFloat(oz),
                                     s);
          }
          break;
        case FetchOpDimension::kCube:
          tex_name = std::format("n09_texcube_{}", s);
          if (ox != 0.0f || oy != 0.0f) {
            coord_expr = std::format(
                "float3({}.{}{} - 1.0 + float2({}, {}) * n09_tex_inv_size[{}].xy, clamp(floor(abs({}.{})), 0.0, 5.0))",
                src_reg, sx, sy, FormatFloat(ox), FormatFloat(oy), s, src_reg, sz);
          } else {
            coord_expr = std::format("float3({}.{}{} - 1.0, clamp(floor(abs({}.{})), 0.0, 5.0))",
                                     src_reg, sx, sy, src_reg, sz);
          }
          break;
      }

      const std::string samp = std::format("n09_samp_{}", s);
      std::string sample_call;
      if (tf.IsRegisterLODUsed()) {
        sample_call = std::format("{}.SampleLevel({}, {}, n09_tex_lod + {})", tex_name, samp,
                                  coord_expr, bias_expr);
      } else if (!tf.IsComputedLODUsed() || opts.stage == ShaderStage::kVertex) {
        sample_call = std::format("{}.SampleLevel({}, {}, {})", tex_name, samp, coord_expr,
                                  bias_expr);
      } else if (bias != 0.0f) {
        sample_call = std::format("{}.SampleBias({}, {}, {})", tex_name, samp, coord_expr,
                                  bias_expr);
      } else {
        // SampleBias with 0 runtime bias matches Sample cleanly; keep Sample when possible.
        sample_call = std::format("{}.Sample({}, {})", tex_name, samp, coord_expr);
      }

      const std::string tmp = std::format("tf{}", temp_counter++);
      Line(std::format("float4 {} = n09_post_tfetch({}, n09_tex_swizzle[{}]);", tmp, sample_call,
                       s));
      ApplyFetchDestSwizzle(RegExpr(tf.GetDest(), tf.IsDestRelative()), tf.GetDestSwizzle(), tmp);
    } else if (fop == FetchOpcode::kSetTextureLOD) {
      const auto& tf = fi.GetTextureFetch();
      const char sx = kCompChars[tf.GetSrcSwizzle() & 3u];
      Line(std::format("n09_tex_lod = {}.{};", RegExpr(tf.GetSrcReg(), tf.IsSrcRelative()), sx));
    } else if (fop == FetchOpcode::kGetTextureBorderColorFrac ||
               fop == FetchOpcode::kGetTextureComputedLOD ||
               fop == FetchOpcode::kGetTextureGradients ||
               fop == FetchOpcode::kGetTextureWeights) {
      const std::string tmp = std::format("tf{}", temp_counter++);
      Line(std::format("float4 {} = float4(0.0, 0.0, 0.0, 0.0);", tmp));
      ApplyFetchDestSwizzle(RegExpr(fi.GetDest(), fi.IsDestRelative()), fi.GetDestSwizzle(), tmp);
    } else if (fop == FetchOpcode::kSetTextureGradientsHorz ||
               fop == FetchOpcode::kSetTextureGradientsVert) {
      Line("// setTexGrad (no-op fallback)");
    }

    if (pred) {
      --indent;
      Line("}");
    }
    return true;
  }

  // ---- ALU instruction emitter ----
  void EmitVectorOp(const AluInstruction& alu, std::string& v_name,
                    std::vector<std::string>& side_effects) {
    const AluVectorOpcode vop = alu.GetVectorOpcode();
    const u32 vcnt = VectorOpOperandCount(vop);
    std::array<ParsedOp, 3> ops{};
    for (u32 i = 0; i < vcnt; ++i) {
      ops[i] = DecodeAluOperand(alu, i + 1);
    }
    v_name = std::format("v{}", temp_counter++);
    auto o = [&](u32 i, u32 cnt = 4) { return FormatOp(ops[i], cnt); };

    switch (vop) {
      case AluVectorOpcode::kAdd:
        Line(std::format("float4 {} = {} + {};", v_name, o(0), o(1)));
        break;
      case AluVectorOpcode::kMul:
        Line(std::format("float4 {} = {} * {};", v_name, o(0), o(1)));
        break;
      case AluVectorOpcode::kMax:
        Line(std::format("float4 {} = max({}, {});", v_name, o(0), o(1)));
        break;
      case AluVectorOpcode::kMin:
        Line(std::format("float4 {} = min({}, {});", v_name, o(0), o(1)));
        break;
      case AluVectorOpcode::kSeq:
        Line(std::format("float4 {} = float4({} == {});", v_name, o(0), o(1)));
        break;
      case AluVectorOpcode::kSgt:
        Line(std::format("float4 {} = float4({} > {});", v_name, o(0), o(1)));
        break;
      case AluVectorOpcode::kSge:
        Line(std::format("float4 {} = float4({} >= {});", v_name, o(0), o(1)));
        break;
      case AluVectorOpcode::kSne:
        Line(std::format("float4 {} = float4({} != {});", v_name, o(0), o(1)));
        break;
      case AluVectorOpcode::kFrc:
        Line(std::format("float4 {} = frac({});", v_name, o(0)));
        break;
      case AluVectorOpcode::kTrunc:
        Line(std::format("float4 {} = trunc({});", v_name, o(0)));
        break;
      case AluVectorOpcode::kFloor:
        Line(std::format("float4 {} = floor({});", v_name, o(0)));
        break;
      case AluVectorOpcode::kMad:
        Line(std::format("float4 {} = ({} * {}) + {};", v_name, o(0), o(1), o(2)));
        break;
      case AluVectorOpcode::kCndEq:
        Line(std::format("float4 {} = ({} == 0.0) ? {} : {};", v_name, o(0), o(1), o(2)));
        break;
      case AluVectorOpcode::kCndGe:
        Line(std::format("float4 {} = ({} >= 0.0) ? {} : {};", v_name, o(0), o(1), o(2)));
        break;
      case AluVectorOpcode::kCndGt:
        Line(std::format("float4 {} = ({} > 0.0) ? {} : {};", v_name, o(0), o(1), o(2)));
        break;
      case AluVectorOpcode::kDp4:
        Line(std::format("float4 {} = (dot({}, {})).xxxx;", v_name, o(0), o(1)));
        break;
      case AluVectorOpcode::kDp3:
        Line(std::format("float4 {} = (dot({}, {})).xxxx;", v_name, o(0, 3), o(1, 3)));
        break;
      case AluVectorOpcode::kDp2Add:
        Line(std::format("float4 {} = (dot({}, {}) + {}).xxxx;", v_name, o(0, 2), o(1, 2),
                         FormatOpComp(ops[2], ops[2].comps[0])));
        break;
      case AluVectorOpcode::kCube:
        Line(std::format("float4 {} = n09_cube(float4(({}).zwx, 0.0));", v_name, o(0)));
        break;
      case AluVectorOpcode::kMax4: {
        const std::string va = std::format("va{}", temp_counter++);
        Line(std::format("float4 {} = {};", va, o(0)));
        Line(std::format("float4 {} = (max(max({}.x, {}.y), max({}.z, {}.w))).xxxx;", v_name, va,
                         va, va, va));
        break;
      }
      case AluVectorOpcode::kSetpEqPush:
      case AluVectorOpcode::kSetpNePush:
      case AluVectorOpcode::kSetpGtPush:
      case AluVectorOpcode::kSetpGePush: {
        const char* cmp = (vop == AluVectorOpcode::kSetpEqPush)   ? "=="
                          : (vop == AluVectorOpcode::kSetpNePush) ? "!="
                          : (vop == AluVectorOpcode::kSetpGtPush) ? ">"
                                                                  : ">=";
        const std::string a = std::format("pa{}", temp_counter++);
        const std::string b = std::format("pb{}", temp_counter++);
        Line(std::format("float4 {} = {};", a, o(0)));
        Line(std::format("float4 {} = {};", b, o(1)));
        Line(std::format("float4 {} = (({}.x == 0.0 && {}.x {} 0.0) ? 0.0 : ({}.x + 1.0)).xxxx;",
                         v_name, a, b, cmp, a));
        side_effects.push_back(std::format("p0 = ({}.w == 0.0 && {}.w {} 0.0);", a, b, cmp));
        break;
      }
      case AluVectorOpcode::kKillEq:
      case AluVectorOpcode::kKillGt:
      case AluVectorOpcode::kKillGe:
      case AluVectorOpcode::kKillNe: {
        const char* cmp = (vop == AluVectorOpcode::kKillEq)   ? "=="
                          : (vop == AluVectorOpcode::kKillGt) ? ">"
                          : (vop == AluVectorOpcode::kKillGe) ? ">="
                                                              : "!=";
        const std::string k = std::format("vk{}", temp_counter++);
        Line(std::format("bool {} = any({} {} {});", k, o(0), cmp, o(1)));
        Line(std::format("float4 {} = ({} ? 1.0 : 0.0).xxxx;", v_name, k));
        if (opts.stage == ShaderStage::kPixel) {
          side_effects.push_back(std::format("if ({}) discard;", k));
        }
        break;
      }
      case AluVectorOpcode::kDst: {
        const std::string a = std::format("da{}", temp_counter++);
        const std::string b = std::format("db{}", temp_counter++);
        Line(std::format("float4 {} = {};", a, o(0)));
        Line(std::format("float4 {} = {};", b, o(1)));
        Line(std::format("float4 {} = float4(1.0, {}.y * {}.y, {}.z, {}.w);", v_name, a, b, a, b));
        break;
      }
      case AluVectorOpcode::kMaxA: {
        const std::string a = std::format("ma{}", temp_counter++);
        const std::string b = std::format("mb{}", temp_counter++);
        Line(std::format("float4 {} = {};", a, o(0)));
        Line(std::format("float4 {} = {};", b, o(1)));
        Line(std::format("float4 {} = max({}, {});", v_name, a, b));
        side_effects.push_back(
            std::format("a0 = clamp(int(floor({}.w + 0.5)), -256, 255);", a));
        break;
      }
      default:
        Line(std::format("float4 {} = float4(0.0, 0.0, 0.0, 0.0); /* vop={} */", v_name,
                         static_cast<u32>(vop)));
        break;
    }

    if (alu.IsVectorClamped()) {
      Line(std::format("{} = saturate({});", v_name, v_name));
    }
  }

  void EmitScalarOp(const AluInstruction& alu, std::string& s_name,
                    std::vector<std::string>& side_effects) {
    const AluScalarOpcode sop = alu.GetScalarOpcode();
    const u32 scnt = ScalarOpOperandCount(sop);
    s_name = std::format("s{}", temp_counter++);

    std::string a_expr, b_expr;
    if (scnt == 1) {
      ParsedOp op = DecodeAluOperand(alu, 3);
      // Scalar `a` is W (component 3); two-component `b` is X (component 0)
      // (or Z of src3 in VS when co-issued with MAD per SelectScalarOperands).
      u32 comp_a = op.comps[3];
      u32 comp_b = op.comps[0];
      if (ScalarOpIsTwoComponent(sop) && alu.GetVectorOpcode() == AluVectorOpcode::kMad &&
          opts.stage == ShaderStage::kVertex) {
        comp_b = op.comps[2];
      }
      a_expr = FormatOpComp(op, comp_a);
      b_expr = FormatOpComp(op, comp_b);
    } else if (scnt == 2) {
      // Exact Xenos mulsc/addsc/subsc decoding (verified from translator.cpp:1410-1505)
      const u32 src3_swiz = alu.GetSrcSwizzle(3);
      const u32 c_comp = AluInstruction::GetSwizzledComponentIndex(src3_swiz, 3);
      const u32 t_comp = AluInstruction::GetSwizzledComponentIndex(src3_swiz, 0);
      ParsedOp const_op;
      const_op.is_temp = false;
      const_op.index = alu.GetSrcReg(3);
      const_op.is_rel = alu.IsSrcConstAddressed(3);
      const_op.rel_a0 = alu.IsConstAddressRegisterRelative();
      const_op.is_abs = alu.HasAbsConstants();
      const_op.is_neg = alu.IsSrcNegated(3);

      ParsedOp temp_op;
      temp_op.is_temp = true;
      temp_op.index = alu.GetScalarConstRegOpSrcTempReg();
      temp_op.is_abs = alu.HasAbsConstants();
      temp_op.is_neg = alu.IsSrcNegated(3);

      if (c_comp == t_comp) {
        a_expr = FormatOpComp(temp_op, t_comp);
        b_expr = a_expr;
      } else {
        a_expr = FormatOpComp(const_op, c_comp);
        b_expr = FormatOpComp(temp_op, t_comp);
      }
    }

    switch (sop) {
      case AluScalarOpcode::kAdds:
        Line(std::format("float {} = {} + {};", s_name, a_expr, b_expr));
        break;
      case AluScalarOpcode::kAddsPrev:
        Line(std::format("float {} = {} + ps;", s_name, a_expr));
        break;
      case AluScalarOpcode::kMuls:
        Line(std::format("float {} = {} * {};", s_name, a_expr, b_expr));
        break;
      case AluScalarOpcode::kMulsPrev:
        Line(std::format("float {} = {} * ps;", s_name, a_expr));
        break;
      case AluScalarOpcode::kMulsPrev2: {
        const std::string sa = std::format("sa{}", temp_counter++);
        const std::string sb = std::format("sb{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = {};", sb, b_expr));
        Line(std::format(
            "float {} = (ps == -3.402823466e+38 || !isfinite(ps) || !isfinite({}) || {} <= 0.0) ? -3.402823466e+38 : ({} * ps);",
            s_name, sb, sb, sa));
        break;
      }
      case AluScalarOpcode::kMaxs:
        Line(std::format("float {} = max({}, {});", s_name, a_expr, b_expr));
        break;
      case AluScalarOpcode::kMins:
        Line(std::format("float {} = min({}, {});", s_name, a_expr, b_expr));
        break;
      case AluScalarOpcode::kSeqs:
        Line(std::format("float {} = ({} == 0.0) ? 1.0 : 0.0;", s_name, a_expr));
        break;
      case AluScalarOpcode::kSgts:
        Line(std::format("float {} = ({} > 0.0) ? 1.0 : 0.0;", s_name, a_expr));
        break;
      case AluScalarOpcode::kSges:
        Line(std::format("float {} = ({} >= 0.0) ? 1.0 : 0.0;", s_name, a_expr));
        break;
      case AluScalarOpcode::kSnes:
        Line(std::format("float {} = ({} != 0.0) ? 1.0 : 0.0;", s_name, a_expr));
        break;
      case AluScalarOpcode::kFrcs:
        Line(std::format("float {} = frac({});", s_name, a_expr));
        break;
      case AluScalarOpcode::kTruncs:
        Line(std::format("float {} = trunc({});", s_name, a_expr));
        break;
      case AluScalarOpcode::kFloors:
        Line(std::format("float {} = floor({});", s_name, a_expr));
        break;
      case AluScalarOpcode::kExp: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} == 0.0) ? 1.0 : exp2({});", s_name, sa, sa));
        break;
      }
      case AluScalarOpcode::kLogc: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} == 1.0) ? 0.0 : max(log2({}), -3.402823466e+38);", s_name,
                         sa, sa));
        break;
      }
      case AluScalarOpcode::kLog: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} == 1.0) ? 0.0 : log2({});", s_name, sa, sa));
        break;
      }
      case AluScalarOpcode::kRcpc: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format(
            "float {} = clamp(({} == 1.0) ? 1.0 : rcp({}), -3.402823466e+38, 3.402823466e+38);",
            s_name, sa, sa));
        break;
      }
      case AluScalarOpcode::kRcpf: {
        const std::string sa = std::format("sa{}", temp_counter++);
        const std::string rt = std::format("rt{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} == 1.0) ? 1.0 : rcp({});", rt, sa, sa));
        Line(std::format("float {} = isinf({}) ? 0.0 : {};", s_name, rt, rt));
        break;
      }
      case AluScalarOpcode::kRcp: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} == 1.0) ? 1.0 : rcp({});", s_name, sa, sa));
        break;
      }
      case AluScalarOpcode::kRsqc: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format(
            "float {} = clamp(({} == 1.0) ? 1.0 : rsqrt({}), -3.402823466e+38, 3.402823466e+38);",
            s_name, sa, sa));
        break;
      }
      case AluScalarOpcode::kRsqf: {
        const std::string sa = std::format("sa{}", temp_counter++);
        const std::string rt = std::format("rt{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} == 1.0) ? 1.0 : rsqrt({});", rt, sa, sa));
        Line(std::format("float {} = isinf({}) ? 0.0 : {};", s_name, rt, rt));
        break;
      }
      case AluScalarOpcode::kRsq: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} == 1.0) ? 1.0 : rsqrt({});", s_name, sa, sa));
        break;
      }
      case AluScalarOpcode::kMaxAs: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = max({}, {});", s_name, sa, b_expr));
        side_effects.push_back(std::format("a0 = clamp(int(floor({} + 0.5)), -256, 255);", sa));
        break;
      }
      case AluScalarOpcode::kMaxAsf: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = max({}, {});", s_name, sa, b_expr));
        side_effects.push_back(std::format("a0 = clamp(int(floor({})), -256, 255);", sa));
        break;
      }
      case AluScalarOpcode::kSubs:
        Line(std::format("float {} = {} - {};", s_name, a_expr, b_expr));
        break;
      case AluScalarOpcode::kSubsPrev:
        Line(std::format("float {} = {} - ps;", s_name, a_expr));
        break;
      case AluScalarOpcode::kSetpEq:
      case AluScalarOpcode::kSetpNe:
      case AluScalarOpcode::kSetpGt:
      case AluScalarOpcode::kSetpGe: {
        const char* cmp = (sop == AluScalarOpcode::kSetpEq)   ? "=="
                          : (sop == AluScalarOpcode::kSetpNe) ? "!="
                          : (sop == AluScalarOpcode::kSetpGt) ? ">"
                                                              : ">=";
        const std::string sp = std::format("sp{}", temp_counter++);
        Line(std::format("bool {} = ({} {} 0.0);", sp, a_expr, cmp));
        Line(std::format("float {} = {} ? 0.0 : 1.0;", s_name, sp));
        side_effects.push_back(std::format("p0 = {};", sp));
        break;
      }
      case AluScalarOpcode::kSetpInv: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} == 1.0) ? 0.0 : (({} == 0.0) ? 1.0 : {});", s_name, sa, sa,
                         sa));
        side_effects.push_back(std::format("p0 = ({} == 1.0);", sa));
        break;
      }
      case AluScalarOpcode::kSetpPop: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} - 1.0 <= 0.0) ? 0.0 : ({} - 1.0);", s_name, sa, sa));
        side_effects.push_back(std::format("p0 = ({} - 1.0 <= 0.0);", sa));
        break;
      }
      case AluScalarOpcode::kSetpClr:
        Line(std::format("float {} = 3.402823466e+38;", s_name));
        side_effects.push_back("p0 = false;");
        break;
      case AluScalarOpcode::kSetpRstr: {
        const std::string sa = std::format("sa{}", temp_counter++);
        Line(std::format("float {} = {};", sa, a_expr));
        Line(std::format("float {} = ({} == 0.0) ? 0.0 : {};", s_name, sa, sa));
        side_effects.push_back(std::format("p0 = ({} == 0.0);", sa));
        break;
      }
      case AluScalarOpcode::kKillsEq:
      case AluScalarOpcode::kKillsGt:
      case AluScalarOpcode::kKillsGe:
      case AluScalarOpcode::kKillsNe:
      case AluScalarOpcode::kKillsOne: {
        const std::string sk = std::format("sk{}", temp_counter++);
        if (sop == AluScalarOpcode::kKillsOne) {
          Line(std::format("bool {} = ({} == 1.0);", sk, a_expr));
        } else {
          const char* cmp = (sop == AluScalarOpcode::kKillsEq)   ? "=="
                            : (sop == AluScalarOpcode::kKillsGt) ? ">"
                            : (sop == AluScalarOpcode::kKillsGe) ? ">="
                                                                 : "!=";
          Line(std::format("bool {} = ({} {} 0.0);", sk, a_expr, cmp));
        }
        Line(std::format("float {} = {} ? 1.0 : 0.0;", s_name, sk));
        if (opts.stage == ShaderStage::kPixel) {
          side_effects.push_back(std::format("if ({}) discard;", sk));
        }
        break;
      }
      case AluScalarOpcode::kSqrt:
        Line(std::format("float {} = sqrt({});", s_name, a_expr));
        break;
      case AluScalarOpcode::kMulsc0:
      case AluScalarOpcode::kMulsc1:
        Line(std::format("float {} = {} * {};", s_name, a_expr, b_expr));
        break;
      case AluScalarOpcode::kAddsc0:
      case AluScalarOpcode::kAddsc1:
        Line(std::format("float {} = {} + {};", s_name, a_expr, b_expr));
        break;
      case AluScalarOpcode::kSubsc0:
      case AluScalarOpcode::kSubsc1:
        Line(std::format("float {} = {} - {};", s_name, a_expr, b_expr));
        break;
      case AluScalarOpcode::kSin:
        Line(std::format("float {} = sin({});", s_name, a_expr));
        break;
      case AluScalarOpcode::kCos:
        Line(std::format("float {} = cos({});", s_name, a_expr));
        break;
      case AluScalarOpcode::kRetainPrev:
        Line(std::format("float {} = ps;", s_name));
        break;
      default:
        Line(std::format("float {} = 0.0; /* sop={} */", s_name, static_cast<u32>(sop)));
        break;
    }

    if (alu.IsScalarClamped()) {
      Line(std::format("{} = saturate({});", s_name, s_name));
    }
  }

  void EmitAluInstruction(const AluInstruction& alu, AllocType cur_alloc, u32 slot) {
    const auto vop = alu.GetVectorOpcode();
    const auto sop = alu.GetScalarOpcode();
    const u32 vwm = alu.GetVectorWriteMask();
    const u32 swm = alu.GetScalarWriteMask();
    const bool is_exp = alu.IsExport();
    const bool v_active = (vwm != 0) || VectorOpHasSideEffect(vop);
    const bool s_active = (swm != 0) || ScalarOpHasSideEffect(sop);
    const bool s_updates_ps = (sop != AluScalarOpcode::kRetainPrev);

    if (!v_active && !s_active && !is_exp) return;

    if (opts.emit_debug_comments) {
      Line(std::format("// [alu slot {}] vop={} sop={} vwm={} swm={} exp={}", slot,
                       static_cast<u32>(vop), static_cast<u32>(sop), vwm, swm, is_exp ? 1 : 0));
    }

    const bool pred = alu.IsPredicated();
    if (pred) {
      Line(std::format("if ({}) {{", alu.GetPredicateCondition() ? "p0" : "!p0"));
      ++indent;
    }

    std::string v_name, s_name;
    std::vector<std::string> v_effects, s_effects;

    // Evaluate both operations BEFORE writing any destination register (exact co-issue rule).
    if (v_active) {
      EmitVectorOp(alu, v_name, v_effects);
    }
    if (s_active) {
      EmitScalarOp(alu, s_name, s_effects);
    }

    // If both vector and scalar write p0, vector wins (per hlsl_translator_alu.cpp:497).
    const bool both_pred = VectorOpWritesPredicate(vop) && ScalarOpWritesPredicate(sop);

    if (is_exp) {
      const std::string target = ExportTargetName(cur_alloc, alu.GetVectorDest());
      const u32 v_exp_mask = alu.GetVectorOpResultWriteMask();
      const u32 s_exp_mask = alu.GetScalarOpResultWriteMask();
      const u32 c0_mask = alu.GetConstant0WriteMask();
      const u32 c1_mask = alu.GetConstant1WriteMask();

      if (v_exp_mask != 0 && v_active) {
        const std::string ms = MaskStr(v_exp_mask);
        Line(std::format("{}.{} = {}.{};", target, ms, v_name, ms));
      }
      if (s_exp_mask != 0) {
        const std::string ms = MaskStr(s_exp_mask);
        Line(std::format("{}.{} = {};", target, ms, s_active ? s_name : "ps"));
      }
      if (c0_mask != 0) {
        Line(std::format("{}.{} = 0.0;", target, MaskStr(c0_mask)));
      }
      if (c1_mask != 0) {
        Line(std::format("{}.{} = 1.0;", target, MaskStr(c1_mask)));
      }
    } else {
      if (vwm != 0 && v_active) {
        const std::string dst = RegExpr(alu.GetVectorDest(), alu.IsVectorDestRelative());
        const std::string ms = MaskStr(vwm);
        Line(std::format("{}.{} = {}.{};", dst, ms, v_name, ms));
      }
      if (swm != 0 && s_active) {
        const std::string dst = RegExpr(alu.GetScalarDest(), alu.IsScalarDestRelative());
        const std::string ms = MaskStr(swm);
        Line(std::format("{}.{} = {};", dst, ms, s_name));
      }
    }

    for (const auto& ef : v_effects) Line(ef);
    for (const auto& ef : s_effects) {
      if (both_pred && ef.starts_with("p0 = ")) continue;
      Line(ef);
    }

    if (s_active && s_updates_ps && uses_prev_scalar) {
      Line(std::format("ps = {};", s_name));
    }

    if (pred) {
      --indent;
      Line("}");
    }
  }

  bool EmitExecInstructions(const ControlFlowInstruction& cf, AllocType cur_alloc) {
    const u32 addr = cf.exec.GetAddress();
    const u32 cnt = cf.exec.GetCount();
    const u32 seq = cf.exec.GetSequence();

    for (u32 j = 0; j < cnt; ++j) {
      const u32 slot = addr + j;
      if (slot >= total_slots) {
        Fail(std::format("EXEC out of bounds at slot {}", slot));
        return false;
      }
      const bool is_fetch = ((seq >> (j * 2)) & 1u) != 0u;
      const u32* inst = dwords + slot * 3;
      if (is_fetch) {
        FetchInstruction fi{};
        std::memcpy(&fi, inst, sizeof(fi));
        if (!EmitFetchInstruction(fi, slot)) return false;
      } else {
        AluInstruction alu{};
        std::memcpy(&alu, inst, sizeof(alu));
        EmitAluInstruction(alu, cur_alloc, slot);
      }
    }
    return true;
  }

  // ---- Pass 3: Emit control flow + shader body ----
  bool EmitBody() {
    has_last_vfetch = false;
    if (!out.has_cond_jmp && !out.has_loops && !out.has_backward_jumps) {
      // Fast Path A: straight-line CF (zero branches, zero loop overhead)
      AllocType cur_alloc = AllocType::kNone;
      for (u32 ci = 0; ci < cfs.size(); ++ci) {
        if (!reachable_cfs.count(ci)) continue;
        const auto& cf = cfs[ci];
        const auto op = cf.GetOpcode();
        if (op == ControlFlowOpcode::kAlloc) {
          cur_alloc = cf.alloc.GetAllocType();
        } else if (op == ControlFlowOpcode::kExec || op == ControlFlowOpcode::kExecEnd) {
          if (!EmitExecInstructions(cf, cur_alloc)) return false;
          if (op == ControlFlowOpcode::kExecEnd) break;
        } else if (IsCfCondExec(op)) {
          Line(std::format("if ({}n09_bool({}u)) {{", cf.cond_exec.GetCondition() ? "" : "!",
                           cf.cond_exec.GetBoolAddress()));
          ++indent;
          if (!EmitExecInstructions(cf, cur_alloc)) return false;
          --indent;
          Line("}");
        } else if (IsCfCondExecPred(op)) {
          Line(std::format("if ({}p0) {{", cf.cond_exec_pred.GetCondition() ? "" : "!"));
          ++indent;
          if (!EmitExecInstructions(cf, cur_alloc)) return false;
          --indent;
          Line("}");
        }
      }
      return true;
    }

    // Fast Path B (forward-only COND_JMP / conditional *_END -> flat linear if (cf_pc == id))
    // Fallback Path C (backward jumps / loops -> [loop] while (cf_pc != 0xFFFFFFFFu))
    std::vector<u32> sorted_cfs(reachable_cfs.begin(), reachable_cfs.end());
    std::set<u32> leaders;
    leaders.insert(0);
    for (u32 ci : sorted_cfs) {
      const auto& cf = cfs[ci];
      const auto op = cf.GetOpcode();
      if (op == ControlFlowOpcode::kCondJmp) {
        leaders.insert(cf.cond_jmp.GetAddress());
        if (!cf.cond_jmp.IsUnconditional()) leaders.insert(ci + 1);
      } else if (op == ControlFlowOpcode::kExecEnd || op == ControlFlowOpcode::kCondExecEnd ||
                 op == ControlFlowOpcode::kCondExecPredEnd ||
                 op == ControlFlowOpcode::kCondExecPredCleanEnd) {
        leaders.insert(ci + 1);
      } else if (op == ControlFlowOpcode::kLoopStart) {
        leaders.insert(cf.loop_start.GetAddress());
        leaders.insert(ci + 1);
      } else if (op == ControlFlowOpcode::kLoopEnd) {
        leaders.insert(cf.loop_end.GetAddress());
        leaders.insert(ci + 1);
      } else if (op == ControlFlowOpcode::kCondCall) {
        leaders.insert(cf.cond_call.GetAddress());
        leaders.insert(ci + 1);
      }
    }

    std::vector<std::vector<u32>> blocks;
    std::unordered_map<u32, u32> cf_to_block;
    for (u32 ci : sorted_cfs) {
      if (blocks.empty() || leaders.count(ci)) {
        cf_to_block[ci] = static_cast<u32>(blocks.size());
        blocks.emplace_back();
      }
      blocks.back().push_back(ci);
    }

    Line("uint cf_pc = 0u;");
    const bool use_loop = out.has_backward_jumps || out.has_loops;
    if (use_loop) {
      Line("[loop] while (cf_pc != 0xFFFFFFFFu) {");
      ++indent;
      Line("switch (cf_pc) {");
      ++indent;
    }

    for (size_t bi = 0; bi < blocks.size(); ++bi) {
      if (use_loop) {
        Line(std::format("case {}u: {{", bi));
      } else {
        Line(std::format("if (cf_pc == {}u) {{", bi));
      }
      ++indent;

      bool terminated = false;
      for (u32 ci : blocks[bi]) {
        const auto& cf = cfs[ci];
        const auto op = cf.GetOpcode();
        const AllocType cur_alloc = cf_alloc[ci];

        if (op == ControlFlowOpcode::kNop || op == ControlFlowOpcode::kMarkVSFetchDone ||
            op == ControlFlowOpcode::kAlloc) {
          continue;
        }
        if (op == ControlFlowOpcode::kExec) {
          if (!EmitExecInstructions(cf, cur_alloc)) return false;
        } else if (op == ControlFlowOpcode::kExecEnd) {
          if (!EmitExecInstructions(cf, cur_alloc)) return false;
          Line("cf_pc = 0xFFFFFFFFu;");
          terminated = true;
        } else if (IsCfCondExec(op)) {
          const bool is_end = IsControlFlowOpcodeEnd(op);
          Line(std::format("if ({}n09_bool({}u)) {{", cf.cond_exec.GetCondition() ? "" : "!",
                           cf.cond_exec.GetBoolAddress()));
          ++indent;
          if (!EmitExecInstructions(cf, cur_alloc)) return false;
          if (is_end) Line("cf_pc = 0xFFFFFFFFu;");
          --indent;
          Line("}");
          if (is_end) {
            // Fall through to next block only if condition was false
            auto it = cf_to_block.find(ci + 1);
            if (it != cf_to_block.end()) {
              Line(std::format("else {{ cf_pc = {}u; }}", it->second));
            } else {
              Line("else { cf_pc = 0xFFFFFFFFu; }");
            }
            terminated = true;
          }
        } else if (IsCfCondExecPred(op)) {
          const bool is_end = IsControlFlowOpcodeEnd(op);
          Line(std::format("if ({}p0) {{", cf.cond_exec_pred.GetCondition() ? "" : "!"));
          ++indent;
          if (!EmitExecInstructions(cf, cur_alloc)) return false;
          if (is_end) Line("cf_pc = 0xFFFFFFFFu;");
          --indent;
          Line("}");
          if (is_end) {
            auto it = cf_to_block.find(ci + 1);
            if (it != cf_to_block.end()) {
              Line(std::format("else {{ cf_pc = {}u; }}", it->second));
            } else {
              Line("else { cf_pc = 0xFFFFFFFFu; }");
            }
            terminated = true;
          }
        } else if (op == ControlFlowOpcode::kCondJmp) {
          const u32 tgt = cf.cond_jmp.GetAddress();
          auto tgt_it = cf_to_block.find(tgt);
          const u32 tgt_blk = (tgt_it != cf_to_block.end()) ? tgt_it->second : kEndPc;
          auto fall_it = cf_to_block.find(ci + 1);
          const u32 fall_blk = (fall_it != cf_to_block.end()) ? fall_it->second : kEndPc;

          if (cf.cond_jmp.IsUnconditional()) {
            Line(std::format("cf_pc = 0x{:X}u;", tgt_blk));
          } else if (cf.cond_jmp.IsPredicated()) {
            Line(std::format("cf_pc = ({}p0) ? 0x{:X}u : 0x{:X}u;",
                             cf.cond_jmp.GetCondition() ? "" : "!", tgt_blk, fall_blk));
          } else {
            Line(std::format("cf_pc = ({}n09_bool({}u)) ? 0x{:X}u : 0x{:X}u;",
                             cf.cond_jmp.GetCondition() ? "" : "!",
                             cf.cond_jmp.GetBoolAddress(), tgt_blk, fall_blk));
          }
          terminated = true;
        } else if (op == ControlFlowOpcode::kLoopStart || op == ControlFlowOpcode::kLoopEnd ||
                   op == ControlFlowOpcode::kCondCall || op == ControlFlowOpcode::kReturn) {
          // Conservative termination fallback for unreachable/unused FX9 dead stubs.
          Line("cf_pc = 0xFFFFFFFFu;");
          terminated = true;
        }
      }

      if (!terminated) {
        const u32 last_ci = blocks[bi].back();
        auto fall_it = cf_to_block.find(last_ci + 1);
        if (fall_it != cf_to_block.end()) {
          Line(std::format("cf_pc = {}u;", fall_it->second));
        } else {
          Line("cf_pc = 0xFFFFFFFFu;");
        }
      }

      --indent;
      if (use_loop) {
        Line("} break;");
      } else {
        Line("}");
      }
    }

    if (use_loop) {
      Line("default: cf_pc = 0xFFFFFFFFu; break;");
      --indent;
      Line("}");
      --indent;
      Line("}");
    }
    return true;
  }

  // ---- Assemble complete HLSL source ----
  std::string BuildHlsl() {
    std::ostringstream ss;
    ss << "// Auto-generated by n09_shader_translator ("
       << (opts.stage == ShaderStage::kVertex ? "VS" : "PS") << ")\n";
    ss << "cbuffer N09SystemCB : register(b0) {\n"
          "  float4 n09_ndc_scale;\n"
          "  float4 n09_ndc_offset;\n"
          "  uint4  n09_flags;\n"
          "  uint4  n09_bool_consts[2];\n"
          "  uint4  n09_vfetch_info[4];\n"
          "  float4 n09_tex_inv_size[16];\n"
          "  uint4  n09_tex_swizzle[16];\n"
          "};\n\n";
    ss << "cbuffer N09FloatCB : register(b1) {\n"
          "  float4 c[256];\n"
          "};\n\n";

    // Resources
    if (opts.stage == ShaderStage::kVertex && uses_vfetch) {
      for (const auto& b : out.vfetch_bindings) {
        ss << std::format("ByteAddressBuffer n09_vb{} : register(t{}, space0);\n", b.hlsl_srv_slot,
                          b.hlsl_srv_slot);
      }
      ss << '\n';
    }
    if (uses_tfetch) {
      for (const auto& b : out.texture_bindings) {
        switch (b.dim) {
          case FetchOpDimension::k1D:
            ss << std::format("Texture1D<float4> n09_tex1d_{} : register(t{}, space3);\n",
                              b.xenos_slot, b.xenos_slot);
            break;
          case FetchOpDimension::k2D:
            ss << std::format("Texture2D<float4> n09_tex2d_{} : register(t{}, space0);\n",
                              b.xenos_slot, b.xenos_slot);
            break;
          case FetchOpDimension::k3DOrStacked:
            ss << std::format("Texture3D<float4> n09_tex3d_{} : register(t{}, space1);\n",
                              b.xenos_slot, b.xenos_slot);
            break;
          case FetchOpDimension::kCube:
            ss << std::format("Texture2DArray<float4> n09_texcube_{} : register(t{}, space2);\n",
                              b.xenos_slot, b.xenos_slot);
            break;
        }
      }
      for (u32 s : sampler_slots_set) {
        ss << std::format("SamplerState n09_samp_{} : register(s{}, space0);\n", s, s);
      }
      ss << '\n';
    }

    // Helpers
    if (out.uses_bool_const) {
      ss << "bool n09_bool(uint idx) {\n"
            "  return ((n09_bool_consts[idx >> 7][(idx >> 5) & 3u] >> (idx & 31u)) & 1u) != 0u;\n"
            "}\n\n";
    }
    if (out.uses_relative_const) {
      ss << "float4 n09_const(int idx) {\n"
            "  return c[clamp(idx, 0, 255)];\n"
            "}\n\n";
    }
    if (uses_vfetch) {
      ss << "uint n09_endian_swap(uint v, uint endian) {\n"
            "  uint r = v;\n"
            "  if (endian == 1u || endian == 2u) {\n"
            "    r = ((r & 0x00FF00FFu) << 8) | ((r & 0xFF00FF00u) >> 8);\n"
            "  }\n"
            "  if (endian == 2u || endian == 3u) {\n"
            "    r = (r << 16) | (r >> 16);\n"
            "  }\n"
            "  return r;\n"
            "}\n\n"
            "uint n09_vfetch_load(ByteAddressBuffer buf, uint4 info, uint dword_offset) {\n"
            "  uint byte_off = info.x + (dword_offset << 2);\n"
            "  uint val = 0u;\n"
            "  if (info.y == 0u || (byte_off + 4u) <= info.y) {\n"
            "    val = n09_endian_swap(buf.Load(byte_off), info.z);\n"
            "  }\n"
            "  return val;\n"
            "}\n\n";
    }
    if (uses_tfetch) {
      ss << "float n09_pwl_gamma_to_linear(float g) {\n"
            "  g = saturate(g);\n"
            "  float scale, offset;\n"
            "  if (g >= 96.0 / 255.0) {\n"
            "    if (g >= 192.0 / 255.0) { scale = 8.0 / 1024.0; offset = -1024.0; }\n"
            "    else { scale = 4.0 / 1024.0; offset = -256.0; }\n"
            "  } else {\n"
            "    if (g >= 64.0 / 255.0) { scale = 2.0 / 1024.0; offset = -64.0; }\n"
            "    else { scale = 1.0 / 1024.0; offset = 0.0; }\n"
            "  }\n"
            "  float lin = g * ((255.0 * 1024.0) * scale) + offset;\n"
            "  lin += trunc(lin * scale);\n"
            "  return lin * (1.0 / 1023.0);\n"
            "}\n\n"
            "float n09_apply_sign(float x, uint sgn) {\n"
            "  float r = x;\n"
            "  if (sgn == 2u) r = x * 2.0 - 1.0;\n"
            "  else if (sgn == 3u) r = n09_pwl_gamma_to_linear(x);\n"
            "  return r;\n"
            "}\n\n"
            "float n09_pick_swiz(float4 v, uint sel) {\n"
            "  float r = 1.0;\n"
            "  if (sel == 0u) r = v.x;\n"
            "  else if (sel == 1u) r = v.y;\n"
            "  else if (sel == 2u) r = v.z;\n"
            "  else if (sel == 3u) r = v.w;\n"
            "  else if (sel == 4u) r = 0.0;\n"
            "  return r;\n"
            "}\n\n"
            "float4 n09_post_tfetch(float4 raw, uint4 swiz_sign) {\n"
            "  float4 v = float4(\n"
            "    n09_apply_sign(raw.x, (swiz_sign.y >> 0) & 3u),\n"
            "    n09_apply_sign(raw.y, (swiz_sign.y >> 2) & 3u),\n"
            "    n09_apply_sign(raw.z, (swiz_sign.y >> 4) & 3u),\n"
            "    n09_apply_sign(raw.w, (swiz_sign.y >> 6) & 3u));\n"
            "  return float4(\n"
            "    n09_pick_swiz(v, (swiz_sign.x >> 0) & 7u),\n"
            "    n09_pick_swiz(v, (swiz_sign.x >> 3) & 7u),\n"
            "    n09_pick_swiz(v, (swiz_sign.x >> 6) & 7u),\n"
            "    n09_pick_swiz(v, (swiz_sign.x >> 9) & 7u));\n"
            "}\n\n";
    }
    if (uses_cube_helper) {
      ss << "float4 n09_cube(float4 v) {\n"
            "  float x = v.x, y = v.y, z = v.z;\n"
            "  float ax = abs(x), ay = abs(y), az = abs(z);\n"
            "  float tc, sc, ma, id;\n"
            "  if (az >= ax && az >= ay) {\n"
            "    tc = -y; sc = (z < 0.0) ? -x : x; ma = 2.0 * z; id = (z < 0.0) ? 5.0 : 4.0;\n"
            "  } else if (ay >= ax) {\n"
            "    tc = (y < 0.0) ? -z : z; sc = x; ma = 2.0 * y; id = (y < 0.0) ? 3.0 : 2.0;\n"
            "  } else {\n"
            "    tc = -y; sc = (x < 0.0) ? z : -z; ma = 2.0 * x; id = (x < 0.0) ? 1.0 : 0.0;\n"
            "  }\n"
            "  return float4(tc, sc, ma, id);\n"
            "}\n\n";
    }

    // I/O structs & main signature
    if (opts.stage == ShaderStage::kVertex) {
      ss << "struct VSOut {\n"
            "  float4 pos : SV_Position;\n";
      for (u32 i = 0; i < 16; ++i) {
        if (vs_export_mask & (1u << i)) {
          ss << std::format("  float4 o{} : TEXCOORD{};\n", i, i);
        }
      }
      ss << "};\n\n";
      ss << "VSOut main(uint vertex_id : SV_VertexID) {\n";
    } else {
      ss << "struct PSIn {\n"
            "  float4 pos : SV_Position;\n";
      for (u32 i = 0; i < 16; ++i) {
        if (out.ps_interpolator_input_mask & (1u << i)) {
          ss << std::format("  float4 i{} : TEXCOORD{};\n", i, i);
        }
      }
      if (opts.ps_param_gen_pos >= 0 && opts.ps_param_gen_pos < 16) {
        ss << "  bool is_front : SV_IsFrontFace;\n";
      }
      ss << "};\n\n";

      const bool has_ps_out = (ps_color_mask != 0) || ps_writes_depth;
      if (has_ps_out) {
        ss << "struct PSOut {\n";
        for (u32 i = 0; i < 4; ++i) {
          if (ps_color_mask & (1u << i)) {
            ss << std::format("  float4 oC{} : SV_Target{};\n", i, i);
          }
        }
        if (ps_writes_depth) {
          ss << "  float oDepth : SV_Depth;\n";
        }
        ss << "};\n\n";
        ss << "PSOut main(PSIn pin) {\n";
      } else {
        ss << "void main(PSIn pin) {\n";
      }
    }

    // Zero-initialized register declarations (prevents FXC/DXC X4000 uninitialized warnings/errors)
    for (u32 i = 0; i < 64; ++i) {
      if (temp_used[i]) {
        if (opts.stage == ShaderStage::kVertex && i == 0) {
          ss << "  float4 r0 = float4(float(vertex_id + n09_flags.x), 0.0, 0.0, 0.0);\n";
        } else if (opts.stage == ShaderStage::kPixel && opts.ps_param_gen_pos >= 0 &&
                   static_cast<u32>(opts.ps_param_gen_pos) == i) {
          ss << std::format(
              "  float4 r{} = float4(pin.pos.xy, 0.0, pin.is_front ? 1.0 : -1.0);\n", i);
        } else if (opts.stage == ShaderStage::kPixel && i < 16 &&
                   (out.ps_interpolator_input_mask & (1u << i))) {
          ss << std::format("  float4 r{} = pin.i{};\n", i, i);
        } else {
          ss << std::format("  float4 r{} = float4(0.0, 0.0, 0.0, 0.0);\n", i);
        }
      }
    }

    if (opts.stage == ShaderStage::kVertex) {
      ss << "  float4 oPos = float4(0.0, 0.0, 0.0, 1.0);\n";
      if (vs_writes_pts) ss << "  float4 oPts = float4(0.0, 0.0, 0.0, 0.0);\n";
      for (u32 i = 0; i < 16; ++i) {
        if (vs_export_mask & (1u << i)) {
          ss << std::format("  float4 o{} = float4(0.0, 0.0, 0.0, 0.0);\n", i);
        }
      }
    } else {
      for (u32 i = 0; i < 4; ++i) {
        if (ps_color_mask & (1u << i)) {
          ss << std::format("  float4 oC{} = float4(0.0, 0.0, 0.0, 0.0);\n", i);
        }
      }
      if (ps_writes_depth) ss << "  float4 oDepthVec = float4(0.0, 0.0, 0.0, 0.0);\n";
    }

    if (uses_prev_scalar) ss << "  float ps = 0.0;\n";
    if (out.uses_predication) ss << "  bool p0 = false;\n";
    if (out.uses_address_reg) ss << "  int a0 = 0;\n";
    if (uses_loop_counter) ss << "  int aL = 0;\n";
    if (out.has_set_tex_lod) ss << "  float n09_tex_lod = 0.0;\n";

    ss << '\n' << body.str() << '\n';

    if (opts.stage == ShaderStage::kVertex) {
      ss << "  VSOut vout;\n"
            "  vout.pos = float4(oPos.xy * n09_ndc_scale.xy + oPos.w * n09_ndc_offset.xy,\n"
            "                    oPos.z * n09_ndc_scale.z + oPos.w * n09_ndc_scale.w,\n"
            "                    oPos.w);\n";
      for (u32 i = 0; i < 16; ++i) {
        if (vs_export_mask & (1u << i)) {
          ss << std::format("  vout.o{} = o{};\n", i, i);
        }
      }
      ss << "  return vout;\n}\n";
    } else {
      if (ps_color_mask & 1u) {
        ss << "  if ((n09_flags.x & 8u) != 0u) {\n"
              "    uint af = n09_flags.x & 7u;\n"
              "    float a = oC0.a;\n"
              "    float ref = n09_ndc_offset.w;\n"
              "    bool alpha_pass = (af == 7u) ||\n"
              "                (af == 1u && a < ref) || (af == 2u && a == ref) ||\n"
              "                (af == 3u && a <= ref) || (af == 4u && a > ref) ||\n"
              "                (af == 5u && a != ref) || (af == 6u && a >= ref);\n"
              "    if (!alpha_pass) discard;\n"
              "  }\n";
      }
      if ((ps_color_mask != 0) || ps_writes_depth) {
        ss << "  PSOut pout;\n";
        for (u32 i = 0; i < 4; ++i) {
          if (ps_color_mask & (1u << i)) {
            ss << std::format("  pout.oC{} = oC{};\n", i, i);
          }
        }
        if (ps_writes_depth) {
          ss << "  pout.oDepth = oDepthVec.x;\n";
        }
        ss << "  return pout;\n}\n";
      } else {
        ss << "}\n";
      }
    }
    return ss.str();
  }
};

}  // namespace

TranslatedShader TranslateXenosMicrocode(const u32* ucode_host_dwords, u32 dword_count,
                                         const TranslateOptions& opts) {
  TranslatorState st;
  st.dwords = ucode_host_dwords;
  st.dword_count = dword_count;
  st.total_slots = dword_count / 3u;
  st.opts = opts;
  st.out.stage = opts.stage;

  if (!ucode_host_dwords || dword_count < 3 || (dword_count % 3u) != 0u) {
    st.Fail(std::format("Invalid microcode dword count: {}", dword_count));
    return st.out;
  }
  if (!st.ParseControlFlow()) {
    return st.out;
  }
  st.out.cf_count = static_cast<u32>(st.reachable_cfs.size());
  if (!st.PreScan()) {
    return st.out;
  }
  if (!st.EmitBody()) {
    return st.out;
  }
  st.out.hlsl = st.BuildHlsl();
  st.out.ok = true;
  return st.out;
}

TranslatedShader TranslateXenosMicrocodeBE(const u8* ucode_be_bytes, u32 byte_count,
                                           const TranslateOptions& opts) {
  if (!ucode_be_bytes || byte_count < 12 || (byte_count % 12u) != 0u) {
    TranslatedShader res;
    res.stage = opts.stage;
    res.error = std::format("Invalid microcode byte count: {}", byte_count);
    return res;
  }
  const u32 dw_count = byte_count / 4u;
  std::vector<u32> host_dws(dw_count);
  for (u32 i = 0; i < dw_count; ++i) {
    host_dws[i] = ReadBE32(ucode_be_bytes + i * 4u);
  }
  return TranslateXenosMicrocode(host_dws.data(), dw_count, opts);
}

}  // namespace n09::native_gpu
