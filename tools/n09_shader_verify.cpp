// Standalone Phase 2A offline verifier for n09_shader_translator.
// Translates ALL runtime recipe shaders (n09_xsh_recipe.bin) + ALL unique FX9 shaders
// from qkl_boot.ast / shaders.ast and compiles every single one with BOTH:
//   - FXC (D3DCompile, vs_5_1 / ps_5_1)
//   - DXC (dxcompiler.dll IDxcCompiler, vs_6_0 / ps_6_0 DXIL)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3dcompiler.h>
#include <dxcapi.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "gpu/native/n09_shader_translator.h"

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using namespace n09::native_gpu;

namespace {

inline u16 ReadLE16(const u8* p) noexcept {
  return static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8);
}
inline u32 ReadLE32(const u8* p) noexcept {
  return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
         (static_cast<u32>(p[3]) << 24);
}
inline u64 ReadLE64(const u8* p) noexcept {
  return static_cast<u64>(ReadLE32(p)) | (static_cast<u64>(ReadLE32(p + 4)) << 32);
}
inline u32 ReadBE32(const u8* p) noexcept {
  return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) |
         (static_cast<u32>(p[2]) << 8) | static_cast<u32>(p[3]);
}
inline u64 Fnv1a64(const u8* data, size_t len) noexcept {
  u64 h = 0xCBF29CE484222325ULL;
  for (size_t i = 0; i < len; ++i) {
    h ^= static_cast<u64>(data[i]);
    h *= 0x100000001B3ULL;
  }
  return h;
}

bool ReadAllBytes(const fs::path& p, std::vector<u8>& out) {
  std::ifstream f(p, std::ios::binary | std::ios::ate);
  if (!f.is_open()) return false;
  const auto sz = f.tellg();
  if (sz < 0) return false;
  out.resize(static_cast<size_t>(sz));
  f.seekg(0, std::ios::beg);
  return sz == 0 || static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}

struct ShaderSample {
  std::string label;
  ShaderStage stage = ShaderStage::kVertex;
  std::vector<u8> ucode_be;
  bool is_recipe = false;
};

struct DxcContext {
  HMODULE dll = nullptr;
  ComPtr<IDxcLibrary> lib;
  ComPtr<IDxcCompiler> compiler;

  bool Init(const fs::path& dll_path) {
    dll = LoadLibraryW(dll_path.c_str());
    if (!dll) return false;
    auto create_fn = reinterpret_cast<DxcCreateInstanceProc>(
        GetProcAddress(dll, "DxcCreateInstance"));
    if (!create_fn) return false;
    if (FAILED(create_fn(CLSID_DxcLibrary, IID_PPV_ARGS(&lib)))) return false;
    if (FAILED(create_fn(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler)))) return false;
    return true;
  }

  ~DxcContext() {
    compiler.Reset();
    lib.Reset();
    if (dll) FreeLibrary(dll);
  }

  bool Compile(const std::string& hlsl, const wchar_t* profile, const std::wstring& name,
               std::string& out_error) const {
    ComPtr<IDxcBlobEncoding> src_blob;
    HRESULT hr = lib->CreateBlobWithEncodingFromPinned(
        hlsl.data(), static_cast<UINT32>(hlsl.size()), CP_UTF8, &src_blob);
    if (FAILED(hr)) {
      out_error = "CreateBlobWithEncodingFromPinned failed";
      return false;
    }
    const wchar_t* args[] = {L"-O3"};
    ComPtr<IDxcOperationResult> result;
    hr = compiler->Compile(src_blob.Get(), name.c_str(), L"main", profile, args, 1, nullptr, 0,
                           nullptr, &result);
    if (FAILED(hr) || !result) {
      out_error = "IDxcCompiler::Compile call failed";
      return false;
    }
    HRESULT status = E_FAIL;
    result->GetStatus(&status);
    if (FAILED(status)) {
      ComPtr<IDxcBlobEncoding> errs;
      if (SUCCEEDED(result->GetErrorBuffer(&errs)) && errs && errs->GetBufferSize() > 0) {
        out_error.assign(reinterpret_cast<const char*>(errs->GetBufferPointer()),
                         errs->GetBufferSize());
      } else {
        out_error = "DXC failed with unknown error";
      }
      return false;
    }
    return true;
  }
};

void ScanX360ShaderContainers(const std::vector<u8>& blob, const std::string& prefix,
                              std::set<std::pair<u8, std::vector<u8>>>& seen,
                              std::vector<ShaderSample>& out_samples, size_t& added_count) {
  added_count = 0;
  for (size_t i = 0; i + 28 <= blob.size(); i += 4) {
    const u32 sig = ReadBE32(blob.data() + i);
    if (sig != 0x102A1100u && sig != 0x102A1101u) continue;
    const u32 phys_off = ReadBE32(blob.data() + i + 4);
    const u32 phys_sz = ReadBE32(blob.data() + i + 8);
    const u32 info_off = ReadBE32(blob.data() + i + 24);
    if (phys_off < 28 || info_off < 28) continue;
    if (info_off > blob.size() || i + info_off + 8 > blob.size()) continue;
    const u32 lit_sz = ReadBE32(blob.data() + i + info_off);
    const u32 uc_sz = ReadBE32(blob.data() + i + info_off + 4);
    if (uc_sz < 12 || (uc_sz % 12) != 0) continue;
    if (lit_sz > phys_sz || uc_sz > phys_sz - lit_sz) continue;
    if (phys_off > blob.size() || i + phys_off > blob.size() ||
        lit_sz + uc_sz > blob.size() - (i + phys_off)) {
      continue;
    }
    const bool is_vs = (sig == 0x102A1101u);
    const size_t uc_start = i + phys_off + lit_sz;
    std::vector<u8> uc(blob.begin() + uc_start, blob.begin() + uc_start + uc_sz);
    std::pair<u8, std::vector<u8>> key{is_vs ? 0 : 1, uc};
    if (seen.insert(std::move(key)).second) {
      ShaderSample s;
      s.label = prefix + "_" + (is_vs ? "vs_" : "ps_") + std::to_string(i);
      s.stage = is_vs ? ShaderStage::kVertex : ShaderStage::kPixel;
      s.ucode_be = std::move(uc);
      s.is_recipe = false;
      out_samples.push_back(std::move(s));
      ++added_count;
    }
  }
}

void DumpIfInteresting(const fs::path& dir, const ShaderSample& s, const TranslatedShader& t,
                       std::set<std::string>& dumped_tags) {
  if (dir.empty()) return;
  auto try_dump = [&](const std::string& tag) {
    if (dumped_tags.insert(tag).second) {
      fs::create_directories(dir);
      std::ofstream f(dir / (tag + ".hlsl"), std::ios::binary | std::ios::trunc);
      f << "// Source label: " << s.label << "\n";
      f << t.hlsl;
    }
  };
  if (t.stage == ShaderStage::kVertex && t.uses_address_reg && t.has_vfetch_mini) {
    try_dump("vs_skinning_a0_vfetch_mini");
  }
  if (t.stage == ShaderStage::kVertex && t.vfetch_bindings.size() >= 2) {
    try_dump("vs_dual_stream_damage");
  }
  if (t.stage == ShaderStage::kPixel && t.has_cube_op) {
    try_dump("ps_cube_map");
  }
  if (t.stage == ShaderStage::kPixel && t.has_set_tex_lod) {
    try_dump("ps_set_tex_lod");
  }
  if (t.stage == ShaderStage::kPixel && t.has_tex_offset) {
    try_dump("ps_tex_offset");
  }
  if (t.stage == ShaderStage::kPixel && t.ps_writes_depth) {
    try_dump("ps_write_depth");
  }
  if (t.stage == ShaderStage::kPixel && t.ps_uses_discard) {
    try_dump("ps_kill_discard");
  }
  if (t.stage == ShaderStage::kPixel && t.has_cond_jmp && t.uses_predication) {
    try_dump("ps_cond_jmp_pred");
  }
  if (t.stage == ShaderStage::kPixel && (t.ps_color_export_mask & 2u)) {
    try_dump("ps_mrt2");
  }
}

}  // namespace

int main(int argc, char** argv) {
  fs::path assets_dir;
  fs::path recipe_path;
  fs::path shaders_ast_path;
  fs::path xsh_path;
  fs::path dump_dir;
  fs::path dxc_path = LR"(H:\Windows Kits\10\bin\10.0.19041.0\x64\dxcompiler.dll)";

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--assets" && i + 1 < argc) assets_dir = argv[++i];
    else if (arg == "--recipe" && i + 1 < argc) recipe_path = argv[++i];
    else if (arg == "--shaders-ast" && i + 1 < argc) shaders_ast_path = argv[++i];
    else if (arg == "--xsh" && i + 1 < argc) xsh_path = argv[++i];
    else if (arg == "--dump-samples" && i + 1 < argc) dump_dir = argv[++i];
    else if (arg == "--dxc" && i + 1 < argc) dxc_path = argv[++i];
  }

  if (assets_dir.empty() || recipe_path.empty()) {
    std::cerr << "Usage: n09_shader_verify --assets <dir> --recipe <n09_xsh_recipe.bin> "
                 "[--shaders-ast <file>] [--xsh <45410845.xsh>] [--dump-samples <dir>] "
                 "[--dxc <dxcompiler.dll>]\n";
    return 2;
  }

  std::vector<u8> qkl_data, recipe_data;
  if (!ReadAllBytes(assets_dir / "qkl_boot.ast", qkl_data)) {
    std::cerr << "Failed to read qkl_boot.ast\n";
    return 2;
  }
  if (!ReadAllBytes(recipe_path, recipe_data)) {
    std::cerr << "Failed to read recipe file\n";
    return 2;
  }

  // Optional .xsh lookup for the 3 default.xex guest-RAM shaders (source == 1)
  std::unordered_map<u64, std::vector<u8>> xsh_map;
  if (!xsh_path.empty()) {
    std::vector<u8> xsh;
    if (ReadAllBytes(xsh_path, xsh) && xsh.size() >= 8 && std::memcmp(xsh.data(), "XESH", 4) == 0) {
      size_t off = 8;
      while (off + 12 <= xsh.size()) {
        const u64 h = ReadLE64(xsh.data() + off);
        const u32 flags = ReadLE32(xsh.data() + off + 8);
        const u32 dws = flags & 0x7FFFFFFFu;
        off += 12;
        if (off + static_cast<size_t>(dws) * 4 > xsh.size()) break;
        xsh_map[h] = std::vector<u8>(xsh.begin() + off, xsh.begin() + off + dws * 4);
        off += dws * 4;
      }
    }
  }

  // 1. Load recipe shaders
  if (recipe_data.size() < 16 || std::memcmp(recipe_data.data(), "N09S", 4) != 0) {
    std::cerr << "Invalid N09S recipe header\n";
    return 2;
  }
  const u32 rec_count = ReadLE32(recipe_data.data() + 8);
  std::vector<ShaderSample> samples;
  std::set<std::pair<u8, std::vector<u8>>> seen;
  size_t rec_loaded = 0, rec_skipped_xex = 0, rec_fnv_fail = 0;

  size_t off = 16;
  for (u32 i = 0; i < rec_count; ++i) {
    if (off + 28 > recipe_data.size()) break;
    const u64 xxh3 = ReadLE64(recipe_data.data() + off + 0);
    const u64 fnv = ReadLE64(recipe_data.data() + off + 8);
    const u32 data_off = ReadLE32(recipe_data.data() + off + 16);
    const u16 dws = ReadLE16(recipe_data.data() + off + 20);
    const u8 sh_type = recipe_data[off + 22];
    const u8 src_id = recipe_data[off + 23];
    const u16 patch_cnt = ReadLE16(recipe_data.data() + off + 24);
    off += 28;

    std::vector<u8> buf;
    bool have_buf = false;
    if (src_id == 0) {
      if (data_off + static_cast<size_t>(dws) * 4 <= qkl_data.size()) {
        buf.assign(qkl_data.begin() + data_off, qkl_data.begin() + data_off + dws * 4);
        have_buf = true;
      }
      for (u16 p = 0; p < patch_cnt; ++p) {
        if (off + 8 > recipe_data.size()) break;
        const u16 dw_idx = ReadLE16(recipe_data.data() + off);
        if (have_buf && dw_idx < dws) {
          for (int k = 0; k < 4; ++k) buf[dw_idx * 4 + k] ^= recipe_data[off + 4 + k];
        }
        off += 8;
      }
    } else {
      off += static_cast<size_t>(patch_cnt) * 8;
      auto it = xsh_map.find(xxh3);
      if (it != xsh_map.end()) {
        buf = it->second;
        have_buf = true;
      } else {
        ++rec_skipped_xex;
        continue;
      }
    }

    if (!have_buf) continue;
    if (src_id == 0 && Fnv1a64(buf.data(), buf.size()) != fnv) {
      ++rec_fnv_fail;
      continue;
    }

    ShaderSample s;
    char lbl[64];
    std::snprintf(lbl, sizeof(lbl), "rec_%03u_%s_%016llx", i, (sh_type == 0 ? "vs" : "ps"),
                  static_cast<unsigned long long>(xxh3));
    s.label = lbl;
    s.stage = (sh_type == 0) ? ShaderStage::kVertex : ShaderStage::kPixel;
    s.ucode_be = buf;
    s.is_recipe = true;
    seen.insert({sh_type & 1u, std::move(buf)});
    samples.push_back(std::move(s));
    ++rec_loaded;
  }

  // 2. Scan qkl_boot.ast for additional unique X360 shader containers
  size_t qkl_added = 0;
  ScanX360ShaderContainers(qkl_data, "qkl", seen, samples, qkl_added);

  // 3. Optional unpacked shaders.ast / FX9 archive scan
  size_t ast_added = 0;
  if (!shaders_ast_path.empty()) {
    std::vector<u8> ast_data;
    if (ReadAllBytes(shaders_ast_path, ast_data)) {
      ScanX360ShaderContainers(ast_data, "fx9", seen, samples, ast_added);
    } else {
      std::cerr << "Warning: failed to read --shaders-ast " << shaders_ast_path << "\n";
    }
  }

  DxcContext dxc;
  const bool have_dxc = dxc.Init(dxc_path);
  if (!have_dxc) {
    std::cerr << "ERROR: Failed to initialize DXC from " << dxc_path << "\n";
    return 2;
  }

  std::cout << "Corpus loaded: " << samples.size() << " shaders "
            << "(recipe=" << rec_loaded << ", skipped_xex_offline=" << rec_skipped_xex
            << ", fnv_fail=" << rec_fnv_fail << ", qkl_extra=" << qkl_added
            << ", fx9_extra=" << ast_added << ")\n";

  size_t trans_ok = 0, trans_fail = 0;
  size_t fxc_ok = 0, fxc_fail = 0;
  size_t dxc_ok = 0, dxc_fail = 0;
  size_t fxc_warn = 0;
  std::set<std::string> dumped_tags;
  std::set<std::string> seen_fxc_warnings;

  const auto t0 = std::chrono::steady_clock::now();
  for (const auto& s : samples) {
    TranslateOptions opts;
    opts.stage = s.stage;
    opts.emit_debug_comments = false;

    TranslatedShader ts = TranslateXenosMicrocodeBE(
        s.ucode_be.data(), static_cast<u32>(s.ucode_be.size()), opts);
    if (!ts.ok) {
      ++trans_fail;
      if (trans_fail <= 20) {
        std::cerr << "[TRANS FAIL] " << s.label << ": " << ts.error << "\n";
      }
      continue;
    }
    ++trans_ok;
    DumpIfInteresting(dump_dir, s, ts, dumped_tags);

    // FXC SM 5.1
    {
      ComPtr<ID3DBlob> code, errs;
      const char* prof = (s.stage == ShaderStage::kVertex) ? "vs_5_1" : "ps_5_1";
      HRESULT hr = D3DCompile(ts.hlsl.data(), ts.hlsl.size(), s.label.c_str(), nullptr, nullptr,
                              "main", prof, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errs);
      if (FAILED(hr)) {
        ++fxc_fail;
        if (fxc_fail <= 15) {
          std::string msg = errs ? std::string(reinterpret_cast<const char*>(errs->GetBufferPointer()),
                                               errs->GetBufferSize())
                                 : "unknown";
          std::cerr << "[FXC FAIL] " << s.label << ": " << msg << "\n";
        }
      } else {
        ++fxc_ok;
        if (errs && errs->GetBufferSize() > 0) {
          ++fxc_warn;
          if (seen_fxc_warnings.size() < 3) {
            std::string msg(reinterpret_cast<const char*>(errs->GetBufferPointer()),
                            errs->GetBufferSize());
            // Strip per-shader path prefix before warning code for dedup
            auto pos = msg.find("warning X");
            std::string key = (pos != std::string::npos) ? msg.substr(pos) : msg;
            if (seen_fxc_warnings.insert(key).second) {
              std::cerr << "[FXC WARN sample] " << s.label << ": " << key << "\n";
            }
          }
        }
      }
    }

    // DXC SM 6.0 DXIL
    {
      const wchar_t* prof = (s.stage == ShaderStage::kVertex) ? L"vs_6_0" : L"ps_6_0";
      std::wstring wname(s.label.begin(), s.label.end());
      std::string err;
      if (!dxc.Compile(ts.hlsl, prof, wname, err)) {
        ++dxc_fail;
        if (dxc_fail <= 15) {
          std::cerr << "[DXC FAIL] " << s.label << ": " << err << "\n";
        }
      } else {
        ++dxc_ok;
      }
    }
  }
  const auto t1 = std::chrono::steady_clock::now();
  const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

  std::cout << "\n=== Phase 2A Shader Verification Summary ===\n"
            << "Total tested : " << samples.size() << "\n"
            << "Translate    : " << trans_ok << " ok / " << trans_fail << " fail\n"
            << "FXC SM 5.1   : " << fxc_ok << " ok / " << fxc_fail << " fail (" << fxc_warn
            << " with warnings)\n"
            << "DXC SM 6.0   : " << dxc_ok << " ok / " << dxc_fail << " fail\n"
            << "Total time   : " << ms << " ms ("
            << (samples.empty() ? 0.0 : ms / static_cast<double>(samples.size())) << " ms/shader)\n"
            << "Dumped HLSL  : " << dumped_tags.size() << " samples\n";

  return (trans_fail == 0 && fxc_fail == 0 && dxc_fail == 0 && rec_fnv_fail == 0) ? 0 : 1;
}
