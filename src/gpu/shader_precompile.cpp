// nascar09 - Stage A: Automatic startup Xenos shader cache & .xpso pre-compilation.

#include "gpu/shader_precompile.h"

#include "n09_settings.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_paths.h>
#include <rex/logging/log_category.h>
#include <rex/path_settings.h>
#include <rex/settings_registry.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace n09 {
namespace {

constexpr u32 kTitleId = 0x45410845u;

constexpr u32 kXshMagicLE = 0x48534558u;       // 'XESH'
constexpr u32 kXshVersionD3D12 = 0x20201219u;  // be_u32 in d3d12/pipeline_cache.h
constexpr u32 kXshVersionVulkan = 0x20261017u; // be_u32 in vulkan/pipeline_cache.h

constexpr u32 kXpsoMagicLE = 0x53504558u;      // 'XEPS'
constexpr u32 kXpsoAccuracyMask = 0x90000000u; // bit 31 = vertex_math fast, bit 28 = texture_fetch fast

constexpr char kRecipeMagic[4] = {'N', '0', '9', 'S'};
constexpr u32 kRecipeVersion = 1u;

struct XpsoSpec {
  const char* filename;
  u32 api_le;
  u32 record_size;
};

constexpr XpsoSpec kXpsoSpecs[4] = {
    {"45410845.rtv.d3d12.xpso", 0x54525844u, 76u},  // 'DXRT'
    {"45410845.rov.d3d12.xpso", 0x4F525844u, 76u},  // 'DXRO'
    {"45410845.fbo.vk.xpso", 0x00000000u, 68u},
    {"45410845.fsi.vk.xpso", 0x00000001u, 68u},
};

struct ExistingShader {
  u8 header[12];
  std::vector<u8> ucode;
};

struct PatchRecord {
  u16 dword_index = 0;
  u8 xor_mask[4] = {};
};

struct RecipeEntry {
  u64 ucode_xxh3_hash = 0;
  u64 ucode_fnv1a_hash = 0;
  u32 offset = 0;
  u16 dword_count = 0;
  u8 shader_type = 0;
  u8 source = 0;  // 0 = qkl_boot.ast, 1 = default.xex guest VA
  std::vector<PatchRecord> patches;
};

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

inline void WriteLE32(u8* p, u32 v) noexcept {
  p[0] = static_cast<u8>(v & 0xFFu);
  p[1] = static_cast<u8>((v >> 8) & 0xFFu);
  p[2] = static_cast<u8>((v >> 16) & 0xFFu);
  p[3] = static_cast<u8>((v >> 24) & 0xFFu);
}

inline void WriteLE64(u8* p, u64 v) noexcept {
  WriteLE32(p, static_cast<u32>(v & 0xFFFFFFFFu));
  WriteLE32(p + 4, static_cast<u32>(v >> 32));
}

inline void WriteBE32(u8* p, u32 v) noexcept {
  p[0] = static_cast<u8>((v >> 24) & 0xFFu);
  p[1] = static_cast<u8>((v >> 16) & 0xFFu);
  p[2] = static_cast<u8>((v >> 8) & 0xFFu);
  p[3] = static_cast<u8>(v & 0xFFu);
}

inline u64 Fnv1a64(const u8* data, size_t len) noexcept {
  u64 h = 0xCBF29CE484222325ULL;
  for (size_t i = 0; i < len; ++i) {
    h ^= static_cast<u64>(data[i]);
    h *= 0x100000001B3ULL;
  }
  return h;
}

std::filesystem::path GetExeDir() {
#if defined(_WIN32)
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0) {
      return {};
    }
    if (len < buf.size() - 1) {
      buf.resize(len);
      return std::filesystem::path(buf).parent_path();
    }
    buf.resize(buf.size() * 2);
  }
#else
  return {};
#endif
}

std::filesystem::path ResolveShaderManifestDir() {
  std::error_code ec;
  const std::filesystem::path exe_dir = GetExeDir();
  if (!exe_dir.empty()) {
    const std::filesystem::path cand = exe_dir / "shaders";
    if (std::filesystem::is_directory(cand, ec) && !ec) {
      return cand;
    }
  }
  return {};
}

bool AtomicReplaceFile(const std::filesystem::path& tmp_path,
                       const std::filesystem::path& dst_path) {
#if defined(_WIN32)
  return MoveFileExW(tmp_path.c_str(), dst_path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
  std::error_code ec;
  std::filesystem::rename(tmp_path, dst_path, ec);
  return !ec;
#endif
}

bool ReadRecipeFile(const std::filesystem::path& path, std::vector<RecipeEntry>& out_entries) {
  std::ifstream f(path, std::ios::binary);
  if (!f.is_open()) {
    return false;
  }
  u8 hdr[16];
  if (!f.read(reinterpret_cast<char*>(hdr), sizeof(hdr))) {
    return false;
  }
  if (std::memcmp(hdr, kRecipeMagic, 4) != 0 || ReadLE32(hdr + 4) != kRecipeVersion) {
    return false;
  }
  const u32 count = ReadLE32(hdr + 8);
  out_entries.clear();
  out_entries.reserve(count);
  for (u32 i = 0; i < count; ++i) {
    u8 eh[28];
    if (!f.read(reinterpret_cast<char*>(eh), sizeof(eh))) {
      return false;
    }
    RecipeEntry e;
    e.ucode_xxh3_hash = ReadLE64(eh + 0);
    e.ucode_fnv1a_hash = ReadLE64(eh + 8);
    e.offset = ReadLE32(eh + 16);
    e.dword_count = ReadLE16(eh + 20);
    e.shader_type = eh[22];
    e.source = eh[23];
    const u16 patch_count = ReadLE16(eh + 24);
    e.patches.reserve(patch_count);
    for (u16 p = 0; p < patch_count; ++p) {
      u8 pr[8];
      if (!f.read(reinterpret_cast<char*>(pr), sizeof(pr))) {
        return false;
      }
      PatchRecord rec;
      rec.dword_index = ReadLE16(pr + 0);
      std::memcpy(rec.xor_mask, pr + 4, 4);
      e.patches.push_back(rec);
    }
    out_entries.push_back(std::move(e));
  }
  return true;
}

bool ReadExistingXsh(const std::filesystem::path& path, u32& out_ver_be,
                     std::vector<ExistingShader>& out_shaders,
                     std::unordered_set<u64>& out_hashes) {
  out_ver_be = 0;
  out_shaders.clear();
  out_hashes.clear();

  std::ifstream f(path, std::ios::binary);
  if (!f.is_open()) {
    return false;
  }
  u8 hdr[8];
  if (!f.read(reinterpret_cast<char*>(hdr), sizeof(hdr))) {
    return false;
  }
  const u32 magic_le = ReadLE32(hdr + 0);
  const u32 ver_be = ReadBE32(hdr + 4);
  if (magic_le != kXshMagicLE || (ver_be != kXshVersionD3D12 && ver_be != kXshVersionVulkan)) {
    return false;
  }
  out_ver_be = ver_be;

  while (true) {
    ExistingShader s;
    if (!f.read(reinterpret_cast<char*>(s.header), sizeof(s.header))) {
      break;
    }
    const u64 hash = ReadLE64(s.header + 0);
    const u32 flags = ReadLE32(s.header + 8);
    const u32 dword_count = flags & 0x7FFFFFFFu;
    if (dword_count > 0xFFFFu) {
      break;
    }
    const size_t byte_count = static_cast<size_t>(dword_count) * 4u;
    s.ucode.resize(byte_count);
    if (byte_count > 0 &&
        !f.read(reinterpret_cast<char*>(s.ucode.data()), static_cast<std::streamsize>(byte_count))) {
      break;
    }
    if (out_hashes.insert(hash).second) {
      out_shaders.push_back(std::move(s));
    }
  }
  return true;
}

bool ReadXpsoFile(const std::filesystem::path& path, const XpsoSpec& spec, u32& out_ver_be,
                  std::vector<u8>& out_body) {
  out_ver_be = 0;
  out_body.clear();

  std::error_code ec;
  const auto sz = std::filesystem::file_size(path, ec);
  if (ec || sz < 12u) {
    return false;
  }
  const u64 body_sz = sz - 12u;
  if ((body_sz % spec.record_size) != 0u) {
    return false;
  }
  std::ifstream f(path, std::ios::binary);
  if (!f.is_open()) {
    return false;
  }
  u8 hdr[12];
  if (!f.read(reinterpret_cast<char*>(hdr), sizeof(hdr))) {
    return false;
  }
  if (ReadLE32(hdr + 0) != kXpsoMagicLE || ReadLE32(hdr + 4) != spec.api_le) {
    return false;
  }
  out_ver_be = ReadBE32(hdr + 8);
  out_body.resize(static_cast<size_t>(body_sz));
  if (body_sz > 0 &&
      !f.read(reinterpret_cast<char*>(out_body.data()), static_cast<std::streamsize>(body_sz))) {
    out_body.clear();
    return false;
  }
  return true;
}

size_t MergeXpsoManifest(const std::filesystem::path& manifest_dir,
                         const std::filesystem::path& shareable_dir, const XpsoSpec& spec,
                         bool vm_fast, bool tf_fast) {
  const std::filesystem::path shipped_path = manifest_dir / spec.filename;
  u32 shipped_ver = 0;
  std::vector<u8> shipped_body;
  if (!ReadXpsoFile(shipped_path, spec, shipped_ver, shipped_body)) {
    return 0;
  }

  const u32 target_ver = (shipped_ver & ~kXpsoAccuracyMask) | (vm_fast ? 0x80000000u : 0u) |
                         (tf_fast ? 0x10000000u : 0u);

  const std::filesystem::path dst_path = shareable_dir / spec.filename;
  u32 existing_ver = 0;
  std::vector<u8> existing_body;
  const bool existing_ok = ReadXpsoFile(dst_path, spec, existing_ver, existing_body) &&
                           ((existing_ver & ~kXpsoAccuracyMask) == (shipped_ver & ~kXpsoAccuracyMask));

  std::vector<u8> out_body;
  std::unordered_set<u64> seen_hashes;
  size_t existing_count = 0;
  if (existing_ok) {
    existing_count = existing_body.size() / spec.record_size;
    seen_hashes.reserve(existing_count + shipped_body.size() / spec.record_size);
    out_body = std::move(existing_body);
    for (size_t i = 0; i < existing_count; ++i) {
      seen_hashes.insert(ReadLE64(out_body.data() + i * spec.record_size));
    }
  } else {
    seen_hashes.reserve(shipped_body.size() / spec.record_size);
  }

  const size_t shipped_count = shipped_body.size() / spec.record_size;
  size_t added = 0;
  for (size_t i = 0; i < shipped_count; ++i) {
    const u8* rec = shipped_body.data() + i * spec.record_size;
    const u64 desc_hash = ReadLE64(rec);
    if (seen_hashes.insert(desc_hash).second) {
      out_body.insert(out_body.end(), rec, rec + spec.record_size);
      ++added;
    }
  }

  const size_t total_count = existing_count + added;
  if (added == 0 && existing_ok && existing_ver == target_ver) {
    return total_count;
  }

  const std::filesystem::path tmp_path = shareable_dir / (std::string(spec.filename) + ".tmp");
  {
    std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      REXLOG_WARN("[SHD] Failed to write temporary manifest '{}'", tmp_path.string());
      return existing_count;
    }
    u8 hdr[12];
    WriteLE32(hdr + 0, kXpsoMagicLE);
    WriteLE32(hdr + 4, spec.api_le);
    WriteBE32(hdr + 8, target_ver);
    out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
    if (!out_body.empty()) {
      out.write(reinterpret_cast<const char*>(out_body.data()),
                static_cast<std::streamsize>(out_body.size()));
    }
    out.flush();
    if (!out.good()) {
      REXLOG_WARN("[SHD] I/O error writing temporary manifest '{}'", tmp_path.string());
      return existing_count;
    }
  }

  if (!AtomicReplaceFile(tmp_path, dst_path)) {
    std::error_code ec;
    std::filesystem::remove(tmp_path, ec);
    REXLOG_WARN("[SHD] Failed to replace '{}'", dst_path.string());
    return existing_count;
  }
  return total_count;
}

}  // namespace

void PrepareShaderPrecompileCache(rex::kernel::TitleRuntime& title) {
  if (!g_shader_precompile.load(std::memory_order_relaxed)) {
    return;
  }
  if (title.GetTitleID() != kTitleId) {
    return;
  }
  if (auto s = REX_SETTINGS().Find("gpu.xenos.store_shaders"); s && *s) {
    if (EqualsIgnoreCase((*s)->GetText(), "false")) {
      return;
    }
  }

  const std::filesystem::path manifest_dir = ResolveShaderManifestDir();
  if (manifest_dir.empty()) {
    REXLOG_INFO("[SHD] No bundled shaders/ manifest directory found; skipping pre-compile seed");
    return;
  }

  const std::filesystem::path cache_root = REX_PATHS().cache_root.Get();
  const std::filesystem::path game_root = title.GetTitlePaths().game_root.Get();
  if (cache_root.empty()) {
    return;
  }

  const auto t0 = std::chrono::steady_clock::now();

  const std::filesystem::path shareable_dir = cache_root / "shaders" / "shareable";
  std::error_code ec;
  std::filesystem::create_directories(shareable_dir, ec);
  if (ec) {
    REXLOG_WARN("[SHD] Failed to create '{}': {}", shareable_dir.string(), ec.message());
    return;
  }

  std::string driver_name = "d3d12";
  bool is_vulkan = false;
  if (auto s = REX_SETTINGS().Find("gpu.driver"); s && *s) {
    const std::string text = (*s)->GetText();
    if (EqualsIgnoreCase(text, "vulkan")) {
      is_vulkan = true;
      driver_name = "vulkan";
    }
  }
  const u32 target_xsh_ver = is_vulkan ? kXshVersionVulkan : kXshVersionD3D12;

  bool vm_fast = true;
  if (auto s = REX_SETTINGS().Find("gpu.xenos.vertex_math"); s && *s) {
    vm_fast = !EqualsIgnoreCase((*s)->GetText(), "precise");
  }
  bool tf_fast = true;
  if (auto s = REX_SETTINGS().Find("gpu.xenos.texture_fetch"); s && *s) {
    tf_fast = !EqualsIgnoreCase((*s)->GetText(), "precise");
  }

  // ---- Part A: 45410845.xsh reconstruction + cross-backend version preservation ----
  const std::filesystem::path xsh_path = shareable_dir / "45410845.xsh";
  u32 existing_xsh_ver = 0;
  std::vector<ExistingShader> existing_shaders;
  std::unordered_set<u64> present_hashes;
  const bool existing_xsh_ok =
      ReadExistingXsh(xsh_path, existing_xsh_ver, existing_shaders, present_hashes);
  const size_t preserved_count = existing_shaders.size();

  std::vector<RecipeEntry> recipe_entries;
  std::vector<ExistingShader> reconstructed;
  size_t skipped_count = 0;

  const std::filesystem::path recipe_path = manifest_dir / "n09_xsh_recipe.bin";
  if (ReadRecipeFile(recipe_path, recipe_entries)) {
    std::ifstream boot_file;
    bool boot_open_attempted = false;
    const std::filesystem::path boot_path = game_root / "qkl_boot.ast";
    auto& guest_mem = title.GetGuestMemory();

    for (const RecipeEntry& entry : recipe_entries) {
      if (present_hashes.contains(entry.ucode_xxh3_hash)) {
        continue;
      }
      const size_t byte_count = static_cast<size_t>(entry.dword_count) * 4u;
      std::vector<u8> buf(byte_count);
      bool read_ok = false;

      if (entry.source == 0) {
        if (!boot_open_attempted) {
          boot_open_attempted = true;
          if (!game_root.empty()) {
            boot_file.open(boot_path, std::ios::binary);
          }
        }
        if (boot_file.is_open()) {
          boot_file.clear();
          boot_file.seekg(static_cast<std::streamoff>(entry.offset), std::ios::beg);
          read_ok = boot_file.good() &&
                    static_cast<bool>(boot_file.read(reinterpret_cast<char*>(buf.data()),
                                                     static_cast<std::streamsize>(byte_count)));
        }
      } else if (entry.source == 1) {
        auto copy_res = guest_mem.CopyFrom(
            entry.offset, std::span<std::byte>(reinterpret_cast<std::byte*>(buf.data()), buf.size()));
        read_ok = static_cast<bool>(copy_res);
      }

      if (!read_ok) {
        ++skipped_count;
        continue;
      }

      bool patch_ok = true;
      for (const PatchRecord& pr : entry.patches) {
        if (pr.dword_index >= entry.dword_count) {
          patch_ok = false;
          break;
        }
        const size_t base = static_cast<size_t>(pr.dword_index) * 4u;
        buf[base + 0] ^= pr.xor_mask[0];
        buf[base + 1] ^= pr.xor_mask[1];
        buf[base + 2] ^= pr.xor_mask[2];
        buf[base + 3] ^= pr.xor_mask[3];
      }
      if (!patch_ok) {
        ++skipped_count;
        continue;
      }

      const u64 got_fnv = Fnv1a64(buf.data(), buf.size());
      if (got_fnv != entry.ucode_fnv1a_hash) {
        REXLOG_WARN("[SHD] FNV1a mismatch for recipe shader 0x{:016X} (got=0x{:016X} exp=0x{:016X})",
                    entry.ucode_xxh3_hash, got_fnv, entry.ucode_fnv1a_hash);
        ++skipped_count;
        continue;
      }

      ExistingShader s;
      WriteLE64(s.header + 0, entry.ucode_xxh3_hash);
      const u32 flags = (static_cast<u32>(entry.shader_type & 1u) << 31) |
                        (static_cast<u32>(entry.dword_count) & 0x7FFFFFFFu);
      WriteLE32(s.header + 8, flags);
      s.ucode = std::move(buf);
      present_hashes.insert(entry.ucode_xxh3_hash);
      reconstructed.push_back(std::move(s));
    }
  } else {
    REXLOG_WARN("[SHD] Could not read recipe '{}'", recipe_path.string());
  }

  if (reconstructed.empty() && existing_xsh_ok && existing_xsh_ver != target_xsh_ver) {
    // Convert header version in-place so switching D3D12 <-> Vulkan preserves all shaders.
    std::fstream f(xsh_path, std::ios::in | std::ios::out | std::ios::binary);
    if (f.is_open()) {
      u8 ver_bytes[4];
      WriteBE32(ver_bytes, target_xsh_ver);
      f.seekp(4, std::ios::beg);
      f.write(reinterpret_cast<const char*>(ver_bytes), sizeof(ver_bytes));
      f.flush();
    } else {
      REXLOG_WARN("[SHD] Failed to update .xsh header version in '{}'", xsh_path.string());
    }
  } else if (!reconstructed.empty() || !existing_xsh_ok) {
    const std::filesystem::path tmp_path = shareable_dir / "45410845.xsh.tmp";
    bool write_ok = false;
    {
      std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
      if (out.is_open()) {
        u8 hdr[8];
        WriteLE32(hdr + 0, kXshMagicLE);
        WriteBE32(hdr + 4, target_xsh_ver);
        out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
        for (const ExistingShader& s : existing_shaders) {
          out.write(reinterpret_cast<const char*>(s.header), sizeof(s.header));
          if (!s.ucode.empty()) {
            out.write(reinterpret_cast<const char*>(s.ucode.data()),
                      static_cast<std::streamsize>(s.ucode.size()));
          }
        }
        for (const ExistingShader& s : reconstructed) {
          out.write(reinterpret_cast<const char*>(s.header), sizeof(s.header));
          if (!s.ucode.empty()) {
            out.write(reinterpret_cast<const char*>(s.ucode.data()),
                      static_cast<std::streamsize>(s.ucode.size()));
          }
        }
        out.flush();
        write_ok = out.good();
      }
    }
    if (write_ok) {
      if (!AtomicReplaceFile(tmp_path, xsh_path)) {
        std::filesystem::remove(tmp_path, ec);
        REXLOG_WARN("[SHD] Failed to replace '{}'", xsh_path.string());
      }
    } else {
      std::filesystem::remove(tmp_path, ec);
      REXLOG_WARN("[SHD] Failed to write temporary shader cache '{}'", tmp_path.string());
    }
  }

  // ---- Part B: Non-destructive merge of all 4 .xpso pipeline manifests ----
  size_t xpso_counts[4] = {};
  for (size_t i = 0; i < 4; ++i) {
    xpso_counts[i] = MergeXpsoManifest(manifest_dir, shareable_dir, kXpsoSpecs[i], vm_fast, tf_fast);
  }

  const auto t1 = std::chrono::steady_clock::now();
  const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  REXLOG_INFO(
      "[SHD] Precompile cache ready (driver={} xsh_ver=0x{:08X}): shaders={} (reconstructed={}, "
      "preserved={}, skipped={}) xpso(rtv={} rov={} fbo={} fsi={}) in {:.1f} ms",
      driver_name, target_xsh_ver, preserved_count + reconstructed.size(), reconstructed.size(),
      preserved_count, skipped_count, xpso_counts[0], xpso_counts[1], xpso_counts[2],
      xpso_counts[3], ms);
}

}  // namespace n09
