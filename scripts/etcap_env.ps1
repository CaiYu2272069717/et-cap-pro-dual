function Get-EtcapCondaCommand {
  if ($env:CONDA_EXE -and (Test-Path -LiteralPath $env:CONDA_EXE)) {
    return $env:CONDA_EXE
  }

  $conda = Get-Command conda -ErrorAction SilentlyContinue
  if ($conda) {
    return $conda.Source
  }

  $candidates = @(
    (Join-Path $env:USERPROFILE "miniforge3\condabin\conda.bat"),
    (Join-Path $env:USERPROFILE "miniforge3\Library\bin\conda.bat"),
    (Join-Path $env:USERPROFILE "miniconda3\condabin\conda.bat"),
    (Join-Path $env:USERPROFILE "anaconda3\Scripts\conda.exe"),
    (Join-Path $env:USERPROFILE "Documents\Software\miniforge3\Library\bin\conda.bat"),
    "C:\ProgramData\miniforge3\condabin\conda.bat",
    "C:\ProgramData\miniconda3\condabin\conda.bat",
    "C:\ProgramData\anaconda3\Scripts\conda.exe"
  )

  foreach ($candidate in $candidates) {
    if ($candidate -and (Test-Path -LiteralPath $candidate)) {
      return $candidate
    }
  }

  return ""
}

function Get-EtcapCondaPrefix {
  param(
    [Parameter(Mandatory = $true)]
    [string]$RepoRoot,
    [string]$CondaEnvName = "etcap"
  )

  $localEnv = Join-Path $RepoRoot ".conda-etcap-pro"
  if (Test-Path -LiteralPath (Join-Path $localEnv "Library\lib\cmake\Qt6\Qt6Config.cmake")) {
    return $localEnv
  }

  # Match the exact Qt/OpenCV prefix recorded in build/CMakeCache.txt so runtime DLLs
  # never mismatch the compiled binary (e.g. Qt 6.11.1 vs cy2's mixed Qt 6.7.2/6.7.3).
  $cacheFile = Join-Path $RepoRoot "build\CMakeCache.txt"
  if (Test-Path -LiteralPath $cacheFile) {
    $prefixLine = Get-Content -LiteralPath $cacheFile | Where-Object { $_ -like "CMAKE_PREFIX_PATH:*" } | Select-Object -First 1
    if ($prefixLine -match "=(.*)$") {
      $cachedLib = $Matches[1].Trim()
      $cachedPrefix = Split-Path -Parent $cachedLib
      if ($cachedPrefix -and (Test-Path -LiteralPath (Join-Path $cachedPrefix "Library\lib\cmake\Qt6\Qt6Config.cmake"))) {
        return $cachedPrefix
      }
    }
  }

  $defaultLockedEnv = "D:\xdclab-env\env"
  if (Test-Path -LiteralPath (Join-Path $defaultLockedEnv "Library\lib\cmake\Qt6\Qt6Config.cmake")) {
    return $defaultLockedEnv
  }

  if ($env:CONDA_PREFIX) {
    $activeQtConfig = Join-Path $env:CONDA_PREFIX "Library\lib\cmake\Qt6\Qt6Config.cmake"
    if ($env:CONDA_DEFAULT_ENV -eq $CondaEnvName -or (Test-Path -LiteralPath $activeQtConfig)) {
      return $env:CONDA_PREFIX
    }
  }

  $conda = Get-EtcapCondaCommand
  if (!$conda) {
    return ""
  }

  $envList = & $conda env list 2>$null
  foreach ($line in $envList) {
    $clean = ($line -replace "\*", "" -replace "\+", "").Trim()
    if (!$clean -or $clean.StartsWith("#")) {
      continue
    }

    $parts = $clean -split "\s+", 2
    if ($parts.Length -eq 2 -and $parts[0] -eq $CondaEnvName) {
      return $parts[1].Trim()
    }
  }

  return ""
}

function Get-EtcapLibraryPrefix {
  param(
    [Parameter(Mandatory = $true)]
    [string]$RepoRoot,
    [string]$CondaEnvName = "etcap"
  )

  $prefix = Get-EtcapCondaPrefix -RepoRoot $RepoRoot -CondaEnvName $CondaEnvName
  if (!$prefix) {
    return ""
  }

  $library = Join-Path $prefix "Library"
  if (Test-Path -LiteralPath $library) {
    return $library
  }

  return ""
}

function Add-EtcapRuntimePath {
  param(
    [Parameter(Mandatory = $true)]
    [string]$CondaPrefix
  )

  $libraryBin = Join-Path $CondaPrefix "Library\bin"
  $qtToolBin = Join-Path $CondaPrefix "Library\lib\qt6\bin"
  $pathParts = @($libraryBin, $qtToolBin) | Where-Object { Test-Path -LiteralPath $_ }
  if ($pathParts.Count -gt 0) {
    $env:Path = "$($pathParts -join ';');$env:Path"
  }

  $qtPlugins = Join-Path $CondaPrefix "Library\plugins"
  if (!(Test-Path -LiteralPath (Join-Path $qtPlugins "platforms"))) {
    $qtPlugins = Join-Path $CondaPrefix "Library\lib\qt6\plugins"
  }
  if (Test-Path -LiteralPath $qtPlugins) {
    $env:QT_PLUGIN_PATH = $qtPlugins
  }

  $qmlImports = Join-Path $CondaPrefix "Library\lib\qt6\qml"
  if (Test-Path -LiteralPath $qmlImports) {
    $env:QML2_IMPORT_PATH = $qmlImports
  }
}
