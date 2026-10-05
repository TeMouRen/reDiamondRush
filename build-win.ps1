param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Debug"
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root "build\windows-msvc"
. (Join-Path $root "tools\windows-cmake.ps1")
$toolchain = Get-DiamondRushWindowsToolchain
Write-DiamondRushWindowsToolchain $toolchain
$configureArguments = @(
    Get-DiamondRushConfigureArguments $root $buildDir $toolchain)
$configureArguments += "-DDIAMOND_RUSH_BUILD_TOOLS=OFF"
$configureArguments += "-DBUILD_TESTING=OFF"

& $toolchain.CMake @configureArguments
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

& $toolchain.CMake --build $buildDir --config $Configuration -- /m:1
exit $LASTEXITCODE
