param(
  [string]$Name = "ETCAP-QT-source"
)

$ErrorActionPreference = "Stop"

$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$PackageRoot = Join-Path $RepoRoot "release"
$StageRoot = Join-Path $PackageRoot $Name
$ZipPath = Join-Path $PackageRoot "$Name.zip"

$ResolvedRepo = [System.IO.Path]::GetFullPath([string]$RepoRoot)
$ResolvedPackageRoot = [System.IO.Path]::GetFullPath($PackageRoot)
$ResolvedStageRoot = [System.IO.Path]::GetFullPath($StageRoot)
if (!$ResolvedPackageRoot.StartsWith($ResolvedRepo, [System.StringComparison]::OrdinalIgnoreCase) -or
    !$ResolvedStageRoot.StartsWith($ResolvedPackageRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
  throw "Refusing to package outside repo release directory: $ResolvedStageRoot"
}

if (Test-Path $StageRoot) {
  Remove-Item -LiteralPath $StageRoot -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $StageRoot | Out-Null

$items = @(
  "CMakeLists.txt",
  "README.md",
  "Desktop 1.png",
  "Desktop 1.svg",
  "assets",
  "cmake",
  "docs",
  "scripts",
  "src",
  "third_party"
)

foreach ($item in $items) {
  $source = Join-Path $RepoRoot $item
  if (Test-Path $source) {
    Copy-Item -LiteralPath $source -Destination $StageRoot -Recurse -Force
  }
}

Get-ChildItem -LiteralPath $StageRoot -Directory -Force -Recurse |
  Where-Object { $_.Name -eq ".git" } |
  Sort-Object FullName -Descending |
  ForEach-Object { Remove-Item -LiteralPath $_.FullName -Recurse -Force }

$localNotes = Join-Path $StageRoot "LOCAL_BUILD_FIRST.txt"
Set-Content -LiteralPath $localNotes -Encoding UTF8 -Value @"
ETCAP-Pro source package

This package intentionally does not include build outputs, conda environments, or exe files.
Build on the target Windows computer:

1. Install Visual Studio with "Desktop development with C++".
2. Create the Qt/OpenCV environment:
   conda create -y -n etcap -c conda-forge python=3.11 qt6-main opencv ninja cmake
3. The build script will use Visual Studio plus CMake/Ninja from the `etcap` environment.
4. Export the XDC-Lite YOLO26-Seg pupil model if assets\xdc_lite_eye_pupil_yolo26seg.onnx is missing:
   powershell -ExecutionPolicy Bypass -File scripts\export_xdc_lite_eye_pupil_yolo26seg_onnx.ps1
5. Build:
   powershell -ExecutionPolicy Bypass -File scripts\build_windows.ps1
6. Run:
   powershell -ExecutionPolicy Bypass -File scripts\run_ui.ps1

For real hardware, configure the camera interfaces with Zadig/libusbK as described in README.md.
"@

if (Test-Path $ZipPath) {
  Remove-Item -LiteralPath $ZipPath -Force
}
Compress-Archive -LiteralPath $StageRoot -DestinationPath $ZipPath -Force

$zip = Get-Item -LiteralPath $ZipPath
Write-Host "Source package: $($zip.FullName)"
Write-Host "Size: $([Math]::Round($zip.Length / 1MB, 2)) MB"
