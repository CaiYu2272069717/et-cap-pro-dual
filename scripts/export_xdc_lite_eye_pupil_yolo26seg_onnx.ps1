param(
  [string]$Python = "",
  [string]$CondaEnvName = "etcap",
  [string]$YoloRepo = "",
  [string]$Weights = "assets\xdc_lite_eye_pupil_yolo26seg.pt",
  [string]$Output = "assets\xdc_lite_eye_pupil_yolo26seg.onnx"
)

$ErrorActionPreference = "Stop"
$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")

. (Join-Path $PSScriptRoot "etcap_env.ps1")

if (!$Python) {
  $CondaPrefix = Get-EtcapCondaPrefix -RepoRoot $RepoRoot -CondaEnvName $CondaEnvName
  if (!$CondaPrefix) {
    throw "Conda environment '$CondaEnvName' not found. Create it with: conda create -y -n $CondaEnvName -c conda-forge python=3.11 qt6-main opencv ninja cmake"
  }
  $Python = Join-Path $CondaPrefix "python.exe"
}
elseif (![System.IO.Path]::IsPathRooted($Python)) {
  $Python = Join-Path $RepoRoot $Python
}

if (![System.IO.Path]::IsPathRooted($Weights)) {
  $Weights = Join-Path $RepoRoot $Weights
}
if (![System.IO.Path]::IsPathRooted($Output)) {
  $Output = Join-Path $RepoRoot $Output
}

$OutputDir = Split-Path -Parent $Output
if ($OutputDir) {
  New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
}

$argsList = @(
  (Join-Path $PSScriptRoot "export_xdc_lite_eye_pupil_yolo26seg_onnx.py"),
  "--weights", $Weights,
  "--output", $Output
)

if ($YoloRepo) {
  $argsList += @("--yolo-repo", $YoloRepo)
}

& $Python @argsList
if ($LASTEXITCODE -ne 0) {
  throw "ONNX export failed with exit code $LASTEXITCODE"
}
