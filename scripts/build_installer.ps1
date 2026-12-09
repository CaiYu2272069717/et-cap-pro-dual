param(
  [string]$OutputDir = "",
  [string]$OutputBase = "XDCLAB-Pro-Special-Test-Setup-20261209",
  [switch]$SkipPortableRebuild
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$PortableDir = Join-Path $RepoRoot "dist\ET-Cap-ProV1-Special"
if (!$OutputDir) {
  $OutputDir = Split-Path -Parent $RepoRoot
}

if (!$SkipPortableRebuild -or !(Test-Path (Join-Path $PortableDir "app\et_cap_qt.exe"))) {
  & (Join-Path $PSScriptRoot "package_portable.ps1") -OutputDir $PortableDir
}

$isccCandidates = @(
  "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
  "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
  "C:\Program Files\Inno Setup 6\ISCC.exe"
)
$iscc = $null
foreach ($c in $isccCandidates) {
  if ($c -and (Test-Path $c)) { $iscc = $c; break }
}
if (!$iscc) {
  $cmd = Get-Command iscc -ErrorAction SilentlyContinue
  if ($cmd) { $iscc = $cmd.Source }
}
if (!$iscc) {
  throw "Inno Setup 6 (ISCC.exe) not found. Install with: winget install JRSoftware.InnoSetup"
}

$issFile = Join-Path $PSScriptRoot "installer.iss"
$iconFile = Join-Path $RepoRoot "resources\icons\app_icon.ico"

Write-Host "=== Compiling Windows Installer EXE via Inno Setup 6 ==="
Write-Host "ISCC   : $iscc"
Write-Host "Source : $PortableDir"
Write-Host "Output : $OutputDir\$OutputBase.exe"

& $iscc "/DSourceDir=$PortableDir" "/DOutputDir=$OutputDir" "/DOutputBase=$OutputBase" "/DIconFile=$iconFile" $issFile
if ($LASTEXITCODE -ne 0) {
  throw "ISCC failed with exit code $LASTEXITCODE"
}

$exePath = Join-Path $OutputDir "$OutputBase.exe"
$sizeMb = [math]::Round((Get-Item $exePath).Length / 1MB, 1)
Write-Host "=== Installer built: $exePath (${sizeMb} MB) ==="
Get-FileHash $exePath -Algorithm SHA256 | Format-Table -AutoSize
