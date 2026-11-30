param(
  [string]$Destination = "",
  [switch]$KeepPackageCache
)

$ErrorActionPreference = "Stop"

$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
if (!$Destination) {
  $Destination = Join-Path $RepoRoot ".deps\onnxruntime-directml\1.24.4"
}
$Destination = [System.IO.Path]::GetFullPath($Destination)
$DepsRoot = [System.IO.Path]::GetFullPath((Join-Path $RepoRoot ".deps"))
if (!$Destination.StartsWith($DepsRoot + [System.IO.Path]::DirectorySeparatorChar,
    [System.StringComparison]::OrdinalIgnoreCase)) {
  throw "GPU runtime destination must be below $DepsRoot`: $Destination"
}

$OrtVersion = "1.24.4"
$DirectMLVersion = "1.15.4"
$OrtSha256 = "57E9F11B73437BEF7A309496135D4C1F96B1A8E9DDBA60013FA27BFC1D788681"
$DirectMLSha256 = "4E7CB7DDCE8CF837A7A75DC029209B520CA0101470FCDF275C1F49736A3615B9"
$CacheDir = Join-Path $DepsRoot "cache"
$OrtPackage = Join-Path $CacheDir "Microsoft.ML.OnnxRuntime.DirectML.$OrtVersion.nupkg"
$DirectMLPackage = Join-Path $CacheDir "Microsoft.AI.DirectML.$DirectMLVersion.nupkg"
$OrtUrl = "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/$OrtVersion/microsoft.ml.onnxruntime.directml.$OrtVersion.nupkg"
$DirectMLUrl = "https://api.nuget.org/v3-flatcontainer/microsoft.ai.directml/$DirectMLVersion/microsoft.ai.directml.$DirectMLVersion.nupkg"

function Get-VerifiedPackage {
  param(
    [string]$Path,
    [string]$Url,
    [string]$ExpectedSha256
  )

  if (Test-Path -LiteralPath $Path) {
    $actual = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
    if ($actual -eq $ExpectedSha256) {
      return
    }
    Remove-Item -LiteralPath $Path -Force
  }

  Write-Host "Downloading $Url"
  Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $Path
  $actual = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
  if ($actual -ne $ExpectedSha256) {
    Remove-Item -LiteralPath $Path -Force
    throw "SHA-256 mismatch for $Url. Expected $ExpectedSha256, got $actual."
  }
}

function Copy-ZipEntry {
  param(
    [System.IO.Compression.ZipArchive]$Archive,
    [string]$EntryName,
    [string]$OutputPath
  )

  $entry = $Archive.GetEntry($EntryName)
  if (!$entry) {
    throw "Required package entry is missing: $EntryName"
  }
  $parent = Split-Path -Parent $OutputPath
  New-Item -ItemType Directory -Force -Path $parent | Out-Null
  [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $OutputPath, $true)
}

function Copy-ZipPrefix {
  param(
    [System.IO.Compression.ZipArchive]$Archive,
    [string]$Prefix,
    [string]$OutputDirectory
  )

  foreach ($entry in $Archive.Entries) {
    if (!$entry.FullName.StartsWith($Prefix, [System.StringComparison]::Ordinal) -or
        $entry.FullName.EndsWith("/", [System.StringComparison]::Ordinal)) {
      continue
    }
    $relative = $entry.FullName.Substring($Prefix.Length).Replace('/', [System.IO.Path]::DirectorySeparatorChar)
    Copy-ZipEntry -Archive $Archive -EntryName $entry.FullName -OutputPath (Join-Path $OutputDirectory $relative)
  }
}

$readyFiles = @(
  (Join-Path $Destination "include\onnxruntime_cxx_api.h"),
  (Join-Path $Destination "include\dml_provider_factory.h"),
  (Join-Path $Destination "include\DirectML.h"),
  (Join-Path $Destination "lib\onnxruntime.lib"),
  (Join-Path $Destination "bin\onnxruntime.dll"),
  (Join-Path $Destination "bin\onnxruntime_providers_shared.dll"),
  (Join-Path $Destination "bin\DirectML.dll")
)
if (($readyFiles | Where-Object { !(Test-Path -LiteralPath $_) }).Count -eq 0) {
  Write-Host "ONNX Runtime DirectML is ready: $Destination"
  exit 0
}

New-Item -ItemType Directory -Force -Path $CacheDir | Out-Null

# Reuse packages downloaded during manual setup when present.
$ScratchOrt = Join-Path $RepoRoot "scratch\Microsoft.ML.OnnxRuntime.DirectML.$OrtVersion.nupkg"
$ScratchDirectML = Join-Path $RepoRoot "scratch\Microsoft.AI.DirectML.$DirectMLVersion.nupkg"
if (!(Test-Path -LiteralPath $OrtPackage) -and (Test-Path -LiteralPath $ScratchOrt)) {
  Move-Item -LiteralPath $ScratchOrt -Destination $OrtPackage
}
if (!(Test-Path -LiteralPath $DirectMLPackage) -and (Test-Path -LiteralPath $ScratchDirectML)) {
  Move-Item -LiteralPath $ScratchDirectML -Destination $DirectMLPackage
}

Get-VerifiedPackage -Path $OrtPackage -Url $OrtUrl -ExpectedSha256 $OrtSha256
Get-VerifiedPackage -Path $DirectMLPackage -Url $DirectMLUrl -ExpectedSha256 $DirectMLSha256

Add-Type -AssemblyName System.IO.Compression.FileSystem
$staging = "$Destination.staging"
if (Test-Path -LiteralPath $staging) {
  Remove-Item -LiteralPath $staging -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $staging | Out-Null

$ortArchive = [System.IO.Compression.ZipFile]::OpenRead($OrtPackage)
try {
  Copy-ZipPrefix -Archive $ortArchive -Prefix "build/native/include/" -OutputDirectory (Join-Path $staging "include")
  Copy-ZipEntry -Archive $ortArchive -EntryName "runtimes/win-x64/native/onnxruntime.lib" -OutputPath (Join-Path $staging "lib\onnxruntime.lib")
  Copy-ZipEntry -Archive $ortArchive -EntryName "runtimes/win-x64/native/onnxruntime.dll" -OutputPath (Join-Path $staging "bin\onnxruntime.dll")
  Copy-ZipEntry -Archive $ortArchive -EntryName "runtimes/win-x64/native/onnxruntime_providers_shared.dll" -OutputPath (Join-Path $staging "bin\onnxruntime_providers_shared.dll")
  Copy-ZipEntry -Archive $ortArchive -EntryName "LICENSE" -OutputPath (Join-Path $staging "licenses\ONNXRuntime-LICENSE.txt")
  Copy-ZipEntry -Archive $ortArchive -EntryName "ThirdPartyNotices.txt" -OutputPath (Join-Path $staging "licenses\ONNXRuntime-ThirdPartyNotices.txt")
} finally {
  $ortArchive.Dispose()
}

$directMLArchive = [System.IO.Compression.ZipFile]::OpenRead($DirectMLPackage)
try {
  Copy-ZipPrefix -Archive $directMLArchive -Prefix "include/" -OutputDirectory (Join-Path $staging "include")
  Copy-ZipEntry -Archive $directMLArchive -EntryName "bin/x64-win/DirectML.dll" -OutputPath (Join-Path $staging "bin\DirectML.dll")
  Copy-ZipEntry -Archive $directMLArchive -EntryName "LICENSE.txt" -OutputPath (Join-Path $staging "licenses\DirectML-LICENSE.txt")
  Copy-ZipEntry -Archive $directMLArchive -EntryName "ThirdPartyNotices.txt" -OutputPath (Join-Path $staging "licenses\DirectML-ThirdPartyNotices.txt")
} finally {
  $directMLArchive.Dispose()
}

if (Test-Path -LiteralPath $Destination) {
  Remove-Item -LiteralPath $Destination -Recurse -Force
}
Move-Item -LiteralPath $staging -Destination $Destination

if (!$KeepPackageCache) {
  Remove-Item -LiteralPath $OrtPackage -Force
  Remove-Item -LiteralPath $DirectMLPackage -Force
}

Write-Host "ONNX Runtime DirectML installed: $Destination"
