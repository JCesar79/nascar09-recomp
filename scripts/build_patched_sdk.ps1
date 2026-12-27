# Reproducibly applies the targeted HDR resolve readback patch to ReXGlue SDK v0.16.0
# and rebuilds/installs rexgpu-xenos-d3d12.dll and rexgpu-xenos-vulkan.dll (Release).
# Strictly Windows PowerShell 5.1 compatible.

[CmdletBinding()]
param(
    [string]$SdkSrcDir = 'H:\recomp\n09_rexglue\rexglue-sdk-src',
    [string]$SdkBuildDir = 'H:\recomp\n09_rexglue\rexglue-sdk-build',
    [string]$SdkInstallDir = 'H:\recomp\n09_rexglue\sdk\win-amd64',
    [string]$Tag = 'v0.16.0',
    [int]$Jobs = 2,
    [switch]$SkipClone,
    [switch]$SkipInstall
)

$ErrorActionPreference = 'Stop'

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$PatchPath = Join-Path $RepoRoot 'patches\rexglue-sdk-v0.16.0-targeted-readback.patch'

if (-not $env:REXGLUE_SDK_ROOT) {
    . (Join-Path $PSScriptRoot 'env.ps1')
}

if (-not (Test-Path $PatchPath)) {
    throw "Patch file not found: $PatchPath"
}

if (-not (Test-Path $SdkSrcDir)) {
    if ($SkipClone) {
        throw "SDK source directory does not exist and -SkipClone was specified: $SdkSrcDir"
    }
    Write-Host "Cloning ReXGlue SDK ($Tag) to $SdkSrcDir ..."
    & git clone --branch $Tag --depth 1 'https://github.com/rexglue/rexglue-sdk.git' $SdkSrcDir
    if ($LASTEXITCODE -ne 0) {
        throw "git clone failed with exit code $LASTEXITCODE"
    }
}

Write-Host "Checking targeted HDR readback patch state in $SdkSrcDir ..."
$null = & git -C $SdkSrcDir apply --reverse --check $PatchPath 2>&1
if ($LASTEXITCODE -eq 0) {
    Write-Host "Patch is already applied."
} else {
    & git -C $SdkSrcDir apply --check $PatchPath
    if ($LASTEXITCODE -ne 0) {
        throw "Patch failed --check against $SdkSrcDir (exit $LASTEXITCODE)"
    }
    Write-Host "Applying patch: $PatchPath"
    & git -C $SdkSrcDir apply $PatchPath
    if ($LASTEXITCODE -ne 0) {
        throw "git apply failed with exit code $LASTEXITCODE"
    }
}

$CachePath = Join-Path $SdkBuildDir 'CMakeCache.txt'
if (-not (Test-Path $CachePath)) {
    Write-Host "Configuring SDK build in $SdkBuildDir ..."
    & cmake -S $SdkSrcDir -B $SdkBuildDir -G 'Ninja Multi-Config' `
        -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
    if ($LASTEXITCODE -ne 0) {
        throw "SDK cmake configure failed with exit code $LASTEXITCODE"
    }
}

Write-Host "Building rexgpu-xenos-d3d12 and rexgpu-xenos-vulkan (Release, -j $Jobs) ..."
& cmake --build $SdkBuildDir --config Release --target rexgpu-xenos-d3d12 rexgpu-xenos-vulkan -j $Jobs
if ($LASTEXITCODE -ne 0) {
    throw "SDK cmake build failed with exit code $LASTEXITCODE"
}

$DllNames = @('rexgpu-xenos-d3d12.dll', 'rexgpu-xenos-vulkan.dll')
$BuiltDlls = @{}

foreach ($dll in $DllNames) {
    $matches = Get-ChildItem -Path $SdkBuildDir -Recurse -Filter $dll -File -ErrorAction SilentlyContinue |
        Where-Object { $_.DirectoryName -match '(^|[\\/])Release($|[\\/])' }
    if (-not $matches -or $matches.Count -eq 0) {
        throw "Could not locate built Release $dll under $SdkBuildDir"
    }
    $found = ($matches | Sort-Object LastWriteTime -Descending | Select-Object -First 1).FullName
    $bytes = [System.IO.File]::ReadAllBytes($found)
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    if (-not $ascii.Contains('readback_resolve_address') -or -not $ascii.Contains('readback_resolve_format')) {
        throw "Built $found is missing targeted HDR readback symbols (readback_resolve_address/format)."
    }
    Write-Host "Verified patched DLL: $found"
    $BuiltDlls[$dll] = $found
}

if (-not $SkipInstall) {
    $InstallBin = Join-Path $SdkInstallDir 'bin'
    if (-not (Test-Path $InstallBin)) {
        throw "SDK install bin directory not found: $InstallBin"
    }
    foreach ($dll in $DllNames) {
        $dst = Join-Path $InstallBin $dll
        $orig = "$dst.orig"
        if ((Test-Path $dst) -and -not (Test-Path $orig)) {
            Copy-Item -Path $dst -Destination $orig -Force
            Write-Host "Backed up original: $orig"
        }
        Copy-Item -Path $BuiltDlls[$dll] -Destination $dst -Force
        Write-Host "Installed patched DLL: $dst"
    }
}

Write-Host "Done."
