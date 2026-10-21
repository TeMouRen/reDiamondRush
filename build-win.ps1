param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Debug"
)

$ErrorActionPreference = "Stop"

function Get-DiamondRushCacheValue {
    param(
        [Parameter(Mandatory = $true)]
        [string]$CachePath,
        [Parameter(Mandatory = $true)]
        [string]$Name
    )

    if (!(Test-Path -LiteralPath $CachePath)) {
        return $null
    }

    $line = Get-Content -LiteralPath $CachePath | Where-Object {
        $_ -match "^$([regex]::Escape($Name)):[^=]*=(.*)$"
    } | Select-Object -First 1
    if (-not $line) {
        return $null
    }
    return ($line -split "=", 2)[1]
}

function ConvertTo-DiamondRushComparablePath {
    param([AllowNull()][string]$Path)

    if ([string]::IsNullOrWhiteSpace($Path)) {
        return ""
    }
    try {
        $Path = [IO.Path]::GetFullPath($Path)
    } catch {
        # Keep the original cache value so the caller can still detect a mismatch.
    }
    return $Path.Replace("\", "/").TrimEnd("/").ToLowerInvariant()
}

function Get-DiamondRushWindowsToolchain {
    $programFilesX86 = [Environment]::GetFolderPath(
        [Environment+SpecialFolder]::ProgramFilesX86)
    $vswhere = Join-Path $programFilesX86 `
        "Microsoft Visual Studio\Installer\vswhere.exe"
    if (!(Test-Path -LiteralPath $vswhere)) {
        $pathVswhere = Get-Command vswhere.exe -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($pathVswhere) {
            $vswhere = $pathVswhere.Source
        }
    }
    if (!(Test-Path -LiteralPath $vswhere)) {
        throw "Visual Studio Installer (vswhere.exe) was not found."
    }

    $vsPath = & $vswhere -latest -products * `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath | Select-Object -First 1
    $vsVersion = & $vswhere -latest -products * `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationVersion | Select-Object -First 1
    if (-not $vsPath -or -not $vsVersion) {
        throw "The Visual Studio C++ toolchain was not found."
    }
    $vsPath = $vsPath.Trim()
    $vsVersion = $vsVersion.Trim()
    $vsMajor = ([version]$vsVersion).Major

    $bundledBin = Join-Path $vsPath `
        "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
    $cmakeCandidates = @()
    $bundledCmake = Join-Path $bundledBin "cmake.exe"
    if (Test-Path -LiteralPath $bundledCmake) {
        $cmakeCandidates += $bundledCmake
    }
    $pathCmake = Get-Command cmake.exe -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($pathCmake -and $pathCmake.Source -notin $cmakeCandidates) {
        $cmakeCandidates += $pathCmake.Source
    }

    $cmake = $null
    $generator = $null
    foreach ($candidate in $cmakeCandidates) {
        $candidate = [IO.Path]::GetFullPath($candidate)
        if ([IO.Path]::GetExtension($candidate) -ne ".exe" -or
            $candidate -match "(?i)(msys|mingw|cygwin)") {
            continue
        }
        $helpText = (& $candidate --help 2>$null) -join "`n"
        if ($LASTEXITCODE -ne 0) {
            continue
        }
        $match = [regex]::Match(
            $helpText,
            "Visual Studio $vsMajor [0-9]{4}")
        if ($match.Success) {
            $cmake = $candidate
            $generator = $match.Value
            break
        }
    }
    if (-not $cmake) {
        throw "No CMake installation provides a generator for Visual Studio $vsMajor."
    }

    return [pscustomobject]@{
        VisualStudioPath = $vsPath
        VisualStudioVersion = $vsVersion
        CMake = $cmake
        Generator = $generator
    }
}

function Get-DiamondRushConfigureArguments {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Root,
        [Parameter(Mandatory = $true)]
        [string]$BuildDirectory,
        [Parameter(Mandatory = $true)]
        [pscustomobject]$Toolchain
    )

    $arguments = @(
        "-S", $Root,
        "-B", $BuildDirectory,
        "-G", $Toolchain.Generator,
        "-A", "x64"
    )
    $cachePath = Join-Path $BuildDirectory "CMakeCache.txt"
    if (!(Test-Path -LiteralPath $cachePath)) {
        return $arguments
    }

    $refreshReasons = @()
    $cachedGenerator = Get-DiamondRushCacheValue $cachePath "CMAKE_GENERATOR"
    if ($cachedGenerator -ne $Toolchain.Generator) {
        $refreshReasons += "generator changed"
    }
    $cachedInstance = Get-DiamondRushCacheValue `
        $cachePath "CMAKE_GENERATOR_INSTANCE"
    if ((ConvertTo-DiamondRushComparablePath $cachedInstance) -ne
        (ConvertTo-DiamondRushComparablePath $Toolchain.VisualStudioPath)) {
        $refreshReasons += "Visual Studio instance changed"
    }
    $cachedCMake = Get-DiamondRushCacheValue $cachePath "CMAKE_COMMAND"
    if ((ConvertTo-DiamondRushComparablePath $cachedCMake) -ne
        (ConvertTo-DiamondRushComparablePath $Toolchain.CMake)) {
        $refreshReasons += "CMake location changed"
    }
    $cachedPlatform = Get-DiamondRushCacheValue `
        $cachePath "CMAKE_GENERATOR_PLATFORM"
    if ($cachedPlatform -ne "x64") {
        $refreshReasons += "platform changed"
    }

    if ($refreshReasons.Count -gt 0) {
        Write-Host "Refreshing stale CMake cache: $($refreshReasons -join ', ')"
        return @("--fresh") + $arguments
    }
    return $arguments
}

function Write-DiamondRushWindowsToolchain {
    param(
        [Parameter(Mandatory = $true)]
        [pscustomobject]$Toolchain
    )

    Write-Host "Visual Studio: $($Toolchain.VisualStudioPath)"
    Write-Host "CMake: $($Toolchain.CMake)"
    Write-Host "Generator: $($Toolchain.Generator)"
}

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root "build\windows-msvc"
$toolchain = Get-DiamondRushWindowsToolchain
Write-DiamondRushWindowsToolchain $toolchain
$configureArguments = @(
    Get-DiamondRushConfigureArguments $root $buildDir $toolchain)

& $toolchain.CMake @configureArguments
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

& $toolchain.CMake --build $buildDir --config $Configuration --target diamond_rush_win -- /m:1
exit $LASTEXITCODE
