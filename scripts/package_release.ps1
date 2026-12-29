# Builds a clean, portable, verified Release ZIP for NASCAR 09 Static Recompilation.
# Strictly Windows PowerShell 5.1 compatible.

[CmdletBinding()]
param(
    [string]$Version = 'v0.2.0',
    [string]$BuildDir = 'H:\recomp\n09_rexglue\build\Release',
    [string]$OutDir = 'H:\recomp\n09_rexglue\dist',
    [string]$SdkRoot = 'H:\recomp\n09_rexglue\sdk\win-amd64',
    [switch]$Build,
    [switch]$IncludeVcRedist,
    [switch]$KeepStage
)

$ErrorActionPreference = 'Stop'

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

if ($Build) {
    . (Join-Path $PSScriptRoot 'env.ps1')
    $CmakeBuildRoot = Split-Path -Parent $BuildDir
    Write-Host "Building Release in $CmakeBuildRoot ..."
    & cmake --build $CmakeBuildRoot --config Release -j 2
    if ($LASTEXITCODE -ne 0) {
        throw "cmake --build failed with exit code $LASTEXITCODE"
    }
}

if (-not (Test-Path $BuildDir)) {
    throw "Build output directory not found: $BuildDir"
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$PackageName = "nascar09-recomp-win64-$Version"
$StageDir = Join-Path $OutDir $PackageName
$ZipPath = Join-Path $OutDir "$PackageName.zip"

if (Test-Path $StageDir) {
    Remove-Item -Path $StageDir -Recurse -Force
}
if (Test-Path $ZipPath) {
    Remove-Item -Path $ZipPath -Force
}

New-Item -ItemType Directory -Force -Path $StageDir | Out-Null

# 1. Executables
foreach ($exe in @('nascar09.exe', 'nascar09_launcher.exe')) {
    $src = Join-Path $BuildDir $exe
    if (-not (Test-Path $src)) {
        throw "Missing required executable: $src"
    }
    Copy-Item -Path $src -Destination (Join-Path $StageDir $exe) -Force
}

# 2. Release runtime DLLs
$crtPattern = '^(vcruntime|msvcp|concrt).*\.dll$'
$runtimeDlls = Get-ChildItem -Path $BuildDir -Filter '*.dll' -File | Where-Object {
    $name = $_.Name
    if ($name -like '*.orig') {
        return $false
    }
    if ($name -imatch '(rd|d)\.dll$') {
        $releaseSibling = $name -ireplace '(rd|d)\.dll$', '.dll'
        if ((Test-Path (Join-Path $BuildDir $releaseSibling)) -or
            (Test-Path (Join-Path (Join-Path $SdkRoot 'bin') $releaseSibling))) {
            return $false
        }
    }
    if (-not $IncludeVcRedist -and ($name -imatch $crtPattern)) {
        return $false
    }
    return $true
}
foreach ($dll in $runtimeDlls) {
    Copy-Item -Path $dll.FullName -Destination (Join-Path $StageDir $dll.Name) -Force
}

# 3. Optional app-local MSVC CRT DLLs (off by default)
if ($IncludeVcRedist) {
    if (-not $env:VCToolsInstallDir) {
        . (Join-Path $PSScriptRoot 'env.ps1')
    }
    $redistBase = [System.IO.Path]::GetFullPath((Join-Path $env:VCToolsInstallDir '..\..\..\..\Redist\MSVC'))
    if (-not (Test-Path $redistBase)) {
        throw "MSVC Redist directory not found: $redistBase"
    }
    $crtDirs = Get-ChildItem -Path $redistBase -Recurse -Directory -ErrorAction SilentlyContinue | Where-Object {
        $_.Name -match '^Microsoft\.VC\d+\.CRT$' -and
        $_.FullName -match '\\x64\\' -and
        $_.FullName -notmatch 'debug_nonredist' -and
        $_.FullName -notmatch 'onecore'
    }
    $crtDir = $crtDirs | Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $crtDir) {
        throw "Could not locate x64 Microsoft.VC*.CRT redist folder under $redistBase"
    }
    Write-Host "Bundling app-local CRT DLLs from: $($crtDir.FullName)"
    Get-ChildItem -Path $crtDir.FullName -Filter '*.dll' -File | ForEach-Object {
        Copy-Item -Path $_.FullName -Destination (Join-Path $StageDir $_.Name) -Force
    }
}

# 4. Patched HDR DLL verification gate
foreach ($gpuDll in @('rexgpu-xenos-d3d12.dll', 'rexgpu-xenos-vulkan.dll')) {
    $dllPath = Join-Path $StageDir $gpuDll
    if (-not (Test-Path $dllPath)) {
        throw "Required GPU backend DLL missing from staging: $dllPath"
    }
    $bytes = [System.IO.File]::ReadAllBytes($dllPath)
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    if (-not $ascii.Contains('readback_resolve_address') -or -not $ascii.Contains('readback_resolve_format')) {
        throw "PATCH GATE FAILED: $gpuDll does not contain targeted HDR readback symbols (readback_resolve_address/format)."
    }
}
Write-Host "Patched HDR DLL gate: PASSED"

# 4b. Runtime DLL dependency gate (verify PE imports of exes and staged rex*.dll)
function Get-PeImportedDlls {
    param([string]$Path)
    $bytes = [System.IO.File]::ReadAllBytes($Path)
    $peOff = [System.BitConverter]::ToUInt32($bytes, 0x3C)
    $numSec = [System.BitConverter]::ToUInt16($bytes, $peOff + 6)
    $optSize = [System.BitConverter]::ToUInt16($bytes, $peOff + 20)
    $optOff = $peOff + 24
    $magic = [System.BitConverter]::ToUInt16($bytes, $optOff)
    $ddOff = if ($magic -eq 0x020B) { 112 } elseif ($magic -eq 0x010B) { 96 } else { return @() }
    $impRva = [System.BitConverter]::ToUInt32($bytes, $optOff + $ddOff + 8)
    if ($impRva -eq 0) { return @() }

    $secOff = $optOff + $optSize
    $sections = New-Object System.Collections.Generic.List[object]
    for ($i = 0; $i -lt $numSec; $i++) {
        $o = $secOff + $i * 40
        $sections.Add([PSCustomObject]@{
            VSize = [System.BitConverter]::ToUInt32($bytes, $o + 8)
            VAddr = [System.BitConverter]::ToUInt32($bytes, $o + 12)
            RSize = [System.BitConverter]::ToUInt32($bytes, $o + 16)
            RPtr  = [System.BitConverter]::ToUInt32($bytes, $o + 20)
        })
    }

    function Convert-RvaToOff([uint32]$rva) {
        foreach ($s in $sections) {
            $span = [Math]::Max($s.VSize, $s.RSize)
            if ($rva -ge $s.VAddr -and $rva -lt ($s.VAddr + $span)) {
                return [int]($s.RPtr + ($rva - $s.VAddr))
            }
        }
        return -1
    }

    $impOff = Convert-RvaToOff $impRva
    if ($impOff -lt 0) { return @() }

    $dlls = New-Object System.Collections.Generic.List[string]
    while ($impOff + 20 -le $bytes.Length) {
        $origThunk = [System.BitConverter]::ToUInt32($bytes, $impOff)
        $nameRva = [System.BitConverter]::ToUInt32($bytes, $impOff + 12)
        $firstThunk = [System.BitConverter]::ToUInt32($bytes, $impOff + 16)
        if ($origThunk -eq 0 -and $nameRva -eq 0 -and $firstThunk -eq 0) { break }
        if ($nameRva -ne 0) {
            $nameOff = Convert-RvaToOff $nameRva
            if ($nameOff -ge 0) {
                $end = $nameOff
                while ($end -lt $bytes.Length -and $bytes[$end] -ne 0) { $end++ }
                $dlls.Add([System.Text.Encoding]::ASCII.GetString($bytes, $nameOff, $end - $nameOff))
            }
        }
        $impOff += 20
    }
    return $dlls
}

$stagedFiles = Get-ChildItem -Path $StageDir -File | Where-Object {
    $_.Name -ieq 'nascar09.exe' -or $_.Name -ieq 'nascar09_launcher.exe' -or $_.Name -ilike 'rex*.dll'
}
$stagedNames = @{}
foreach ($sf in (Get-ChildItem -Path $StageDir -Filter '*.dll' -File)) {
    $stagedNames[$sf.Name.ToLowerInvariant()] = $true
}
$verifiedDeps = @{}
$missingDeps = New-Object System.Collections.Generic.List[string]
foreach ($bin in $stagedFiles) {
    foreach ($imp in (Get-PeImportedDlls -Path $bin.FullName)) {
        if ($imp -imatch '^(rex.*|sdl3|tracyclient)\.dll$') {
            $key = $imp.ToLowerInvariant()
            $verifiedDeps[$key] = $true
            if (-not $stagedNames.ContainsKey($key)) {
                $missingDeps.Add("$($bin.Name) -> $imp")
            }
        }
    }
}
if (-not $stagedNames.ContainsKey('rexhid.dll')) {
    $missingDeps.Add('required -> rexhid.dll')
}
if ($missingDeps.Count -gt 0) {
    $detail = ($missingDeps | Sort-Object -Unique) -join ', '
    throw "RUNTIME DLL GATE FAILED: Missing imported runtime DLL(s): $detail"
}
Write-Host "Runtime DLL dependency gate: PASSED ($($verifiedDeps.Count) DLLs verified)"

# 5. Shader pre-compilation manifests (copyright-clean)
$SrcShaders = Join-Path $RepoRoot 'data\shaders'
$DstShaders = Join-Path $StageDir 'shaders'
if (-not (Test-Path $SrcShaders)) {
    throw "Shader manifest directory not found: $SrcShaders"
}
New-Item -ItemType Directory -Force -Path $DstShaders | Out-Null
Copy-Item -Path (Join-Path $SrcShaders '*') -Destination $DstShaders -Recurse -Force
$requiredShaders = @(
    'n09_xsh_recipe.bin',
    '45410845.rtv.d3d12.xpso',
    '45410845.rov.d3d12.xpso',
    '45410845.fbo.vk.xpso',
    '45410845.fsi.vk.xpso'
)
foreach ($sf in $requiredShaders) {
    if (-not (Test-Path (Join-Path $DstShaders $sf))) {
        throw "Missing shader manifest in staging: $sf"
    }
}

# 6. License & third-party notices
Copy-Item -Path (Join-Path $RepoRoot 'LICENSE') -Destination (Join-Path $StageDir 'LICENSE.txt') -Force
$SrcLicenses = Join-Path $SdkRoot 'licenses'
$DstLicenses = Join-Path $StageDir 'THIRD_PARTY_LICENSES'
if (-not (Test-Path $SrcLicenses)) {
    throw "SDK licenses directory not found: $SrcLicenses"
}
New-Item -ItemType Directory -Force -Path $DstLicenses | Out-Null
Get-ChildItem -Path $SrcLicenses | Where-Object { $_.Name -ne 'disasm' } | ForEach-Object {
    Copy-Item -Path $_.FullName -Destination (Join-Path $DstLicenses $_.Name) -Recurse -Force
}
Copy-Item -Path (Join-Path $RepoRoot 'patches\rexglue-sdk-v0.16.0-targeted-readback.patch') `
    -Destination (Join-Path $DstLicenses 'rexglue-sdk-v0.16.0-targeted-readback.patch') -Force

# 7. Tester quick-start guide
$vcNote = if ($IncludeVcRedist) {
    '  (MSVC CRT DLLs are bundled app-locally in this build.)'
} else {
    '  - Latest Microsoft Visual C++ Redistributable (x64): https://aka.ms/vs/17/release/vc_redist.x64.exe'
}

$readmeLines = @(
    "NASCAR 09 Static Recompilation - $Version (Windows x64 Test Build)",
    '====================================================================',
    '',
    'No copyrighted game files are included. You must supply your own legally',
    'dumped Xbox 360 copy of NASCAR 09 (Title ID 45410845, Media ID 1FD89D56).',
    '',
    'SYSTEM REQUIREMENTS',
    '-------------------',
    '  - Windows 10 or Windows 11 (64-bit)',
    '  - x86-64 CPU with AVX2 + FMA support (Intel Haswell 4th-gen / AMD Ryzen or newer)',
    '  - Direct3D 12 or Vulkan capable GPU with up-to-date drivers',
    $vcNote,
    '  - Extracted NASCAR 09 game files containing:',
    '      default.xex',
    '      qkl_boot.ast',
    '      qkl_fe2ig.ast',
    '      qkl_interface.ast',
    '      qkl_misc.ast',
    '      qkl_stream.ast',
    '      storages.ast',
    '',
    'QUICK START',
    '-----------',
    '  1. Extract this entire ZIP into a writable folder (not inside Program Files).',
    '  2. Run nascar09_launcher.exe.',
    '  3. On the SETUP tab, click BROWSE... and select your extracted NASCAR 09 folder.',
    '     Confirm all 7 files show green in the Game Dump Checklist.',
    '  4. Optionally adjust GRAPHICS, CONTROLS, AI, AUDIO, PROFILE, or ADVANCED settings.',
    '     Note: Logging to file is always enabled (logs\nascar09_*.log). The console',
    '     window is OFF by default and can be toggled in ADVANCED -> Show Log Console.',
    '  5. Click LAUNCH NASCAR 09 (or press START / OPTIONS / + on a controller).',
    '     On first launch, the shader cache is automatically built locally (~1 second).',
    '',
    'WHAT''S NEW IN v0.2.0 (CODE CHANGES)',
    '-----------------------------------',
    '  - Complete AI Overhaul (Phases 1-4, 25 hooks in src/ai/ai_hooks.cpp):',
    '      * Phase 1 (ai_bugfixes): Outside/inside pass lane & sign-bug fixes,',
    '        43-car 2D nearest-threat scanner, >179 mph lookahead waypoint ring fill,',
    '        quarter-panel overlap promotion, blind-merge guards, and Hook 6',
    '        preservation of EA''s [+1.0, -1.0] speed-only caution/RoadCourse sentinel.',
    '      * Phase 2 (ai_racecraft): Revived FASTEST_LINE multi-groove proximity',
    '        blender, driver ratings (Courtesy/Reputation/Fitness/Intimidation/Status),',
    '        Speedway & SuperSpeedway drafting, recalibrated OP_BATTLE & Courtesy-gated',
    '        bump-and-run, subtle aero tight, and player-matched slipstream parity.',
    '      * Phase 3 (ai_controls): Eliminated throttle+brake drag, smoothed overspeed',
    '        & soft-cap cliffs (preserving retail TC/ABS & steering), pit-exit/caution',
    '        forward hazard spacing, >100m caution catch-up fix, caution spin detection,',
    '        and oncoming-traffic spin rejoin hold.',
    '      * Phase 4 (ai_rubber_banding & ai_fair_physics): Anti-rubber-banding hooks',
    '        on EA SpeedComp (Off / Mild +-2.5% / Stock), realistic AI tire wear falloff',
    '        (2x/55% floor Enhanced, 3x/45% floor Simulation) without snap-back, and',
    '        balanced high-difficulty AI physics scaling (AIStrength > 100 soft caps).',
    '  - New Launcher AI Tab (7 tabs total):',
    '      * Configure AI Preset (Enhanced / Simulation / Stock), SpeedComp mode, and',
    '        individual Phase 1-4 toggles with a live AI Overhaul Status side panel.',
    '  - Caution Diagnostic Hooks (read-only, rate-limited):',
    '      * Flag state transitions and caution trigger detection logged for diagnostics.',
    '',
    'CROSS-GPU TESTING CHECKLIST',
    '---------------------------',
    '  1. Backends & Target Paths:',
    '       - D3D12 RTV (default) and D3D12 ROV',
    '       - Vulkan FBO and Vulkan FSI',
    '  2. Daytime Adaptive HDR:',
    '       - Test Michigan Day / Daytona Day for blown-out skies or exposure flicker.',
    '  3. Night Tracks & Garage Lighting:',
    '       - Test Daytona Night / Charlotte Night and the Main Menu Garage.',
    '  4. Paint Booth:',
    '       - Create/edit a custom car; confirm it renders in Paint Booth, Garage, and on track.',
    '  5. Performance & Resolution Scaling:',
    '       - Check 1x (720p), 2x (1440p), and 3x (4K).',
    '       - On 4 GB GPUs, turn OFF "Native 2x MSAA" when using 3x (4K).',
    '       - Verify 60 FPS Garage/Menus and smooth race audio.',
    '  6. Controller Support & Button Prompts:',
    '       - Test launcher navigation and glyphs (Xbox / PlayStation / Nintendo) and driving feel.',
    '  7. AI Overhaul & Caution Behavior:',
    '       - Test Enhanced vs Simulation vs Stock (Retail) presets, SpeedComp Off/Mild,',
    '         green-flag pack drafting & multi-groove racing, long-run tire falloff, and',
    '         full-course caution pacing/catch-up/spin recovery.',
    '',
    'REPORTING RESULTS / BUGS',
    '------------------------',
    'Please share:',
    '  - GPU model and driver version',
    '  - CPU model and Windows version',
    '  - Backend / target path and resolution scale tested',
    '  - Short notes or screenshots for any visual/audio/crash issues',
    '  - The latest log file from logs\nascar09_*.log (via Open Logs Folder in the launcher)',
    '',
    'LICENSE',
    '-------',
    'Original project code is MIT licensed (see LICENSE.txt).',
    'Shipped ReXGlue runtime DLLs are BSD-3-Clause plus third-party notices in THIRD_PARTY_LICENSES/.',
    'Note: GPL-2.0-or-later applies only to the build-time rexglue.exe tool (not included here).'
)
$readmeText = ($readmeLines -join "`r`n") + "`r`n"
[System.IO.File]::WriteAllText((Join-Path $StageDir 'README_TESTERS.txt'), $readmeText, [System.Text.UTF8Encoding]::new($false))

# 8. Hygiene gate
$forbiddenExts = @('.xex', '.ast', '.xsh', '.map', '.lib', '.pdb', '.orig', '.ini', '.toml')
$forbiddenDirs = @('logs', 'user', 'disasm')

$badDirs = Get-ChildItem -Path $StageDir -Recurse -Directory | Where-Object { $forbiddenDirs -contains $_.Name.ToLower() }
if ($badDirs) {
    $names = ($badDirs | ForEach-Object { $_.FullName }) -join ', '
    throw "HYGIENE GATE FAILED: Forbidden directories found: $names"
}
$badFiles = Get-ChildItem -Path $StageDir -Recurse -File | Where-Object {
    $ext = $_.Extension.ToLower()
    if ($ext -eq '.lib' -and $_.Name -ieq 'COPYING.LIB' -and $_.FullName.StartsWith($DstLicenses + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
        return $false
    }
    return ($forbiddenExts -contains $ext)
}
if ($badFiles) {
    $names = ($badFiles | ForEach-Object { $_.FullName }) -join ', '
    throw "HYGIENE GATE FAILED: Forbidden files found: $names"
}
Write-Host "Hygiene gate: PASSED"

# 9. Clean-room smoke gate (launcher --check-config must exit 2 with no dump configured)
$launcherExe = Join-Path $StageDir 'nascar09_launcher.exe'
$proc = Start-Process -FilePath $launcherExe -ArgumentList '--check-config' -WorkingDirectory $StageDir -Wait -PassThru
if ($proc.ExitCode -ne 2) {
    throw "CLEAN-ROOM GATE FAILED: nascar09_launcher.exe --check-config exited $($proc.ExitCode) (expected 2)."
}
if ((Test-Path (Join-Path $StageDir 'nascar09.ini')) -or
    (Test-Path (Join-Path $StageDir 'nascar09_launcher.ini')) -or
    (Test-Path (Join-Path $StageDir 'nascar09.toml'))) {
    throw "CLEAN-ROOM GATE FAILED: --check-config left a config file behind in staging directory."
}
Write-Host "Clean-room smoke gate (--check-config exit 2): PASSED"

# 10. Generate SHA256SUMS.txt
$sumsPath = Join-Path $StageDir 'SHA256SUMS.txt'
$allFiles = Get-ChildItem -Path $StageDir -Recurse -File | Sort-Object FullName
$sumLines = New-Object System.Collections.Generic.List[string]
foreach ($f in $allFiles) {
    $hash = (Get-FileHash -Path $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $rel = $f.FullName.Substring($StageDir.Length + 1) -replace '\\', '/'
    $sumLines.Add("$hash  $rel")
}
$sortedSums = $sumLines | Sort-Object { ($_ -split '  ', 2)[1] }
[System.IO.File]::WriteAllText($sumsPath, (($sortedSums -join "`n") + "`n"), [System.Text.UTF8Encoding]::new($false))

# 11. Compress release ZIP
Compress-Archive -Path $StageDir -DestinationPath $ZipPath -Force

$fileCount = (Get-ChildItem -Path $StageDir -Recurse -File).Count
$zipInfo = Get-Item -Path $ZipPath
$zipSizeMb = [math]::Round($zipInfo.Length / 1MB, 2)
$zipHash = (Get-FileHash -Path $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()

Write-Host ""
Write-Host "=== RELEASE PACKAGE READY ==="
Write-Host "ZIP:    $ZipPath"
Write-Host "FILES:  $fileCount"
Write-Host "SIZE:   $zipSizeMb MB"
Write-Host "SHA256: $zipHash"

if (-not $KeepStage) {
    Remove-Item -Path $StageDir -Recurse -Force
}
