param(
  [string]$CondaEnvName = "etcap",
  [Parameter(ValueFromRemainingArguments = $true)]
  [string[]]$AppArgs = @()
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BinDir = Join-Path $RepoRoot "build\bin"
$Exe = Join-Path $BinDir "et_cap_qt.exe"

. (Join-Path $PSScriptRoot "etcap_env.ps1")

$CondaPrefix = Get-EtcapCondaPrefix -RepoRoot $RepoRoot -CondaEnvName $CondaEnvName

if (!(Test-Path -LiteralPath $Exe)) {
  & (Join-Path $PSScriptRoot "build_windows.ps1") -CondaEnvName $CondaEnvName
  $CondaPrefix = Get-EtcapCondaPrefix -RepoRoot $RepoRoot -CondaEnvName $CondaEnvName
}

if (!$CondaPrefix) {
  throw "Qt6 runtime environment not found. Expected D:\xdclab-env\env or a valid Conda Qt6 prefix."
}

Add-EtcapRuntimePath -CondaPrefix $CondaPrefix
$env:Path = "$BinDir;$env:Path"

$qtCoreDll = Join-Path $CondaPrefix "Library\bin\Qt6Core.dll"
if (!(Test-Path -LiteralPath $qtCoreDll)) {
  throw "Qt6Core.dll not found under $CondaPrefix\Library\bin"
}

Push-Location $BinDir
try {
  if ($AppArgs.Count -gt 0) {
    & $Exe @AppArgs
  } else {
    & $Exe
  }
} finally {
  Pop-Location
}
