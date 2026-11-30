param(
  [ValidateSet("Debug", "Release")]
  [string]$Configuration = "Release",
  [string]$Name = "XDCLAB-CAP-portable",
  [string]$CondaEnvName = "etcap",
  [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"

$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")

. (Join-Path $PSScriptRoot "etcap_env.ps1")

$EnvPath = Get-EtcapCondaPrefix -RepoRoot $RepoRoot -CondaEnvName $CondaEnvName
if (!$EnvPath) {
  throw "Conda environment '$CondaEnvName' not found. Create it with: conda create -y -n $CondaEnvName -c conda-forge python=3.11 qt6-main opencv ninja cmake"
}

$LibraryBin = Join-Path $EnvPath "Library\bin"
$QtBin = Join-Path $EnvPath "Library\bin"
$QtToolBin = Join-Path $EnvPath "Library\lib\qt6\bin"
$QtPlugins = Join-Path $EnvPath "Library\plugins"
if (!(Test-Path $QtPlugins)) {
  $QtPlugins = Join-Path $EnvPath "Library\lib\qt6\plugins"
}
$BuildBin = Join-Path $RepoRoot "build\bin"
$Exe = Join-Path $BuildBin "et_cap_qt.exe"
$DistRoot = Join-Path $RepoRoot "dist"
$PackageDir = Join-Path $DistRoot $Name
$PackageAssetsDir = Join-Path $PackageDir "assets"
$ZipPath = Join-Path $DistRoot "$Name.zip"

function Assert-UnderDirectory {
  param(
    [string]$Path,
    [string]$Parent,
    [string]$Description
  )

  $resolvedPath = [System.IO.Path]::GetFullPath($Path)
  $resolvedParent = [System.IO.Path]::GetFullPath($Parent).TrimEnd('\', '/')
  if (!$resolvedPath.StartsWith($resolvedParent + [System.IO.Path]::DirectorySeparatorChar,
      [System.StringComparison]::OrdinalIgnoreCase) -and
      !$resolvedPath.Equals($resolvedParent, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to operate on $Description outside $resolvedParent`: $resolvedPath"
  }
}

Assert-UnderDirectory -Path $DistRoot -Parent $RepoRoot -Description "dist directory"
Assert-UnderDirectory -Path $PackageDir -Parent $DistRoot -Description "package directory"
Assert-UnderDirectory -Path $ZipPath -Parent $DistRoot -Description "zip path"

if (!$SkipBuild) {
  & (Join-Path $PSScriptRoot "build_windows.ps1") -Configuration $Configuration -CondaEnvName $CondaEnvName
}

if (!(Test-Path $Exe)) {
  throw "et_cap_qt.exe not found. Build first: powershell -ExecutionPolicy Bypass -File scripts\build_windows.ps1"
}

$WinDeployQt = Join-Path $QtBin "windeployqt.exe"
if (!(Test-Path $WinDeployQt)) {
  $WinDeployQt = Join-Path $QtToolBin "windeployqt.exe"
}
if (!(Test-Path $WinDeployQt)) {
  throw "windeployqt.exe not found: $WinDeployQt"
}

if (!(Test-Path $LibraryBin)) {
  throw "Qt/conda Library\bin not found: $LibraryBin"
}

New-Item -ItemType Directory -Force -Path $DistRoot | Out-Null
if (Test-Path $PackageDir) {
  Remove-Item -LiteralPath $PackageDir -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $PackageDir | Out-Null
New-Item -ItemType Directory -Force -Path $PackageAssetsDir | Out-Null

Copy-Item -LiteralPath $Exe -Destination $PackageDir -Force

$gpuRuntimeDlls = @(
  "onnxruntime.dll",
  "onnxruntime_providers_shared.dll",
  "DirectML.dll"
)
foreach ($name in $gpuRuntimeDlls) {
  $candidate = Join-Path $BuildBin $name
  if (!(Test-Path -LiteralPath $candidate)) {
    throw "Required DirectML GPU runtime DLL not found: $candidate"
  }
  Copy-Item -LiteralPath $candidate -Destination $PackageDir -Force
}

$gpuLicenseSource = Join-Path $RepoRoot ".deps\onnxruntime-directml\1.24.4\licenses"
if (!(Test-Path -LiteralPath $gpuLicenseSource)) {
  throw "DirectML GPU runtime licenses not found: $gpuLicenseSource"
}
Copy-Item -LiteralPath $gpuLicenseSource -Destination (Join-Path $PackageDir "licenses") -Recurse -Force

$assetCandidates = @(
  @{
    Name = "xdc_pro_eye_pupil_yolo26seg.onnx"
    Paths = @(
      (Join-Path $BuildBin "assets\xdc_pro_eye_pupil_yolo26seg.onnx"),
      (Join-Path $BuildBin "xdc_pro_eye_pupil_yolo26seg.onnx"),
      (Join-Path $RepoRoot "assets\xdc_pro_eye_pupil_yolo26seg.onnx")
    )
  },
  @{
    Name = "xdc_lite_eye_pupil_yolo26seg.onnx"
    Paths = @(
      (Join-Path $BuildBin "assets\xdc_lite_eye_pupil_yolo26seg.onnx"),
      (Join-Path $BuildBin "xdc_lite_eye_pupil_yolo26seg.onnx"),
      (Join-Path $RepoRoot "assets\xdc_lite_eye_pupil_yolo26seg.onnx")
    )
  },
  @{
    Name = "JetBrainsMono-Regular.ttf"
    Paths = @(
      (Join-Path $BuildBin "assets\JetBrainsMono-Regular.ttf"),
      (Join-Path $BuildBin "JetBrainsMono-Regular.ttf"),
      (Join-Path $RepoRoot "assets\JetBrainsMono-Regular.ttf"),
      (Join-Path $RepoRoot "JetBrainsMono-Regular.ttf")
    )
  },
  @{
    Name = "xdc_lite_eye_fisheye_calibration.yaml"
    Paths = @(
      (Join-Path $BuildBin "assets\xdc_lite_eye_fisheye_calibration.yaml"),
      (Join-Path $RepoRoot "assets\xdc_lite_eye_fisheye_calibration.yaml")
    )
  }
)

foreach ($asset in $assetCandidates) {
  $copied = $false
  foreach ($candidate in $asset.Paths) {
    if (Test-Path $candidate) {
      Copy-Item -LiteralPath $candidate -Destination (Join-Path $PackageAssetsDir $asset.Name) -Force
      $copied = $true
      break
    }
  }
  if (!$copied -and $asset.Name -match '^xdc_(lite_eye_fisheye_calibration\.yaml|(lite|pro)_eye_pupil_yolo26seg\.onnx)$') {
    throw "Required camera-specific asset not found: $($asset.Name)"
  }
}

$tools = @(
  "uvc_smoke.exe",
  "uvc_descriptor_dump.exe",
  "onnx_gpu_smoke.exe",
  "onnx_gpu_video_benchmark.exe"
)

foreach ($tool in $tools) {
  $toolPath = Join-Path $BuildBin $tool
  if (Test-Path $toolPath) {
    Copy-Item -LiteralPath $toolPath -Destination $PackageDir -Force
  }
}

$env:Path = "$LibraryBin;$QtToolBin;$QtBin;$env:Path"
& $WinDeployQt `
  --release `
  --no-translations `
  --no-system-d3d-compiler `
  --no-opengl-sw `
  (Join-Path $PackageDir "et_cap_qt.exe")

$qtDlls = @(
  "Qt6Core.dll",
  "Qt6Gui.dll",
  "Qt6Widgets.dll",
  "Qt6Network.dll",
  "Qt6Svg.dll",
  "Qt6Xml.dll"
)

foreach ($name in $qtDlls) {
  $candidate = Join-Path $LibraryBin $name
  if (!(Test-Path $candidate)) {
    $candidate = Join-Path $QtToolBin $name
  }
  if (Test-Path $candidate) {
    Copy-Item -LiteralPath $candidate -Destination $PackageDir -Force
  }
}

$pluginFolders = @("platforms", "styles", "imageformats", "iconengines", "tls")
foreach ($folder in $pluginFolders) {
  $source = Join-Path $QtPlugins $folder
  if (Test-Path $source) {
    Copy-Item -LiteralPath $source -Destination $PackageDir -Recurse -Force
  }
}

# Match the proven ETAT-QT packaging approach: copy all conda DLLs so clean
# Windows machines do not fail on evolving Qt/backend dependencies.
Get-ChildItem -Path $LibraryBin -Filter "*.dll" -File |
  ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination $PackageDir -Force
  }

if (Test-Path $QtToolBin) {
  Get-ChildItem -Path $QtToolBin -Filter "Qt6*.dll" -File |
    ForEach-Object {
      Copy-Item -LiteralPath $_.FullName -Destination $PackageDir -Force
    }
}

$rootDlls = @(
  "vcruntime140.dll",
  "vcruntime140_1.dll",
  "vcruntime140_threads.dll",
  "msvcp140.dll",
  "msvcp140_1.dll",
  "msvcp140_2.dll",
  "concrt140.dll",
  "vcomp140.dll",
  "ucrtbase.dll"
)

foreach ($name in $rootDlls) {
  $candidate = Join-Path $EnvPath $name
  if (Test-Path $candidate) {
    Copy-Item -LiteralPath $candidate -Destination $PackageDir -Force
  }
}

@"
XDCLAB CAP Portable

Run:
  et_cap_qt.exe

Included tools:
  uvc_smoke.exe
  uvc_descriptor_dump.exe
  onnx_gpu_smoke.exe
  onnx_gpu_video_benchmark.exe

Notes:
  - This package is intended for 64-bit Windows.
  - Pupil ONNX inference uses ONNX Runtime DirectML on the high-performance DirectX 12 GPU; CUDA and cuDNN are not required.
  - Run onnx_gpu_smoke.exe assets\xdc_pro_eye_pupil_yolo26seg.onnx to verify GPU inference.
  - Double-clicking et_cap_qt.exe starts the UI without a terminal window.
  - For real cameras, install/configure the target camera interfaces with Zadig/libusbK as described in the project README.
  - If Windows blocks the zip after download, right-click the zip, open Properties, and choose Unblock before extracting.
  - If the UI starts but cameras do not stream, run uvc_smoke.exe --list from this folder to confirm the USB driver/device state.
"@ | Set-Content -LiteralPath (Join-Path $PackageDir "README.txt") -Encoding UTF8

if (Test-Path $ZipPath) {
  Remove-Item -LiteralPath $ZipPath -Force
}
Compress-Archive -LiteralPath $PackageDir -DestinationPath $ZipPath -Force

$zip = Get-Item -LiteralPath $ZipPath
Write-Host "Package directory: $PackageDir"
Write-Host "Package zip: $ZipPath"
Write-Host "Size: $([Math]::Round($zip.Length / 1MB, 2)) MB"
