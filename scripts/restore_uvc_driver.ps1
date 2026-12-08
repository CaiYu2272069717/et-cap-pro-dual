#Requires -Version 5.1
<#
.SYNOPSIS
  一键恢复 XDCLAB 眼动仪摄像头为 Windows 原生 UVC 驱动（移除旧版 libuvc 安装的 libusbK / WinUSB 驱动）。
.DESCRIPTION
  新版桌面端使用 Windows 原生 DirectShow 采集，不再需要 libusbK / WinUSB 驱动。
  若电脑此前安装过旧版 libuvc 驱动，Windows 会将眼镜摄像头绑定到 libusbK/WinUSB，导致新版软件无法识别设备。
  本脚本会自动请求管理员权限，仅卸载 XDCLAB 眼动仪 VID/PID 上绑定的旧版 libusbK/WinUSB/libusb0 驱动并重新扫描硬件。
#>

$ErrorActionPreference = "Continue"

# 自动请求管理员权限
$currentPrincipal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $currentPrincipal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  Write-Host "正在请求管理员权限以恢复 Windows 原生相机驱动..." -ForegroundColor Yellow
  Start-Process -FilePath "powershell.exe" -Verb RunAs -ArgumentList @(
    "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`""
  )
  exit 0
}

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host "  XDCLAB 眼动仪 · 一键恢复 Windows 原生 UVC 驱动" -ForegroundColor Cyan
Write-Host "============================================================" -ForegroundColor Cyan
Write-Host ""

$targetPatterns = @(
  "VID_0EDC&PID_2B10",
  "VID_10BB&PID_2B08",
  "VID_0C45&PID_6366",
  "VID_0BDE&PID_8076",
  "VID_0BDE&PID_B740",
  "VID_0BDE&PID_C0A1",
  "VID_0BDE&PID_C0A2"
)

$legacyServices = @("libusbk", "winusb", "libusb0")
$allDevices = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
  $id = $_.InstanceId
  if (-not $id) { return $false }
  foreach ($pat in $targetPatterns) {
    if ($id -like "*$pat*") { return $true }
  }
  return $false
}

$foundLegacy = @()
foreach ($dev in $allDevices) {
  $svc = ""
  try {
    $prop = Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName "DEVPKEY_Device_Service" -ErrorAction SilentlyContinue
    if ($prop -and $prop.Data) { $svc = $prop.Data.ToString().ToLowerInvariant() }
  } catch {}
  $cls = if ($dev.Class) { $dev.Class.ToLowerInvariant() } else { "" }
  $isLegacy = ($legacyServices -contains $svc) -or ($cls -like "*libusb*") -or ($cls -eq "usbdevice")
  if ($isLegacy) {
    $foundLegacy += [PSCustomObject]@{
      InstanceId   = $dev.InstanceId
      FriendlyName = $dev.FriendlyName
      Class        = $dev.Class
      Service      = $svc
    }
  }
}

# 同时检查系统驱动仓库中是否残留旧版 libusbK 眼镜驱动 INF（即使设备当前未插入也可清理）
$oemDriversToRemove = New-Object System.Collections.Generic.HashSet[string]
$enumDriversOut = (& pnputil.exe /enum-drivers 2>&1) -join "`n"
$blocks = $enumDriversOut -split "(\r?\n){2,}"
foreach ($block in $blocks) {
  if ($block -match "Published Name\s*:\s*(oem\d+\.inf)" -or $block -match "发布名称\s*:\s*(oem\d+\.inf)") {
    $oemInf = $Matches[1]
    if ($block -match "usb_hdr_camera_\(composite_parent\)\.inf|usb_camera_\(composite_parent\)\.inf|usb_2\.0_camera_\(composite_parent\)\.inf|libusbk") {
      if ($block -match "0EDC|10BB|0C45|0BDE|usb_hdr_camera|usb_camera_\(composite_parent\)|usb_2\.0_camera_\(composite_parent\)") {
        [void]$oemDriversToRemove.Add($oemInf)
      }
    }
  }
}

foreach ($item in $foundLegacy) {
  Write-Host ("发现旧版驱动占用: {0} | Class={1} | Service={2} | {3}" -f $item.FriendlyName, $item.Class, $item.Service, $item.InstanceId) -ForegroundColor Yellow
  $devInfo = (& pnputil.exe /enum-devices /instanceid $item.InstanceId 2>&1) -join "`n"
  if ($devInfo -match "(oem\d+\.inf)") {
    [void]$oemDriversToRemove.Add($Matches[1])
  }
}

if ($foundLegacy.Count -eq 0 -and $oemDriversToRemove.Count -eq 0) {
  Write-Host "未检测到被旧版 libusbK / WinUSB 驱动占用的 XDCLAB 眼动仪设备。" -ForegroundColor Green
  Write-Host "若仍无法连接，请确认眼镜 USB 已插紧，并在 Windows 相机隐私设置中允许桌面应用访问相机。" -ForegroundColor Gray
  Write-Host ""
  Read-Host "按回车键退出"
  exit 0
}

foreach ($inf in $oemDriversToRemove) {
  Write-Host ("正在卸载旧版第三方驱动包: {0} ..." -f $inf) -ForegroundColor Cyan
  & pnputil.exe /delete-driver $inf /uninstall /force
}

foreach ($item in $foundLegacy) {
  Write-Host ("正在移除旧设备节点以触发原生驱动重装: {0} ..." -f $item.InstanceId) -ForegroundColor Cyan
  & pnputil.exe /remove-device $item.InstanceId
}

Write-Host "正在重新扫描即插即用硬件..." -ForegroundColor Cyan
& pnputil.exe /scan-devices

Write-Host ""
Write-Host "============================================================" -ForegroundColor Green
Write-Host "  恢复完成！请拔下眼动仪全部 USB 线，等待 3 秒后重新插上，" -ForegroundColor Green
Write-Host "  然后重新打开 XDCLAB Eye Tracking 即可自动识别连接。" -ForegroundColor Green
Write-Host "============================================================" -ForegroundColor Green
Write-Host ""
Read-Host "按回车键退出"
