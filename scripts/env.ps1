# Toolchain environment for NASCAR 09 (ReXGlue SDK v0.16.0)
# Dot-source before running cmake / ninja / rexglue:
#   . .\scripts\env.ps1

$VsRoot   = 'H:\Apps\Microsoft Visual Studio\18\Community'
$MsvcVer  = '14.52.37025'
$MsvcRoot = "$VsRoot\VC\Tools\MSVC\$MsvcVer"
$LlvmBin  = "$VsRoot\VC\Tools\Llvm\x64\bin"
$NinjaBin = "$VsRoot\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
$CmakeBin = 'C:\Program Files\CMake\bin'
$WinSdk   = 'H:\Windows Kits\10'
$WinVer   = '10.0.19041.0'
$SdkRoot  = 'H:\recomp\n09_rexglue\sdk\win-amd64'

$env:WindowsSdkDir     = "$WinSdk\"
$env:WindowsSDKVersion = "$WinVer\"
$env:VCToolsInstallDir = "$MsvcRoot\"
$env:TEMP              = 'H:\recomp\n09_rexglue\tmp'
$env:TMP               = 'H:\recomp\n09_rexglue\tmp'
New-Item -ItemType Directory -Force -Path $env:TEMP | Out-Null

$env:CMAKE_PREFIX_PATH = ($SdkRoot -replace '\\', '/')
$env:REXGLUE_SDK_ROOT  = $SdkRoot
$env:N09_BUILD_ROOT    = 'H:\recomp\n09_rexglue'

$prepend = @("$SdkRoot\bin", $LlvmBin, $NinjaBin, $CmakeBin, "$MsvcRoot\bin\Hostx64\x64", "$WinSdk\bin\$WinVer\x64") | Where-Object { Test-Path $_ }
$env:PATH = (($prepend -join ';') + ';' + $env:PATH)

$env:INCLUDE = @(
    "$MsvcRoot\include"
    "$WinSdk\Include\$WinVer\ucrt"
    "$WinSdk\Include\$WinVer\shared"
    "$WinSdk\Include\$WinVer\um"
    "$WinSdk\Include\$WinVer\winrt"
    "$WinSdk\Include\$WinVer\cppwinrt"
) -join ';'

$env:LIB = @(
    "$MsvcRoot\lib\x64"
    "$WinSdk\Lib\$WinVer\ucrt\x64"
    "$WinSdk\Lib\$WinVer\um\x64"
) -join ';'

Write-Host "N09 ReXGlue v0.16.0 toolchain ready (VS 2026 + Clang 22.1.3 + Ninja + WinSDK $WinVer + SDK on H:)."
