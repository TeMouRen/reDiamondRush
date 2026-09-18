param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Debug"
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root "build\debug-msvc"

$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (!(Test-Path $vswhere)) {
    throw "Visual Studio Installer was not found."
}

$vsPath = & $vswhere -latest -products * `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -property installationPath
$vsVersion = & $vswhere -latest -products * `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -property installationVersion
if (-not $vsPath -or -not $vsVersion) {
    throw "The Visual Studio C++ toolchain was not found."
}

$vsMajor = ([version]$vsVersion).Major
$bundledCmake = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$cmakeCandidates = @()
if (Test-Path $bundledCmake) {
    $cmakeCandidates += $bundledCmake
}
$pathCmake = Get-Command cmake.exe -ErrorAction SilentlyContinue | Select-Object -First 1
if ($pathCmake -and $pathCmake.Source -notin $cmakeCandidates) {
    $cmakeCandidates += $pathCmake.Source
}

$cmake = $null
$generator = $null
foreach ($candidate in $cmakeCandidates) {
    $match = (& $candidate --help 2>$null | `
        Select-String "Visual Studio $vsMajor [0-9]{4}").Matches | `
        Select-Object -First 1
    if ($LASTEXITCODE -eq 0 -and $match) {
        $cmake = $candidate
        $generator = $match.Value
        break
    }
}
if (-not $cmake) {
    throw "No CMake installation provides a generator for Visual Studio $vsMajor."
}

$cachePath = Join-Path $buildDir "CMakeCache.txt"
if (Test-Path $cachePath) {
    $cachedGenerator = Get-Content $cachePath | `
        Select-String '^CMAKE_GENERATOR:INTERNAL=(.+)$' | `
        ForEach-Object { $_.Matches[0].Groups[1].Value }
    if ($cachedGenerator -and $cachedGenerator -ne $generator) {
        throw "Build directory uses '$cachedGenerator'; expected '$generator'. Remove the build directory and retry."
    }
}

& $cmake -S $root -B $buildDir -G $generator -A x64
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

& $cmake --build $buildDir --config $Configuration -- /m:1
exit $LASTEXITCODE
