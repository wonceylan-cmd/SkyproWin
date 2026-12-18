<#
.SYNOPSIS
    One-click build & package script for SkyproWin (Driver + App + Core + Tester + Tests).
    Requires Visual Studio 2022 (C++ Desktop), CMake, and Windows Driver Kit (WDK 10/11).
#>
[CmdletBinding()]
param(
    [string]$Configuration = "Release",
    [string]$Platform = "x64",
    [switch]$SkipDriver
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = $PSScriptRoot
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    Write-Error "Visual Studio 2022 not found (missing $vswhere). Install VS 2022 Build Tools + C++ Desktop + WDK first."
}

$vsPath = & $vswhere -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    Write-Error "Visual Studio C++ x64 build tools not found."
}

$msbuild = Join-Path $vsPath "MSBuild\Current\Bin\amd64\MSBuild.exe"
if (-not (Test-Path $msbuild)) {
    $msbuild = Join-Path $vsPath "MSBuild\Current\Bin\MSBuild.exe"
}

if (-not $SkipDriver) {
    $kitsInclude = "${env:ProgramFiles(x86)}\Windows Kits\10\Include"
    $hasWdk = (Get-ChildItem $kitsInclude -Recurse -Filter "vhf.h" -ErrorAction SilentlyContinue | Select-Object -First 1)
    if (-not $hasWdk) {
        Write-Error "WDK (vhf.h) not found under $kitsInclude. Install Windows Driver Kit (WDK) matching your Windows SDK."
    }

    Write-Host "[1/4] Building UMDF2 Virtual HID Driver ($Configuration|$Platform)..."
    & $msbuild "$Root\src\driver\SkyproVHID.vcxproj" /p:Configuration=$Configuration /p:Platform=$Platform /m
    if ($LASTEXITCODE -ne 0) { Write-Error "Driver build failed." }
}

Write-Host "[2/4] Configuring and building user-mode apps via CMake..."
$cmake = Get-Command cmake -ErrorAction SilentlyContinue
$cmakeExe = if ($cmake) { $cmake.Source } else { Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" }
if (-not (Test-Path $cmakeExe)) {
    Write-Error "CMake not found."
}

& $cmakeExe -S "$Root" -B "$Root\build" -G "Visual Studio 17 2022" -A $Platform
if ($LASTEXITCODE -ne 0) { Write-Error "CMake configure failed." }

& $cmakeExe --build "$Root\build" --config $Configuration --parallel
if ($LASTEXITCODE -ne 0) { Write-Error "CMake build failed." }

Write-Host "[3/4] Running unit tests..."
$ctestExe = Join-Path (Split-Path $cmakeExe -Parent) "ctest.exe"
& $ctestExe --test-dir "$Root\build" -C $Configuration --output-on-failure
if ($LASTEXITCODE -ne 0) { Write-Error "Unit tests failed." }

Write-Host "[4/4] Packaging distributable ZIP..."
$distDir = Join-Path $Root "dist\SkyproWin-win64"
if (Test-Path $distDir) { Remove-Item $distDir -Recurse -Force }
New-Item -ItemType Directory -Path "$distDir\driver" -Force | Out-Null
New-Item -ItemType Directory -Path "$distDir\scripts" -Force | Out-Null

$binOut = Join-Path $Root "build\$Configuration"
foreach ($exe in @("SkyproWinApp.exe", "SkyproWinCore.exe", "SkyproWinTester.exe")) {
    Copy-Item (Join-Path $binOut $exe) $distDir -Force
}
Copy-Item "$Root\scripts\install_vhid.ps1" "$distDir\scripts\" -Force
Copy-Item "$Root\scripts\uninstall_vhid.ps1" "$distDir\scripts\" -Force
Copy-Item "$Root\README.md" $distDir -Force

if (-not $SkipDriver) {
    $drvPkg = Get-ChildItem "$Root\src\driver" -Recurse -Filter "SkyproVHID.inf" |
        Where-Object { $_.FullName -like "*$Configuration*\SkyproVHID\SkyproVHID.inf" } |
        Select-Object -First 1
    if ($drvPkg) {
        Copy-Item (Join-Path $drvPkg.DirectoryName "*") "$distDir\driver\" -Recurse -Force
    } else {
        $drvOut = Get-ChildItem "$Root\src\driver" -Recurse -Filter "SkyproVHID.dll" |
            Where-Object { $_.FullName -like "*$Configuration*" } |
            Select-Object -First 1
        if ($drvOut) {
            Copy-Item (Join-Path $drvOut.DirectoryName "*") "$distDir\driver\" -Recurse -Force
        }
    }
}

$zipPath = Join-Path $Root "dist\SkyproWin-win64.zip"
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
Compress-Archive -Path "$distDir\*" -DestinationPath $zipPath
Write-Host "Build & packaging complete: $zipPath"
