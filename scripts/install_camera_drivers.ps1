param(
  [ValidateSet("USB\VID_0EDC&PID_2B10", "USB\VID_10BB&PID_2B08", "USB\VID_0C45&PID_6366", "USB\VID_0BDE&PID_8076")]
  [string]$HardwareId,
  [string]$ExpectedInstanceId,
  [string]$PackageRoot,
  [string]$TrustedPayloadBase64,
  [switch]$Quiet,
  [switch]$NoSelfElevate,
  [switch]$ListOnly
)

$ErrorActionPreference = "Stop"
$PSModuleAutoLoadingPreference = "None"

$SystemPowerShellModules = [IO.Path]::Combine(
  [Environment]::SystemDirectory,
  "WindowsPowerShell",
  "v1.0",
  "Modules"
)
$RequiredModulePaths = @(
  [IO.Path]::Combine($PSHOME, "Modules", "Microsoft.PowerShell.Management", "Microsoft.PowerShell.Management.psd1"),
  [IO.Path]::Combine($PSHOME, "Modules", "Microsoft.PowerShell.Utility", "Microsoft.PowerShell.Utility.psd1"),
  [IO.Path]::Combine($PSHOME, "Modules", "Microsoft.PowerShell.Security", "Microsoft.PowerShell.Security.psd1"),
  [IO.Path]::Combine($SystemPowerShellModules, "PnpDevice", "PnpDevice.psd1"),
  [IO.Path]::Combine($SystemPowerShellModules, "PKI", "PKI.psd1")
)
foreach ($modulePath in $RequiredModulePaths) {
  Import-Module -Name $modulePath -Force -ErrorAction Stop
}

$DriverPackages = @(
  @{
    Label = "Scene camera 0EDC:2B10"
    Directory = "scene_0edc_2b10"
    Inf = "usb_camera_(composite_parent).inf"
    Catalog = "USB_Camera_(Composite_Parent).cat"
    Certificate = "USB_Camera_(Composite_Parent).cer"
    CertificateThumbprint = "0907468c0b819e4d03e4e3178a1be716c3ce10eb"
    HardwareId = "USB\VID_0EDC&PID_2B10"
    ExpectedDeviceName = "USB Camera"
    FileHashes = @{
      "usb_camera_(composite_parent).inf" = "cefa7889bc10a9ccec22b2a4094b7393cf5499b677dd9abc983fd4f54326fdc4"
      "USB_Camera_(Composite_Parent).cat" = "2b9ec3e8446e0b904850d4a9bd9513eb0845b1ad56668e10ac2800b4eb7817b3"
      "USB_Camera_(Composite_Parent).cer" = "4ff45ef86df6fc8a6086c6a73fbd9ac92c8a908887d429a25fd1bad76e05cbd4"
      "amd64\libusb0.dll" = "4f18b5d2c28aa66b648c8683c6d09b52b92cbbee85984bbefad5f38a64bc2a14"
      "amd64\libusb0_x86.dll" = "5e84d13636fbce7869cddc8b20c7d83fa0063e98c319e8e5ab751edc9ee1da76"
      "amd64\libusbK.dll" = "592cd24bae321f1cb6cbe2f6e1bc5c05e279328e1c86814eb64ea1e89fdea188"
      "amd64\libusbK.sys" = "1df66ff22e2eaec27180756d90926ca5b07e8bcf6b0e4e3c56471e63a3a05fa6"
      "amd64\libusbK_x86.dll" = "22803c719494f193d22519bfaff9484fecdcf1fadd6f082efd024fcee0b97ba4"
    }
  },
  @{
    Label = "Scene camera 10BB:2B08"
    Directory = "scene_10bb_2b08"
    Inf = "usb_hdr_camera_(composite_parent).inf"
    Catalog = "USB_HDR_Camera_(Composite_Parent).cat"
    Certificate = "USB_HDR_Camera_(Composite_Parent).cer"
    CertificateThumbprint = "cf01ce20357ff8be47113103f9d55f134a1b41a1"
    HardwareId = "USB\VID_10BB&PID_2B08"
    ExpectedDeviceName = "USB HDR Camera"
    FileHashes = @{
      "usb_hdr_camera_(composite_parent).inf" = "7f07e27a7e538f8be8d5a6c6473cd353e10971cf6802033f7baf658d5a7149d9"
      "USB_HDR_Camera_(Composite_Parent).cat" = "2635841e53ac75ed1548e4366af396055035e476cade62a92eaa930356834b9e"
      "USB_HDR_Camera_(Composite_Parent).cer" = "0a0bb33c7f1864ef4e050b77c77e7b06619401f9b4c9e88bcc9d7676feb4416a"
      "amd64\libusb0.dll" = "ae3b2f271ffcbc856e01c0f9678f869bd89d692895258b783379fb1f8a5c7af0"
      "amd64\libusb0_x86.dll" = "d3d4da84d99809fb0fa37c00704ac820d72b6ea5ed6279d9adfb27e8de1e785d"
      "amd64\libusbK.dll" = "0690cd87d0069edac3a867e0b51f379afa77159eda3b45cd02740fc6afb546d8"
      "amd64\libusbK.sys" = "1df66ff22e2eaec27180756d90926ca5b07e8bcf6b0e4e3c56471e63a3a05fa6"
      "amd64\libusbK_x86.dll" = "e908fb5501d74f810948cacbe476658479f19f4d2aff14f9044f18981be9c6fc"
    }
  },
  @{
    Label = "Lite eye camera 0C45:6366"
    Directory = "eye_0c45_6366"
    Inf = "usb_2.0_camera_(composite_parent).inf"
    Catalog = "USB_2.0_Camera_(Composite_Parent).cat"
    Certificate = "USB_2.0_Camera_(Composite_Parent).cer"
    CertificateThumbprint = "576d655d275c0c4a2a81e67a29fecafd0fa16b41"
    HardwareId = "USB\VID_0C45&PID_6366"
    ExpectedDeviceName = "USB 2.0 Camera"
    FileHashes = @{
      "usb_2.0_camera_(composite_parent).inf" = "e1050c8c3c421ebca95416abb58f06d597cdfd226d8997179921584dee9832bd"
      "USB_2.0_Camera_(Composite_Parent).cat" = "06c5dce588120eca8cb64794ee282bea94a0f4f15647b73238e55320483dd12c"
      "USB_2.0_Camera_(Composite_Parent).cer" = "d3dae9a0baa4a61eabd367025a8fafa0149ecde67aff14ff803a1ce83f4d75a9"
      "amd64\libusb0.dll" = "ae3b2f271ffcbc856e01c0f9678f869bd89d692895258b783379fb1f8a5c7af0"
      "amd64\libusb0_x86.dll" = "d3d4da84d99809fb0fa37c00704ac820d72b6ea5ed6279d9adfb27e8de1e785d"
      "amd64\libusbK.dll" = "0690cd87d0069edac3a867e0b51f379afa77159eda3b45cd02740fc6afb546d8"
      "amd64\libusbK.sys" = "1df66ff22e2eaec27180756d90926ca5b07e8bcf6b0e4e3c56471e63a3a05fa6"
      "amd64\libusbK_x86.dll" = "e908fb5501d74f810948cacbe476658479f19f4d2aff14f9044f18981be9c6fc"
    }
  },
  @{
    Label = "Eye camera 0BDE:8076"
    Directory = "eye_0bde_8076"
    Inf = "usb_camera_(composite_parent).inf"
    Catalog = "USB_Camera_(Composite_Parent).cat"
    Certificate = "USB_Camera_(Composite_Parent).cer"
    CertificateThumbprint = "2b674030bee77978128739d55f8dc20b195633d2"
    HardwareId = "USB\VID_0BDE&PID_8076"
    ExpectedDeviceName = "USB Camera"
    FileHashes = @{
      "usb_camera_(composite_parent).inf" = "62285b4698e1ad76e6107a0da80b9a89778be25e0d4771869d947005270f9270"
      "USB_Camera_(Composite_Parent).cat" = "959c03ddc45f8a6c2a0ae0faeb4224935de26ad849dfa3c070512b1852b091d3"
      "USB_Camera_(Composite_Parent).cer" = "c99b19e4e60dd33edaf34cce0b9bbeb4ef73cb5e72a005b1b805ba70f885f70b"
      "amd64\libusb0.dll" = "ae3b2f271ffcbc856e01c0f9678f869bd89d692895258b783379fb1f8a5c7af0"
      "amd64\libusb0_x86.dll" = "d3d4da84d99809fb0fa37c00704ac820d72b6ea5ed6279d9adfb27e8de1e785d"
      "amd64\libusbK.dll" = "0690cd87d0069edac3a867e0b51f379afa77159eda3b45cd02740fc6afb546d8"
      "amd64\libusbK.sys" = "1df66ff22e2eaec27180756d90926ca5b07e8bcf6b0e4e3c56471e63a3a05fa6"
      "amd64\libusbK_x86.dll" = "e908fb5501d74f810948cacbe476658479f19f4d2aff14f9044f18981be9c6fc"
    }
  }
)

function Test-Administrator {
  $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
  $principal = [Security.Principal.WindowsPrincipal]::new($identity)
  return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Find-PackageRoot {
  param([string]$RequestedRoot)

  $candidates = @()
  if ($RequestedRoot) {
    $candidates += $RequestedRoot
    $candidates += Join-Path $RequestedRoot ".."
  } elseif ($PSCommandPath) {
    $scriptDir = Split-Path -Parent $PSCommandPath
    $candidates += $scriptDir
    $candidates += Join-Path $scriptDir ".."
  }

  foreach ($candidate in $candidates) {
    $resolved = Resolve-Path -LiteralPath $candidate -ErrorAction SilentlyContinue
    if ($resolved -and (Test-Path (Join-Path $resolved.Path "drivers"))) {
      return $resolved.Path
    }
  }

  throw "Could not find the trusted drivers directory."
}

function Invoke-PnPUtil {
  param([string[]]$Arguments)

  $pnpUtilPath = [IO.Path]::Combine([Environment]::SystemDirectory, "pnputil.exe")
  & $pnpUtilPath @Arguments
  if ($LASTEXITCODE -ne 0) {
    throw "pnputil $($Arguments -join ' ') failed with exit code $LASTEXITCODE"
  }
}

function Assert-SelectedHardwareIdentity {
  param(
    [pscustomobject]$Package,
    [string]$SelectedInstanceId
  )

  $matchingDevices = @(
    Get-PnpDevice -PresentOnly -ErrorAction Stop | Where-Object {
      $_.InstanceId.StartsWith($Package.HardwareId + "\", [StringComparison]::OrdinalIgnoreCase) -and
      $_.InstanceId -notmatch '(?i)&MI_[0-9A-F]{2}'
    }
  )
  if ($matchingDevices.Count -ne 1) {
    throw "$($Package.Label) requires exactly one present Composite Parent device; found $($matchingDevices.Count)."
  }

  $device = $matchingDevices[0]
  if ($SelectedInstanceId -and
      $device.InstanceId -ne $SelectedInstanceId) {
    throw "$($Package.Label) no longer matches the device selected before elevation."
  }

  $descriptionProperty = Get-PnpDeviceProperty `
    -InstanceId $device.InstanceId `
    -KeyName 'DEVPKEY_Device_BusReportedDeviceDesc' `
    -ErrorAction Stop
  $description = ([string]$descriptionProperty.Data).Trim()
  $expected = $Package.ExpectedDeviceName
  if ($description -ne $expected -and
      $description -ne ($expected + " (Composite Parent)")) {
    throw "$($Package.Label) has unexpected USB product identity '$description'."
  }
}

function ConvertTo-GzipBase64 {
  param([byte[]]$Bytes)

  $output = [IO.MemoryStream]::new()
  try {
    $gzip = [IO.Compression.GzipStream]::new(
      $output,
      [IO.Compression.CompressionMode]::Compress,
      $true
    )
    try {
      $gzip.Write($Bytes, 0, $Bytes.Length)
    } finally {
      $gzip.Dispose()
    }
    return [Convert]::ToBase64String($output.ToArray())
  } finally {
    $output.Dispose()
  }
}

function Start-TrustedElevatedInstaller {
  param(
    [string]$PayloadBase64,
    [string]$ResolvedPackageRoot,
    [string]$SelectedHardwareId,
    [string]$SelectedInstanceId,
    [switch]$QuietMode
  )

  $payloadBytes = [Convert]::FromBase64String($PayloadBase64)
  $env:XDCLAB_DRIVER_PAYLOAD_GZIP = ConvertTo-GzipBase64 -Bytes $payloadBytes
  $env:XDCLAB_DRIVER_PACKAGE_ROOT = [Convert]::ToBase64String(
    [Text.Encoding]::UTF8.GetBytes($ResolvedPackageRoot)
  )
  $env:XDCLAB_DRIVER_HARDWARE_ID = [Convert]::ToBase64String(
    [Text.Encoding]::UTF8.GetBytes($SelectedHardwareId)
  )
  $env:XDCLAB_DRIVER_INSTANCE_ID = [Convert]::ToBase64String(
    [Text.Encoding]::UTF8.GetBytes($SelectedInstanceId)
  )
  $env:XDCLAB_DRIVER_QUIET = if ($QuietMode) { "1" } else { "0" }

  $elevatedCommand = @'
$ErrorActionPreference = "Stop"
$PSModuleAutoLoadingPreference = "None"

$SystemPowerShellModules = [IO.Path]::Combine(
  [Environment]::SystemDirectory,
  "WindowsPowerShell",
  "v1.0",
  "Modules"
)
$RequiredModulePaths = @(
  [IO.Path]::Combine($PSHOME, "Modules", "Microsoft.PowerShell.Management", "Microsoft.PowerShell.Management.psd1"),
  [IO.Path]::Combine($PSHOME, "Modules", "Microsoft.PowerShell.Utility", "Microsoft.PowerShell.Utility.psd1"),
  [IO.Path]::Combine($PSHOME, "Modules", "Microsoft.PowerShell.Security", "Microsoft.PowerShell.Security.psd1"),
  [IO.Path]::Combine($SystemPowerShellModules, "PnpDevice", "PnpDevice.psd1"),
  [IO.Path]::Combine($SystemPowerShellModules, "PKI", "PKI.psd1")
)
foreach ($modulePath in $RequiredModulePaths) {
  Import-Module -Name $modulePath -Force -ErrorAction Stop
}
try {
  $compressed = [Convert]::FromBase64String($env:XDCLAB_DRIVER_PAYLOAD_GZIP)
  $input = [IO.MemoryStream]::new($compressed)
  $output = [IO.MemoryStream]::new()
  try {
    $gzip = [IO.Compression.GzipStream]::new($input, [IO.Compression.CompressionMode]::Decompress)
    try { $gzip.CopyTo($output) } finally { $gzip.Dispose() }
    $payloadBytes = $output.ToArray()
  } finally {
    $output.Dispose()
    $input.Dispose()
  }
  $decode = { param($name) [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($name)) }
  $source = [Text.Encoding]::UTF8.GetString($payloadBytes)
  & ([ScriptBlock]::Create($source)) `
    -PackageRoot (& $decode $env:XDCLAB_DRIVER_PACKAGE_ROOT) `
    -HardwareId (& $decode $env:XDCLAB_DRIVER_HARDWARE_ID) `
    -ExpectedInstanceId (& $decode $env:XDCLAB_DRIVER_INSTANCE_ID) `
    -Quiet:($env:XDCLAB_DRIVER_QUIET -eq "1") `
    -NoSelfElevate `
    -TrustedPayloadBase64 ([Convert]::ToBase64String($payloadBytes))
  exit 0
} catch {
  Write-Error $_
  exit 1
}
'@
  $encodedCommand = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($elevatedCommand))
  try {
    $startArguments = @{
      FilePath = [IO.Path]::Combine($PSHOME, "powershell.exe")
      ArgumentList = @("-NoProfile", "-WindowStyle", "Hidden", "-ExecutionPolicy", "Bypass", "-EncodedCommand", $encodedCommand)
      Verb = "RunAs"
      WindowStyle = "Hidden"
      Wait = $true
      PassThru = $true
    }
    return Start-Process @startArguments
  } finally {
    Remove-Item Env:XDCLAB_DRIVER_PAYLOAD_GZIP -ErrorAction SilentlyContinue
    Remove-Item Env:XDCLAB_DRIVER_PACKAGE_ROOT -ErrorAction SilentlyContinue
    Remove-Item Env:XDCLAB_DRIVER_HARDWARE_ID -ErrorAction SilentlyContinue
    Remove-Item Env:XDCLAB_DRIVER_INSTANCE_ID -ErrorAction SilentlyContinue
    Remove-Item Env:XDCLAB_DRIVER_QUIET -ErrorAction SilentlyContinue
  }
}

function Resolve-ContainedPath {
  param(
    [string]$Root,
    [string]$RelativePath
  )

  $rootPath = [IO.Path]::GetFullPath($Root).TrimEnd('\') + '\'
  $candidate = [IO.Path]::GetFullPath((Join-Path $Root $RelativePath))
  if (!$candidate.StartsWith($rootPath, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Driver package path escapes its trusted root: $RelativePath"
  }
  return $candidate
}

function Get-SecureStagingBase {
  return [IO.Path]::GetFullPath(
    [IO.Path]::Combine([Environment]::SystemDirectory, "..", "Temp")
  )
}

function Assert-NoReparsePoints {
  param([string]$Root)

  $items = @((Get-Item -LiteralPath $Root -Force)) +
    @(Get-ChildItem -LiteralPath $Root -Force -Recurse)
  foreach ($item in $items) {
    if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
      throw "Driver staging contains a forbidden reparse point: $($item.FullName)"
    }
  }
}

function New-SecureDriverStagingRoot {
  $stagingBase = Get-SecureStagingBase
  $baseItem = Get-Item -LiteralPath $stagingBase -Force
  if (($baseItem.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
    throw "The Windows staging base is unexpectedly a reparse point."
  }

  $security = [Security.AccessControl.DirectorySecurity]::new()
  $security.SetAccessRuleProtection($true, $false)
  $inheritance = [Security.AccessControl.InheritanceFlags]::ContainerInherit -bor
    [Security.AccessControl.InheritanceFlags]::ObjectInherit
  $propagation = [Security.AccessControl.PropagationFlags]::None
  $allow = [Security.AccessControl.AccessControlType]::Allow
  $systemSid = [Security.Principal.SecurityIdentifier]::new(
    [Security.Principal.WellKnownSidType]::LocalSystemSid,
    $null
  )
  $administratorsSid = [Security.Principal.SecurityIdentifier]::new(
    [Security.Principal.WellKnownSidType]::BuiltinAdministratorsSid,
    $null
  )
  $security.SetOwner($administratorsSid)
  foreach ($sid in @($systemSid, $administratorsSid)) {
    $rule = [Security.AccessControl.FileSystemAccessRule]::new(
      $sid,
      [Security.AccessControl.FileSystemRights]::FullControl,
      $inheritance,
      $propagation,
      $allow
    )
    [void]$security.AddAccessRule($rule)
  }

  $stagingPath = Join-Path $stagingBase (
    "XDCLAB-ETCAP-DriverStaging-" + [Guid]::NewGuid().ToString("N")
  )
  $directory = [IO.DirectoryInfo]::new($stagingPath)
  $directory.Create($security)
  $actualSecurity = $directory.GetAccessControl()
  if ($actualSecurity.GetOwner([Security.Principal.SecurityIdentifier]).Value -ne
      $administratorsSid.Value) {
    throw "Secure driver staging has an unexpected owner."
  }
  $allowedSids = @($systemSid.Value, $administratorsSid.Value)
  $actualRules = $actualSecurity.GetAccessRules(
    $true,
    $true,
    [Security.Principal.SecurityIdentifier]
  )
  foreach ($actualRule in $actualRules) {
    if ($actualRule.IsInherited -or
        $actualRule.AccessControlType -ne $allow -or
        $actualRule.IdentityReference.Value -notin $allowedSids) {
      throw "Secure driver staging ACL contains an unexpected access rule."
    }
  }
  Assert-NoReparsePoints -Root $directory.FullName
  return $directory.FullName
}

function Remove-SecureDriverStagingRoot {
  param([string]$StagingRoot)

  if (!$StagingRoot) {
    return
  }
  $stagingBase = (Get-SecureStagingBase).TrimEnd('\') + '\'
  $resolved = [IO.Path]::GetFullPath($StagingRoot)
  if (!$resolved.StartsWith($stagingBase, [StringComparison]::OrdinalIgnoreCase) -or
      ![IO.Path]::GetFileName($resolved).StartsWith(
        "XDCLAB-ETCAP-DriverStaging-",
        [StringComparison]::Ordinal)) {
    throw "Refusing to remove an unexpected driver staging path: $resolved"
  }
  if ([IO.Directory]::Exists($resolved)) {
    [IO.Directory]::Delete($resolved, $true)
  }
}

function Copy-DriverPackagesToSecureStaging {
  param(
    [object[]]$Packages,
    [string]$SourcePackageRoot
  )

  $stagingRoot = New-SecureDriverStagingRoot
  try {
    $stagedDrivers = [IO.Directory]::CreateDirectory(
      (Join-Path $stagingRoot "drivers")
    ).FullName
    $sourceDrivers = Join-Path $SourcePackageRoot "drivers"
    foreach ($package in $Packages) {
      $sourceDirectory = Resolve-ContainedPath `
        -Root $sourceDrivers `
        -RelativePath $package.Directory
      if (!(Test-Path -LiteralPath $sourceDirectory -PathType Container)) {
        throw "$($package.Label) source directory was not found."
      }
      Copy-Item -LiteralPath $sourceDirectory -Destination $stagedDrivers -Recurse
    }
    Assert-NoReparsePoints -Root $stagingRoot
    return $stagingRoot
  } catch {
    Remove-SecureDriverStagingRoot -StagingRoot $stagingRoot
    throw
  }
}

function Assert-DriverPackageIntegrity {
  param(
    [hashtable]$Package,
    [string]$PackageDirectory,
    [switch]$LockFiles
  )

  $expectedFiles = $Package.FileHashes
  $fileLocks = @()
  try {
    if ($LockFiles) {
      foreach ($relativePath in $expectedFiles.Keys) {
        $filePath = Resolve-ContainedPath -Root $PackageDirectory -RelativePath $relativePath
        $fileLocks += [IO.File]::Open(
          $filePath,
          [IO.FileMode]::Open,
          [IO.FileAccess]::Read,
          [IO.FileShare]::Read
        )
      }
    }

    $actualFiles = @(Get-ChildItem -LiteralPath $PackageDirectory -Recurse -File)
    if ($actualFiles.Count -ne $expectedFiles.Count) {
      throw "$($Package.Label) contains an unexpected or missing file."
    }

    foreach ($actualFile in $actualFiles) {
      $relativePath = $actualFile.FullName.Substring($PackageDirectory.Length).TrimStart('\')
      if (!$expectedFiles.ContainsKey($relativePath)) {
        throw "$($Package.Label) contains an unapproved file: $relativePath"
      }
    }

    foreach ($relativePath in $expectedFiles.Keys) {
      $filePath = Resolve-ContainedPath -Root $PackageDirectory -RelativePath $relativePath
      if (!(Test-Path -LiteralPath $filePath -PathType Leaf)) {
        throw "$($Package.Label) is missing required file: $relativePath"
      }
      $actualHash = (Get-FileHash -LiteralPath $filePath -Algorithm SHA256).Hash.ToLowerInvariant()
      if ($actualHash -ne $expectedFiles[$relativePath].ToLowerInvariant()) {
        throw "$($Package.Label) failed SHA-256 verification: $relativePath"
      }
    }

    $certificatePath = Resolve-ContainedPath -Root $PackageDirectory -RelativePath $Package.Certificate
    $certificate = [Security.Cryptography.X509Certificates.X509Certificate2]::new($certificatePath)
    try {
      if ($certificate.Thumbprint.ToLowerInvariant() -ne $Package.CertificateThumbprint.ToLowerInvariant()) {
        throw "$($Package.Label) certificate thumbprint does not match the reviewed package."
      }
    } finally {
      $certificate.Dispose()
    }

    $infPath = Resolve-ContainedPath -Root $PackageDirectory -RelativePath $Package.Inf
    $catalogPattern = '^\s*CatalogFile\s*=\s*(?<name>[^;\r\n]+?)\s*$'
    $catalogLines = @(Get-Content -LiteralPath $infPath | Where-Object { $_ -match $catalogPattern })
    if ($catalogLines.Count -ne 1) {
      throw "$($Package.Label) INF must declare exactly one CatalogFile."
    }
    $catalogLines[0] -match $catalogPattern | Out-Null
    if ($Matches.name.Trim() -ne $Package.Catalog) {
      throw "$($Package.Label) INF references an unexpected catalog: $($Matches.name.Trim())"
    }

    $catalogPath = Resolve-ContainedPath -Root $PackageDirectory -RelativePath $Package.Catalog
    $catalogSignature = Get-AuthenticodeSignature -LiteralPath $catalogPath
    if (!$catalogSignature.SignerCertificate -or
        $catalogSignature.SignerCertificate.Thumbprint.ToLowerInvariant() -ne
            $Package.CertificateThumbprint.ToLowerInvariant()) {
      throw "$($Package.Label) catalog signer does not match the reviewed certificate."
    }

    return [pscustomobject]@{
      InfPath = $infPath
      CertificatePath = $certificatePath
      FileLocks = $fileLocks
    }
  } catch {
    foreach ($fileLock in $fileLocks) {
      $fileLock.Dispose()
    }
    throw
  }
}

function Resolve-DriverPackages {
  param(
    [object[]]$Packages,
    [switch]$LockFiles
  )

  $resolvedPackageRoot = Find-PackageRoot -RequestedRoot $PackageRoot
  $driverRoot = Join-Path $resolvedPackageRoot "drivers"
  $resolvedPackages = @()
  foreach ($package in $Packages) {
    $packageDir = Resolve-ContainedPath -Root $driverRoot -RelativePath $package.Directory
    if (!(Test-Path -LiteralPath $packageDir -PathType Container)) {
      if (!$Quiet) {
        Write-Warning "Skipping $($package.Label): package directory was not found at $packageDir"
      }
      continue
    }
    $verified = Assert-DriverPackageIntegrity -Package $package -PackageDirectory $packageDir -LockFiles:$LockFiles
    $resolvedPackages += [pscustomobject]@{
      Label = $package.Label
      HardwareId = $package.HardwareId
      Directory = $packageDir
      InfPath = $verified.InfPath
      CertificatePath = $verified.CertificatePath
      FileLocks = $verified.FileLocks
      ExpectedDeviceName = $package.ExpectedDeviceName
    }
  }

  if (!$resolvedPackages) {
    throw "No supported camera driver packages were found under $driverRoot"
  }

  return $resolvedPackages
}

$selectedPackageDefinitions = @($DriverPackages)
if ($HardwareId) {
  $selectedPackageDefinitions = @(
    $DriverPackages | Where-Object { $_.HardwareId -eq $HardwareId }
  )
}

if (!$selectedPackageDefinitions) {
  throw "No bundled camera driver package matches hardware ID $HardwareId"
}

if ($ListOnly) {
  $selectedPackages = @(Resolve-DriverPackages -Packages $selectedPackageDefinitions)
  foreach ($package in $selectedPackages) {
    Write-Output "HardwareId: $($package.HardwareId)"
    Write-Output "InfPath: $($package.InfPath)"
  }
  exit 0
}

if (!$HardwareId) {
  throw "A single -HardwareId is required for installation so device identity can be revalidated after elevation."
}
if (!$ExpectedInstanceId) {
  throw "A single -ExpectedInstanceId is required for installation so the selected device cannot change across elevation."
}

if (!(Test-Administrator)) {
  if ($NoSelfElevate) {
    throw "Administrator permission is required to install camera drivers."
  }

  # Complete a non-privileged preflight, then elevate the exact script bytes
  # already executing instead of reopening the mutable portable-package path.
  $selectedPackages = @(Resolve-DriverPackages -Packages $selectedPackageDefinitions)
  $resolvedPackageRoot = Find-PackageRoot -RequestedRoot $PackageRoot
  if (!$TrustedPayloadBase64) {
    throw "Automatic elevation requires the app's verified in-memory installer payload. Run manual installs from an Administrator PowerShell window."
  }
  $process = Start-TrustedElevatedInstaller `
    -PayloadBase64 $TrustedPayloadBase64 `
    -ResolvedPackageRoot $resolvedPackageRoot `
    -SelectedHardwareId $HardwareId `
    -SelectedInstanceId $ExpectedInstanceId `
    -QuietMode:$Quiet
  exit $process.ExitCode
}

$sourcePackageRoot = Find-PackageRoot -RequestedRoot $PackageRoot
$stagingRoot = Copy-DriverPackagesToSecureStaging `
  -Packages $selectedPackageDefinitions `
  -SourcePackageRoot $sourcePackageRoot
$originalPackageRoot = $PackageRoot
$fileLocks = @()
try {
  $PackageRoot = $stagingRoot
  $selectedPackages = @(
    Resolve-DriverPackages -Packages $selectedPackageDefinitions -LockFiles
  )
  $fileLocks = @($selectedPackages | ForEach-Object { $_.FileLocks })
  foreach ($package in $selectedPackages) {
    Assert-SelectedHardwareIdentity -Package $package -SelectedInstanceId $ExpectedInstanceId
  }

  $driverRoot = Split-Path -Parent $selectedPackages[0].Directory
  if (!$Quiet) {
    Write-Host "Installing XDCLAB camera drivers from $driverRoot"
  }

  foreach ($package in $selectedPackages) {
    if (!$Quiet) {
      Write-Host "Trusting $($package.Label) certificate $($package.CertificatePath)"
    }
    Import-Certificate -FilePath $package.CertificatePath -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
    Import-Certificate -FilePath $package.CertificatePath -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null
  }

  foreach ($package in $selectedPackages) {
    if (!$Quiet) {
      Write-Host "Installing $($package.Label) for $($package.HardwareId)"
    }
    Invoke-PnPUtil -Arguments @("/add-driver", $package.InfPath, "/install")
  }

  Invoke-PnPUtil -Arguments @("/scan-devices")

  if (!$Quiet) {
    Write-Host "Camera driver installation finished."
    Write-Host "If a camera was already plugged in, unplug and replug it, then use the app's Refresh button."
  }
} finally {
  foreach ($fileLock in $fileLocks) {
    $fileLock.Dispose()
  }
  $PackageRoot = $originalPackageRoot
  Remove-SecureDriverStagingRoot -StagingRoot $stagingRoot
}
