param(
  [ValidateSet("Debug", "Release")]
  [string]$Configuration = "Release",
  [string]$CondaEnvName = "etcap",
  [string]$CMakePath = ""
)

$ErrorActionPreference = "Stop"
$env:VSLANG = "1033"
$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$BuildDir = Join-Path $RepoRoot "build"
$VsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"

. (Join-Path $PSScriptRoot "etcap_env.ps1")

$CondaPrefix = Get-EtcapCondaPrefix -RepoRoot $RepoRoot -CondaEnvName $CondaEnvName
if (!$CondaPrefix) {
  throw "Conda environment '$CondaEnvName' not found. Create it with: conda create -y -n $CondaEnvName -c conda-forge python=3.11 qt6-main opencv ninja cmake"
}

$QtPrefix = Join-Path $CondaPrefix "Library"
$QtBin = Join-Path $QtPrefix "bin"

$CacheFile = Join-Path $BuildDir "CMakeCache.txt"
if (Test-Path $CacheFile) {
  $HomeLine = Get-Content -LiteralPath $CacheFile | Where-Object { $_ -like "CMAKE_HOME_DIRECTORY:*" } | Select-Object -First 1
  if ($HomeLine -match "=(.*)$") {
    $CachedSource = [System.IO.Path]::GetFullPath($Matches[1]).TrimEnd('\', '/')
    $CurrentSource = [System.IO.Path]::GetFullPath([string]$RepoRoot).TrimEnd('\', '/')
    if ($CachedSource -ne $CurrentSource) {
      Write-Host "CMake cache was created for $CachedSource; regenerating for $CurrentSource."
      Remove-Item -LiteralPath $CacheFile -Force
      Remove-Item -LiteralPath (Join-Path $BuildDir "CMakeFiles") -Recurse -Force -ErrorAction SilentlyContinue
    }
  }
}

if (!(Test-Path $VsWhere)) {
  throw "vswhere.exe not found. Install Visual Studio with Desktop development with C++."
}

$VsPath = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$VsPath) {
  throw "Visual Studio C++ toolchain not found. Install Desktop development with C++."
}

$VcVars = Join-Path $VsPath "VC\Auxiliary\Build\vcvars64.bat"
if (!(Test-Path $VcVars)) {
  throw "vcvars64.bat not found at $VcVars"
}

$VsCMake = Join-Path $VsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$CMakeCandidates = @()
if ($CMakePath) {
  $CMakeCandidates += $CMakePath
}
$CMakeCandidates += $VsCMake
$CMakeCandidates += "D:\CMake\bin\cmake.exe"
$CMakeCandidates += "${env:ProgramFiles}\CMake\bin\cmake.exe"
$CMakeCandidates += (Join-Path $QtBin "cmake.exe")

$CMake = $null
foreach ($Candidate in $CMakeCandidates) {
  if ($Candidate -and (Test-Path -LiteralPath $Candidate)) {
    $CMake = $Candidate
    break
  }
}
if (!$CMake) {
  $Command = Get-Command cmake -ErrorAction SilentlyContinue
  if ($Command) {
    $CMake = $Command.Source
  }
}
if (!$CMake) {
  throw "cmake.exe not found. Install CMake or pass -CMakePath C:\Path\To\cmake.exe."
}

Add-EtcapRuntimePath -CondaPrefix $CondaPrefix

$GpuSetup = Join-Path $PSScriptRoot "setup_gpu_inference.ps1"
& $GpuSetup

Write-Host "Using conda environment: $CondaPrefix"
Write-Host "Using CMake: $CMake"

cmd /c "`"$VcVars`" && `"$CMake`" -S `"$RepoRoot`" -B `"$BuildDir`" -G Ninja -DCMAKE_BUILD_TYPE=$Configuration -DCMAKE_PREFIX_PATH=`"$QtPrefix`" && `"$CMake`" --build `"$BuildDir`" --config $Configuration"
if ($LASTEXITCODE -ne 0) {
  throw "CMake build failed with exit code $LASTEXITCODE"
}
