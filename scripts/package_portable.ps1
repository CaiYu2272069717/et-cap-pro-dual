param(
  [string]$OutputDir = "",
  [string]$CondaPrefix = "D:\xdclab-env\env"
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BinDir = Join-Path $RepoRoot "build\bin"
if (!$OutputDir) {
  $OutputDir = Join-Path $RepoRoot "dist\ET-Cap-ProV1-Special"
}
$AppDir = Join-Path $OutputDir "app"

if (!(Test-Path (Join-Path $BinDir "et_cap_qt.exe"))) {
  throw "build\bin\et_cap_qt.exe not found. Please build Release first."
}
$helper = Join-Path $BinDir "camera_driver_restore.exe"
if (!(Test-Path $helper)) { throw "Native camera recovery helper is missing. Rebuild Release first." }
$helperDigest = (Get-FileHash $helper -Algorithm SHA256).Hash.ToLowerInvariant()
$hashHeader = Join-Path $RepoRoot "build\generated\native_camera_recovery_hash.h"
if (!(Test-Path $hashHeader) -or !(Get-Content $hashHeader -Raw).Contains($helperDigest)) {
  throw "Recovery helper does not match the CMake-generated application pin. Rebuild Release first."
}
$appBytes = [IO.File]::ReadAllBytes((Join-Path $BinDir "et_cap_qt.exe"))
if (![Text.Encoding]::ASCII.GetString($appBytes).Contains($helperDigest)) {
  throw "Application does not contain the current recovery helper digest. Rebuild the app first."
}
if (!(Test-Path (Join-Path $CondaPrefix "Library\bin\Qt6Core.dll"))) {
  throw "Qt6 runtime prefix not found: $CondaPrefix"
}

Write-Host "=== 1. Preparing portable directory: $OutputDir ==="
if (Test-Path $OutputDir) { Remove-Item $OutputDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $AppDir, "$AppDir\assets", "$AppDir\config", "$OutputDir\tools" | Out-Null

# Copy app tools and DirectML runtime, never the issuer, a private key, or a customer license.
foreach ($f in @("et_cap_qt.exe", "camera_driver_restore.exe", "onnx_gpu_smoke.exe", "dshow_native_smoke.exe",
                 "onnxruntime.dll", "onnxruntime_providers_shared.dll", "DirectML.dll",
                 "NotoSansCJKsc-Regular.otf", "JetBrainsMono-Regular.ttf")) {
  $src = Join-Path $BinDir $f
  if (Test-Path $src) { Copy-Item $src (Join-Path $AppDir $f) -Force }
}

# Copy Pro V1 & 3-USB Lite models and configs
Copy-Item (Join-Path $BinDir "assets\xdc_pro_lraspp.onnx") "$AppDir\assets\xdc_pro_lraspp.onnx" -Force
if (Test-Path (Join-Path $BinDir "assets\xdc_lite_lraspp.onnx")) {
  Copy-Item (Join-Path $BinDir "assets\xdc_lite_lraspp.onnx") "$AppDir\assets\xdc_lite_lraspp.onnx" -Force
}
if (Test-Path (Join-Path $BinDir "assets\xdc_lite_eye_fisheye_calibration.yaml")) {
  Copy-Item (Join-Path $BinDir "assets\xdc_lite_eye_fisheye_calibration.yaml") "$AppDir\assets\xdc_lite_eye_fisheye_calibration.yaml" -Force
}
Copy-Item (Join-Path $BinDir "config\*") "$AppDir\config\" -Force
Copy-Item (Join-Path $RepoRoot "scripts\analyze_session_quality.py") "$OutputDir\tools\analyze_session_quality.py" -Force
if (Test-Path (Join-Path $RepoRoot "scripts\unpack_xdc.py")) {
  Copy-Item (Join-Path $RepoRoot "scripts\unpack_xdc.py") "$OutputDir\tools\unpack_xdc.py" -Force
}
foreach ($notice in @("THIRD_PARTY_NOTICES.md")) {
  $p = Join-Path $RepoRoot $notice
  if (Test-Path $p) { Copy-Item $p (Join-Path $OutputDir $notice) -Force }
}

Write-Host "=== 2. Running windeployqt6 (Widgets + Svg + Qml/Quick) ==="
$windeploy = Join-Path $CondaPrefix "Library\bin\windeployqt6.exe"
$qmlDir = Join-Path $RepoRoot "qml"
$env:PATH = "$CondaPrefix\Library\bin;$CondaPrefix\Library\lib\qt6\bin;$env:PATH"
& $windeploy --release --no-compiler-runtime --no-translations --no-opengl-sw --qmldir $qmlDir (Join-Path $AppDir "et_cap_qt.exe")
if ($LASTEXITCODE -ne 0) {
  Write-Warning "windeployqt6 returned $LASTEXITCODE; continuing with explicit plugin + PE closure."
}

# Ensure required Qt plugins & QML modules are present
$qtPluginsSrc = Join-Path $CondaPrefix "Library\lib\qt6\plugins"
foreach ($sub in @("platforms", "imageformats", "iconengines", "styles", "tls", "networkinformation")) {
  $srcSub = Join-Path $qtPluginsSrc $sub
  if (Test-Path $srcSub) {
    $dstSub = Join-Path $AppDir "plugins\$sub"
    New-Item -ItemType Directory -Force -Path $dstSub | Out-Null
    Copy-Item "$srcSub\*.dll" $dstSub -Force -ErrorAction SilentlyContinue
  }
}

$qtQmlSrc = Join-Path $CondaPrefix "Library\lib\qt6\qml"
foreach ($qmod in @("QtQuick", "QtQml", "Qt5Compat")) {
  $srcMod = Join-Path $qtQmlSrc $qmod
  if (Test-Path $srcMod) {
    Copy-Item $srcMod (Join-Path $AppDir "qml\$qmod") -Recurse -Force
  }
}

# Write clean qt.conf so Qt NEVER searches external system/conda paths
@"
[Paths]
Plugins = plugins
QmlImports = qml
"@ | Set-Content -Path (Join-Path $AppDir "qt.conf") -Encoding ASCII

Write-Host "=== 3. Resolving all transitive PE DLL dependencies from $CondaPrefix ==="
$pyExe = Join-Path $CondaPrefix "python.exe"
$peScript = @'
import os, shutil, struct, sys
from pathlib import Path

app_dir = Path(sys.argv[1])
search_dirs = [Path(p) for p in sys.argv[2:] if Path(p).is_dir()]

def read_pe_imports(path: Path):
    try:
        data = path.read_bytes()
    except OSError:
        return []
    if len(data) < 0x40 or data[:2] != b'MZ':
        return []
    pe_off = struct.unpack_from('<I', data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off:pe_off+4] != b'PE\x00\x00':
        return []
    num_sec = struct.unpack_from('<H', data, pe_off + 6)[0]
    opt_sz = struct.unpack_from('<H', data, pe_off + 20)[0]
    opt_off = pe_off + 24
    magic = struct.unpack_from('<H', data, opt_off)[0]
    if magic == 0x20B:  # PE32+
        dd_off = opt_off + 112
    elif magic == 0x10B:  # PE32
        dd_off = opt_off + 96
    else:
        return []
    imp_rva, imp_sz = struct.unpack_from('<II', data, dd_off + 8)
    if imp_rva == 0:
        return []
    sec_off = opt_off + opt_sz
    sections = []
    for i in range(num_sec):
        s = sec_off + i * 40
        vsz, va, rsz, rptr = struct.unpack_from('<IIII', data, s + 8)
        sections.append((va, max(vsz, rsz), rptr))
    def rva_to_off(rva):
        for va, span, rptr in sections:
            if va <= rva < va + span:
                return rptr + (rva - va)
        return None
    off = rva_to_off(imp_rva)
    if off is None:
        return []
    names = []
    while off + 20 <= len(data):
        ilt, ts, fwd, name_rva, iat = struct.unpack_from('<IIIII', data, off)
        off += 20
        if ilt == 0 and name_rva == 0:
            break
        noff = rva_to_off(name_rva)
        if noff is not None:
            end = data.find(b'\x00', noff)
            if end > noff:
                names.append(data[noff:end].decode('ascii', errors='ignore'))
    return names

available = {}
for sd in search_dirs:
    for p in sd.glob('*.dll'):
        k = p.name.lower()
        if k not in available:
            available[k] = p

queue = list(app_dir.rglob('*.exe')) + list(app_dir.rglob('*.dll'))
seen = {p.resolve() for p in queue}
copied = 0
while queue:
    cur = queue.pop()
    for dep in read_pe_imports(cur):
        kl = dep.lower()
        dst = app_dir / dep
        if dst.exists():
            continue
        if kl in available:
            shutil.copy2(available[kl], dst)
            copied += 1
            rp = dst.resolve()
            if rp not in seen:
                seen.add(rp)
                queue.append(dst)
print(f"PE closure copied {copied} dependent DLLs.")
'@
$pePy = Join-Path $env:TEMP "etcap_pe_closure.py"
Set-Content -Path $pePy -Value $peScript -Encoding UTF8
& $pyExe $pePy $AppDir "$CondaPrefix\Library\bin" "$CondaPrefix\Library\lib\qt6\bin" "$CondaPrefix"
Remove-Item $pePy -Force -ErrorAction SilentlyContinue
if ($LASTEXITCODE -ne 0) {
  throw "PE DLL dependency closure failed with exit code $LASTEXITCODE"
}

Write-Host "=== 4. Writing standalone zero-dependency BAT launchers & self-check ==="
$enc = [System.Text.Encoding]::ASCII
function Write-Bat($path, $lines) {
  [System.IO.File]::WriteAllText($path, (($lines -join "`r`n") + "`r`n"), $enc)
}

function Make-PortableLaunch($extraArgs) {
  $tail = if ($extraArgs) { "$extraArgs %*" } else { "%*" }
  return @(
    '@echo off',
    'setlocal',
    'set "ROOT=%~dp0"',
    'if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"',
    'set "APP_DIR=%ROOT%\app"',
    'set "PATH=%APP_DIR%;%PATH%"',
    "start `"`" /D `"%APP_DIR%`" `"%APP_DIR%\et_cap_qt.exe`" $tail",
    'endlocal'
  )
}

Write-Bat (Join-Path $OutputDir "启动采集软件.bat") (Make-PortableLaunch "")

$readmeLines = @(
  'XDCLAB Eye Tracking Pro 特供版（Windows 独立版）使用说明',
  '====================================================',
  '适用设备：Pro（0EDC:2B10 前视 1080p@30fps + 0BDE:8076 单右眼 240fps，兼容其他批次外接高清 MJPG 前视）及 3-USB Lite（10BB:2B08 前视 + 0C45:6366 近眼）',
  '适用系统：Windows 10 / 11 x64（免安装 Conda / Qt / OpenCV / WinUSB 驱动）',
  '',
  '一、授权激活与过期说明',
  '1. 首次打开软件将弹出激活窗口，请粘贴管理员签发的授权码（XDCLAB-KEY-...）或导入 license.json 完成激活。',
  '2. 点击界面右下角【i（软件信息）】按钮，可随时查看激活时间、过期时间及剩余天数。',
  '3. 授权到期后打开软件将弹出“软件授权已过期”窗口：点击【确认】可直接退出；如需续期，粘贴新的授权码即可解锁。',
  '',
  '二、快速开始',
  '1. 插上 Pro 或 3-USB Lite 眼动仪 USB，双击桌面【XDCLAB Eye Tracking Pro】即可自动检测并连接。',
  '2. 点击【校准】按钮：输入被试编号，多显示器环境下各屏幕左上角会显示编号标识，选好屏幕后进入 16 点（4×4 随机顺序）校准。',
  '3. 校准完成后直接点击右上角录制即可开始正式采集；停录后后台低优先级打包为单个 .xdc（内含数据与质量报告，命名如 Pro20261205172030001.xdc），自动清理临时文件，不阻塞下一次录制。',
  '4. 点击右侧【设置】图标可自定义注视点颜色及开关“免校准直录（原始模式）”；遇到相机或运行异常可在右下角【i（软件信息）】点击“反馈问题”一键打包诊断日志。',
  '5. 若旧版 libusbK/WinUSB/libusb0 驱动遮蔽相机，请在采集软件内使用“恢复原生相机驱动”，确认当前设备并授权；仅定向改绑兼容微软驱动，不删除共享驱动包。取消、失败或需重启不等于恢复成功，以重新检测到各路新画面为准。'
)
[System.IO.File]::WriteAllText((Join-Path $OutputDir "使用说明.txt"), (($readmeLines -join "`r`n") + "`r`n"), (New-Object System.Text.UTF8Encoding($false)))

Write-Bat (Join-Path $OutputDir "环境自检.bat") @(
  '@echo off',
  'setlocal',
  'set "ROOT=%~dp0"',
  'if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"',
  'set "APP_DIR=%ROOT%\app"',
  'set "PATH=%APP_DIR%;%PATH%"',
  'echo ============================================================',
  'echo   XDCLAB Pro Special Edition Self-Check',
  'echo ============================================================',
  'echo.',
  'echo [1/3] Checking Pro / Lite ONNX models and configs...',
  'for %%F in (assets\xdc_pro_lraspp.onnx assets\xdc_lite_lraspp.onnx config\scene_camera_intrinsics.json) do (',
  '  if exist "%APP_DIR%\%%F" (echo   OK: %%F) else (echo   MISSING: %%F & set "FAIL=1")',
  ')',
  'echo.',
  'echo [2/3] Checking DirectML GPU inference (Pro LR-ASPP)...',
  'pushd "%APP_DIR%"',
  '"%APP_DIR%\onnx_gpu_smoke.exe" "assets\xdc_pro_lraspp.onnx" 10',
  'if errorlevel 1 (',
  '  echo   [WARN] DirectML GPU unavailable; testing CPU fallback...',
  '  set "ETCAP_ONNX_BACKEND=cpu"',
  '  "%APP_DIR%\onnx_gpu_smoke.exe" "assets\xdc_pro_lraspp.onnx" 5 --allow-cpu',
  ')',
  'echo.',
  'echo [3/3] Checking connected UVC cameras...',
  'powershell -NoProfile -Command "Get-PnpDevice -Class Camera -Status OK | Select-Object FriendlyName, InstanceId | Format-Table -AutoSize"',
  'popd',
  'echo.',
  'echo Self-check finished.',
  'pause',
  'endlocal'
)

$sizeMb = [math]::Round(((Get-ChildItem $OutputDir -Recurse -File | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host "=== Portable package ready: $OutputDir (${sizeMb} MB) ==="
