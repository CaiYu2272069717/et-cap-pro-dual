$ErrorActionPreference = "Stop"

$expected = @(
  @{
    Label = "Scene new batch"
    HardwareIds = @("USB\VID_0EDC&PID_2B10")
    DeprecatedHardwareIds = @("USB\VID_0EDC&PID_2B10&MI_00")
  },
  @{
    Label = "Scene old batch"
    HardwareIds = @("USB\VID_10BB&PID_2B08")
    DeprecatedHardwareIds = @("USB\VID_10BB&PID_2B08&MI_00")
  },
  @{
    Label = "Lite eye"
    HardwareIds = @("USB\VID_0C45&PID_6366")
    DeprecatedHardwareIds = @("USB\VID_0C45&PID_6366&MI_00")
  },
  @{
    Label = "Legacy eye"
    HardwareIds = @("USB\VID_0BDE&PID_8076")
    DeprecatedHardwareIds = @("USB\VID_0BDE&PID_8076&MI_00")
  }
)

function Get-DeviceBlocks {
  param([string]$Text)
  return [regex]::Split($Text, "(?:\r?\n){2,}") | Where-Object { $_.Trim().Length -gt 0 }
}

function Get-BlockValue {
  param(
    [string]$Block,
    [string]$Name
  )
  $match = [regex]::Match($Block, "$([regex]::Escape($Name)):\s+([^\r\n]+)")
  if ($match.Success) {
    return $match.Groups[1].Value.Trim()
  }
  return ""
}

function Find-BlockByInstancePrefix {
  param(
    [string[]]$Prefixes,
    [string[]]$Blocks
  )
  foreach ($block in $Blocks) {
    $instanceId = Get-BlockValue -Block $block -Name "Instance ID"
    foreach ($prefix in $Prefixes) {
      if ($instanceId.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
        return $block
      }
    }
  }
  return $null
}

$connected = pnputil /enum-devices /connected /drivers | Out-String
$blocks = @(Get-DeviceBlocks -Text $connected)

foreach ($device in $expected) {
  $block = Find-BlockByInstancePrefix -Prefixes $device.HardwareIds -Blocks $blocks
  if (!$block) {
    Write-Host "$($device.Label): not currently connected as $($device.HardwareIds -join ' or ')"
  } else {
    $instanceId = Get-BlockValue -Block $block -Name "Instance ID"
    $driverName = Get-BlockValue -Block $block -Name "Driver Name"
    $driverVersion = Get-BlockValue -Block $block -Name "Driver Version"
    if ($block -match "Provider Name:\s+libusbK|Class Name:\s+libusbk devices") {
      Write-Host "$($device.Label): Composite Parent libusbK driver active ($instanceId, $driverName, $driverVersion)"
    } else {
      Write-Host "$($device.Label): connected but Composite Parent libusbK driver is not active ($instanceId, $driverName, $driverVersion)"
    }
  }

  if ($device.DeprecatedHardwareIds) {
    $deprecatedBlock = Find-BlockByInstancePrefix -Prefixes $device.DeprecatedHardwareIds -Blocks $blocks
    if ($deprecatedBlock) {
      $deprecatedInstanceId = Get-BlockValue -Block $deprecatedBlock -Name "Instance ID"
      $deprecatedDriver = Get-BlockValue -Block $deprecatedBlock -Name "Driver Name"
      Write-Host "$($device.Label): deprecated interface-level binding is present and should not be used ($deprecatedInstanceId, $deprecatedDriver)"
    }
  }
}

Write-Host ""
Write-Host "Connected USB VID/PID snapshot:"
$usbRows = @()
foreach ($block in $blocks) {
  $instanceId = Get-BlockValue -Block $block -Name "Instance ID"
  if ($instanceId -notmatch '^USB\\VID_') {
    continue
  }
  $className = Get-BlockValue -Block $block -Name "Class Name"
  $description = Get-BlockValue -Block $block -Name "Device Description"
  $status = Get-BlockValue -Block $block -Name "Status"
  $driver = Get-BlockValue -Block $block -Name "Driver Name"
  $driverVersion = Get-BlockValue -Block $block -Name "Driver Version"
  $usbRows += [pscustomobject]@{
    InstanceId = $instanceId
    ClassName = $className
    Description = $description
    Status = $status
    Driver = $driver
    DriverVersion = $driverVersion
  }
}

if (!$usbRows) {
  Write-Host "  No connected USB VID/PID devices were reported by pnputil."
} else {
  foreach ($row in ($usbRows | Sort-Object InstanceId)) {
    Write-Host ("  {0} | {1} | {2} | {3} | {4} | {5}" -f $row.InstanceId, $row.ClassName, $row.Description, $row.Status, $row.Driver, $row.DriverVersion)
  }
}

Write-Host ""
Write-Host "If a scene camera is plugged in, its VID/PID should appear in the snapshot above."
