param(
  [string[]]$Args = @("--all", "--seconds", "5")
)

$ErrorActionPreference = "Stop"
$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$Exe = Join-Path $RepoRoot "build\bin\uvc_smoke.exe"

if (!(Test-Path $Exe)) {
  & (Join-Path $PSScriptRoot "build_windows.ps1")
}

& $Exe @Args
