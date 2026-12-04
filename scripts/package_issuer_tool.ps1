param(
  [string]$OutputDir = "",
  [string]$CondaPrefix = "D:\xdclab-env\env"
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BinDir = Join-Path $RepoRoot "build\bin"
if (!$OutputDir) {
  $OutputDir = Join-Path (Split-Path -Parent $RepoRoot) "甲方内部专用-授权签发工具"
}
$AppDir = Join-Path $OutputDir "bin"
$IssuerExe = Join-Path $BinDir "license_issuer_gui.exe"

if (!(Test-Path $IssuerExe)) {
  throw "build\bin\license_issuer_gui.exe not found. Please build Release first."
}

Write-Host "=== Packaging Internal License Issuer GUI -> $OutputDir ==="
if (Test-Path $OutputDir) { Remove-Item $OutputDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $AppDir, "$AppDir\plugins\platforms", "$AppDir\plugins\styles" | Out-Null

Copy-Item $IssuerExe (Join-Path $AppDir "license_issuer_gui.exe") -Force
Copy-Item "$CondaPrefix\Library\lib\qt6\plugins\platforms\qwindows.dll" "$AppDir\plugins\platforms\" -Force
Copy-Item "$CondaPrefix\Library\lib\qt6\plugins\styles\*.dll" "$AppDir\plugins\styles\" -Force -ErrorAction SilentlyContinue

@"
[Paths]
Plugins = plugins
"@ | Set-Content -Path (Join-Path $AppDir "qt.conf") -Encoding ASCII

$pyExe = Join-Path $CondaPrefix "python.exe"
$peScript = @'
import shutil, struct, sys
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
    dd_off = opt_off + (112 if magic == 0x20B else 96)
    imp_rva, _ = struct.unpack_from('<II', data, dd_off + 8)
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
print(f"Issuer PE closure copied {copied} DLLs.")
'@
$pePy = Join-Path $env:TEMP "etcap_issuer_pe_closure.py"
Set-Content -Path $pePy -Value $peScript -Encoding UTF8
& $pyExe $pePy $AppDir "$CondaPrefix\Library\bin" "$CondaPrefix\Library\lib\qt6\bin" "$CondaPrefix"
Remove-Item $pePy -Force -ErrorAction SilentlyContinue
if ($LASTEXITCODE -ne 0) { throw "PE closure failed for issuer tool" }

$batLines = @(
  '@echo off',
  'setlocal',
  'set "ROOT=%~dp0"',
  'if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"',
  'set "BIN_DIR=%ROOT%\bin"',
  'set "PATH=%BIN_DIR%;%PATH%"',
  'start "" /D "%BIN_DIR%" "%BIN_DIR%\license_issuer_gui.exe"',
  'endlocal'
)
[System.IO.File]::WriteAllText((Join-Path $OutputDir "打开授权签发工具.bat"), (($batLines -join "`r`n") + "`r`n"), [System.Text.Encoding]::ASCII)

$noteLines = @(
  'XDCLAB Pro V1 特供版 · 甲方内部专用《授权签发工具》说明',
  '==========================================================',
  '【重要】本文件夹内置 RSA-2048 签发私钥，仅限甲方内部管理员保管，切勿发送给最终客户！',
  '',
  '使用方式：',
  '1. 发给客户的安装包（XDCLAB-ProV1-Special-Setup-*.exe）永久复用，无需每次重打包。',
  '2. 每次发放给客户或续期时：',
  '   - 管理员双击【打开授权签发工具.bat】；',
  '   - 填写客户名称、选择有效时长（默认 7 天，也支持 14/30/90 天或 1 分钟测试，可选填入客户“本机设备码”实现一机一码）；',
  '   - 点击【生成授权码】→ 点击【复制授权码】发给客户（或导出 license.json）；',
  '   - 客户打开采集软件，在弹窗中粘贴授权码点【立即激活】即可生效。'
)
[System.IO.File]::WriteAllText((Join-Path $OutputDir "管理员使用说明.txt"), (($noteLines -join "`r`n") + "`r`n"), (New-Object System.Text.UTF8Encoding($false)))

$sizeMb = [math]::Round(((Get-ChildItem $OutputDir -Recurse -File | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host "=== Issuer tool ready: $OutputDir (${sizeMb} MB) ==="
