#Requires -Version 7.4
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Test', 'Build')][string]$Phase,
    [Parameter(Mandatory)][string]$DependencyPrefix,
    [Parameter(Mandatory)][string]$BuildDir
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$prefix = (Resolve-Path -LiteralPath $DependencyPrefix).Path
$library = Join-Path $prefix 'Library'
$bin = Join-Path $library 'bin'
$cmake = Join-Path $bin 'cmake.exe'
$ctest = Join-Path $bin 'ctest.exe'
$ninja = Join-Path $bin 'ninja.exe'
$qtBin = Join-Path $library 'lib/qt6/bin'
$env:PATH = "$bin;$qtBin;$prefix;$env:PATH"
$env:QT_PLUGIN_PATH = Join-Path $library 'lib/qt6/plugins'
$env:QML2_IMPORT_PATH = Join-Path $library 'lib/qt6/qml'
$env:QT_QPA_PLATFORM = 'offscreen'
$env:QT_QUICK_BACKEND = 'software'
$env:VSLANG = '1033'

if ($Phase -eq 'Test') {
    & (Join-Path $prefix 'python.exe') (Join-Path $repo 'scripts/analyze_session_quality.py') --run-unit-tests
    & pwsh -NoProfile -NonInteractive -File (Join-Path $repo 'scripts/setup_gpu_inference.ps1') -KeepPackageCache
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsPath = & $vswhere -latest -version '[17.0,18.0)' -products '*' `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vsPath) { throw 'Visual Studio 2022 x64 C++ toolchain was not found.' }
Import-Module (Join-Path $vsPath 'Common7/Tools/Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $vsPath -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'

if ($Phase -eq 'Test') {
    & $cmake -S $repo -B $BuildDir -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON `
        -DETCAP_ENABLE_DIRECTML=ON "-DCMAKE_PREFIX_PATH=$($library.Replace('\', '/'))" `
        "-DCMAKE_MAKE_PROGRAM=$($ninja.Replace('\', '/'))"

    $targets = @(
        'calibration_targets_tests', 'calibration_models_tests', 'recording_analysis_writer_tests',
        'scene_gaze_export_tests', 'xdc_container_tests', 'recording_packager_tests',
        'recording_playback_data_tests'
    )
    # Runs against the selection policy with synthetic devices, not USB hardware.
    $testNames = $targets + 'hardware_kit_selection_tests'
    $pattern = '^(' + ($testNames -join '|') + ')$'
    & $cmake --build $BuildDir --config Release --parallel 4 --target @targets et_qt_overlay_tests

    $registered = (& $ctest --test-dir $BuildDir --show-only=json-v1 -R $pattern | Out-String | ConvertFrom-Json).tests.name
    $missing = @($testNames | Where-Object { $_ -notin $registered })
    if ($missing.Count) { throw "CI regression tests not registered: $($missing -join ', ')" }
    & $ctest --test-dir $BuildDir --build-config Release -R $pattern --no-tests=error --output-on-failure
} else {
    & $cmake --build $BuildDir --config Release --parallel 4 --target et_cap_qt camera_driver_restore
    foreach ($name in @('et_cap_qt.exe', 'camera_driver_restore.exe')) {
        $binary = Join-Path $BuildDir "bin/$name"
        if (!(Test-Path -LiteralPath $binary -PathType Leaf)) { throw "Expected build output is missing: $binary" }
        Write-Host "Verified build output: $name"
    }
}
