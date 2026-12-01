param(
  [string]$OutputDir = "",
  [string]$CondaPrefix = "D:\xdclab-env\env"
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BinDir = Join-Path $RepoRoot "build\bin"
if (!$OutputDir) {
  $OutputDir = Join-Path $RepoRoot "dist\ET-Cap-Portable"
}
$AppDir = Join-Path $OutputDir "app"

if (!(Test-Path (Join-Path $BinDir "et_cap_qt.exe"))) {
  throw "build\bin\et_cap_qt.exe not found. Please build Release first."
}
if (!(Test-Path (Join-Path $CondaPrefix "Library\bin\Qt6Core.dll"))) {
  throw "Qt6 runtime prefix not found: $CondaPrefix"
}

Write-Host "=== 1. Preparing portable directory: $OutputDir ==="
if (Test-Path $OutputDir) { Remove-Item $OutputDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $AppDir, "$AppDir\assets", "$AppDir\config", "$OutputDir\tools" | Out-Null

# Copy main executables and DirectML runtime
foreach ($f in @("et_cap_qt.exe", "onnx_gpu_smoke.exe", "dshow_native_smoke.exe",
                 "onnxruntime.dll", "onnxruntime_providers_shared.dll", "DirectML.dll",
                 "NotoSansCJKsc-Regular.otf", "JetBrainsMono-Regular.ttf")) {
  $src = Join-Path $BinDir $f
  if (Test-Path $src) { Copy-Item $src (Join-Path $AppDir $f) -Force }
}

# Copy models and configs
Copy-Item (Join-Path $BinDir "assets\*") "$AppDir\assets\" -Force
Copy-Item (Join-Path $BinDir "config\*") "$AppDir\config\" -Force
Copy-Item (Join-Path $RepoRoot "scripts\analyze_session_quality.py") "$OutputDir\tools\analyze_session_quality.py" -Force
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
  '智能眼动仪采集系统（Windows 独立版）使用说明',
  '====================================================',
  '适用系统：Windows 10 / 11 x64（免安装 Conda / Qt / OpenCV / WinUSB 驱动，安装后即用）',
  '',
  '一、快速开始',
  '1. 插上眼动仪 USB（保持 Windows 默认摄像头驱动即可，无需安装 WinUSB）。',
  '2. 双击桌面【XDCLAB Eye Tracking】快捷方式（或安装目录中的【启动采集软件.bat】）即可自动识别并连接已接入的眼动仪套件（支持 Pro V2 / Pro V1 / 3-USB Lite 自动匹配）。',
  '3. 如需切换多套件、开启 Lite 120fps 档位、开启免校准直录，或一键打开/自动弹出 HTML 质量报告，可在软件右侧第 4 个图标【相机设置】菜单中随时切换。',
  '4. 首次在全新电脑上运行，可先运行【环境自检.bat】检查模型、GPU 推理与在线摄像头。',
  '',
  '二、录像与标定输出说明',
  '默认保存目录：系统“视频\XDCLAB Eye Tracking\”（可在右侧【显示设置】中修改）。',
  '- 校准会话目录：<机型>-<yyMMdd-HHmmss>-<序号>-c',
  '- 录制会话目录：<机型>-<yyMMdd-HHmmss>-<序号>-r',
  '每次录制完成自动输出：',
  '- *.xdc                        ：一体化回放归档（可直接拖进“录像回放”页播放）',
  '- *.mjpeg & *_timestamps.csv   ：原始无损视频流 + 13 列逐帧时间戳',
  '- data.csv                     ：98 列逐帧场景 + 注视点 + 瞳孔/3D 眼球对齐数据',
  '- session_meta.json            ：硬件/套件/模型元数据',
  '- calibration_report.json/.png ：9 点标定拟合（RMS/MAX）与 LOOCV 交叉验证报告',
  '- quality_report.json          ：机器可读质量报告',
  '- quality_report.html          ：离线可视化数据质量体检报告（双击浏览器直接打开）'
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
  'echo   ET-Cap Portable Environment Self-Check',
  'echo ============================================================',
  'echo.',
  'echo [1/4] Checking ONNX LR-ASPP models and configs...',
  'for %%F in (assets\xdc_pro_lraspp.onnx assets\xdc_lite_lraspp.onnx config\eye_fisheye_calibration.yaml config\scene_camera_intrinsics.json) do (',
  '  if exist "%APP_DIR%\%%F" (echo   OK: %%F) else (echo   MISSING: %%F & set "FAIL=1")',
  ')',
  'echo.',
  'echo [2/4] Checking DirectML GPU inference (Pro LR-ASPP)...',
  'pushd "%APP_DIR%"',
  '"%APP_DIR%\onnx_gpu_smoke.exe" "assets\xdc_pro_lraspp.onnx" 10',
  'if errorlevel 1 (',
  '  echo   [WARN] DirectML GPU unavailable; testing CPU fallback...',
  '  set "ETCAP_ONNX_BACKEND=cpu"',
  '  "%APP_DIR%\onnx_gpu_smoke.exe" "assets\xdc_pro_lraspp.onnx" 5',
  ')',
  'echo.',
  'echo [3/4] Checking DirectML GPU inference (Lite LR-ASPP)...',
  'set "ETCAP_ONNX_BACKEND="',
  '"%APP_DIR%\onnx_gpu_smoke.exe" "assets\xdc_lite_lraspp.onnx" 10',
  'echo.',
  'echo [4/4] Checking connected UVC cameras (DirectShow)...',
  'powershell -NoProfile -Command "Get-PnpDevice -Class Camera -Status OK | Select-Object FriendlyName, InstanceId | Format-Table -AutoSize"',
  'popd',
  'echo.',
  'echo Self-check finished.',
  'pause',
  'endlocal'
)

$sizeMb = [math]::Round(((Get-ChildItem $OutputDir -Recurse -File | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host "=== Portable package ready: $OutputDir (${sizeMb} MB) ==="
