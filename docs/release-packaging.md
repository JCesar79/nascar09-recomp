# Release Packaging & Distribution

This guide documents how to reproducibly apply the targeted HDR resolve readback SDK patch, embed Windows version metadata, and produce verified portable Release ZIP packages for cross-GPU testing and distribution.

---

## Reproducible Patched SDK Build (`scripts/build_patched_sdk.ps1`)

The default `readback_resolve = full` configuration delivers retail-accurate Xbox 360 adaptive HDR lighting. To avoid stalling on full-frame GPU→CPU resolve readbacks, [`patches/rexglue-sdk-v0.16.0-targeted-readback.patch`](../patches/rexglue-sdk-v0.16.0-targeted-readback.patch) adds `gpu.xenos.readback_resolve_address` and `gpu.xenos.readback_resolve_format` filtering to both the D3D12 and Vulkan Xenos command processors.

`scripts/build_patched_sdk.ps1` automates applying that patch and rebuilding both GPU backend DLLs:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build_patched_sdk.ps1
```

What it does:
1. Optionally clones ReXGlue SDK `v0.16.0` (unless already present or `-SkipClone` is passed).
2. Verifies whether the patch is already applied (`git apply --reverse --check`); if not, runs `git apply --check` and applies it cleanly.
3. Configures (if needed) with Ninja Multi-Config + Clang and builds `rexgpu-xenos-d3d12` and `rexgpu-xenos-vulkan` in Release.
4. Verifies both output DLLs contain ASCII symbols `readback_resolve_address` and `readback_resolve_format`.
5. Backs up the unpatched originals to `<dll>.orig` (first time only) and installs the patched DLLs into the SDK `bin/` directory (unless `-SkipInstall` is specified).

---

## Portable Release Packager (`scripts/package_release.ps1`)

Generates a self-contained portable Release ZIP outside the repository (`H:\recomp\n09_rexglue\dist\nascar09-recomp-win64-<version>.zip`):

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\package_release.ps1 -Version v0.1.0-rc1
```

Pass `-Build` to compile fresh Release binaries first, `-IncludeVcRedist` to bundle app-local MSVC CRT DLLs (off by default), or `-KeepStage` to retain the extracted staging folder for inspection.

### Bundle Layout

| Entry | Purpose |
| :--- | :--- |
| `nascar09_launcher.exe` | Standalone Direct2D + SDL3 Setup & Settings Launcher (defaults `log.console = false` for clean launches; logs still write to `logs\nascar09_*.log`). |
| `nascar09.exe` | Statically recompiled NASCAR 09 runtime executable. |
| `rex*.dll`, `SDL3.dll`, `TracyClient.dll` | Release ReXGlue runtime DLLs, SDL3 shared library, and Tracy client (excludes debug `*d.dll`, RelWithDebInfo `*rd.dll`, and `*.orig` backups). |
| `shaders/` | Copyright-clean shader offset recipe (`n09_xsh_recipe.bin`) and four hash-only `.xpso` pipeline manifests (`rtv`, `rov`, `fbo`, `fsi`). |
| `LICENSE.txt` | Project MIT license. |
| `THIRD_PARTY_LICENSES/` | ReXGlue BSD-3-Clause license, third-party notices from the SDK (excluding build-time `disasm/`), and a copy of `rexglue-sdk-v0.16.0-targeted-readback.patch`. |
| `README_TESTERS.txt` | End-user system requirements, quick start, cross-GPU test checklist, and bug-report instructions. |
| `SHA256SUMS.txt` | Lowercase SHA-256 checksums for every packaged file (forward-slash relative paths, sorted alphabetically). |

### Automated Verification Gates

Every run enforces three hard gates before compressing the ZIP:

1. **Patched HDR DLL Gate:** Confirms staged `rexgpu-xenos-d3d12.dll` and `rexgpu-xenos-vulkan.dll` both contain `readback_resolve_address` and `readback_resolve_format`.
2. **Hygiene Gate:** Fails if any forbidden files (`*.xex`, `*.ast`, `*.xsh`, `*.map`, `*.lib`, `*.pdb`, `*.orig`, `*.ini`, `*.toml`) or directories (`logs`, `user`, `disasm`) appear in staging.
3. **Clean-Room Smoke Gate:** Launches staged `nascar09_launcher.exe --check-config` with no config present and asserts exit code `2` (clean no-dump exit, proving no missing runtime DLL crash) and confirms no `.ini` or `.toml` file was created.

---

## Windows Version Resources (`src/resources/`)

Both Windows executables embed standard `VS_VERSION_INFO` resources (`src/resources/nascar09.rc` and `src/resources/nascar09_launcher.rc`) compiled by `CMakeLists.txt` so File Explorer Properties and Task Manager show `ProductName`, `FileDescription`, `FileVersion` (`0.1.0-rc1`), `CompanyName`, and `LegalCopyright`.

---

## End-User / Tester Requirements

- **OS:** Windows 10 or Windows 11 (64-bit).
- **CPU:** x86-64 with **AVX2 + FMA** (`-march=x86-64-v3`; Intel Haswell 4th-gen / AMD Ryzen or newer).
- **GPU:** Direct3D 12 or Vulkan capable GPU with current drivers.
- **Runtime:** Latest **Microsoft Visual C++ Redistributable (x64)** (`https://aka.ms/vs/17/release/vc_redist.x64.exe`). Builds compile with MSVC 14.52 (VS 2026) CRT DLLs (`MSVCP140.dll`, `MSVCP140_ATOMIC_WAIT.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`), so older 2015–2022 runtimes must be updated unless packaged with `-IncludeVcRedist`.
- **Game Data:** User's own legally dumped Xbox 360 copy of *NASCAR 09* (`default.xex` + `qkl_boot.ast`, `qkl_fe2ig.ast`, `qkl_interface.ast`, `qkl_misc.ast`, `qkl_stream.ast`, `storages.ast`).

---

## Licensing Breakdown

- **Project source code, scripts, and docs:** **MIT License** (`LICENSE`).
- **Shipped ReXGlue runtime DLLs:** **BSD-3-Clause** (ReXGlue / Xenia) plus permissive third-party notices bundled in `THIRD_PARTY_LICENSES/`.
- **Build-time `rexglue.exe` codegen tool:** **GPL-2.0-or-later** (due to GNU binutils `ppc-dis.c`). Per `rexglue-NOTICE.txt`, compiled titles do **not** link `disasm/` code, and `rexglue.exe` is never included in release ZIPs.
