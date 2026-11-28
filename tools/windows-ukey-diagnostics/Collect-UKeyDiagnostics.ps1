#requires -Version 5.1
[CmdletBinding()]
param(
    [ValidateSet('Bridge', 'Direct', 'Unspecified')]
    [string]$ConnectionMode = 'Unspecified'
)

# Read-only Windows device queries. The only writes are these two local reports.
$ErrorActionPreference = 'Stop'
$issues = New-Object 'System.Collections.Generic.List[object]'
$devices = New-Object 'System.Collections.Generic.List[object]'
$targetPattern = '(?i)VID_096E&PID_A010(?:[&\\]|$)'
$propertyKeys = @(
    'DEVPKEY_Device_Parent', 'DEVPKEY_Device_Children',
    'DEVPKEY_Device_IsPresent', 'DEVPKEY_Device_HardwareIds',
    'DEVPKEY_Device_CompatibleIds', 'DEVPKEY_Device_Service',
    'DEVPKEY_Device_ClassGuid', 'DEVPKEY_Device_ProblemCode',
    'DEVPKEY_Device_ProblemStatus', 'DEVPKEY_Device_DriverVersion',
    'DEVPKEY_Device_DriverDate', 'DEVPKEY_Device_DriverProvider',
    'DEVPKEY_Device_DriverInfPath'
)

function Read-Field($Object, [string]$Name) {
    if ($null -ne $Object) {
        $property = $Object.PSObject.Properties[$Name]
        if ($null -ne $property) { return $property.Value }
    }
    return $null
}
function Convert-ReportValue($Value) {
    if ($Value -is [datetime]) { return $Value.ToString('o') }
    if ($Value -is [guid]) { return $Value.ToString() }
    if ($Value -is [array]) { return ,@($Value | ForEach-Object { Convert-ReportValue $_ }) }
    return $Value
}
function Quote-WqlLiteral([string]$Value) {
    return "'" + $Value.Replace('\', '\\').Replace("'", "\'") + "'"
}
function Add-Issue([string]$Operation, [string]$InstanceId, $Failure) {
    # Do not serialize whole ErrorRecord/CIM objects: they can contain machine
    # names, user paths, or unrelated provider metadata.
    $type = 'Unavailable'
    $id = [string]$Failure
    if ($Failure -is [System.Management.Automation.ErrorRecord]) {
        $type = $Failure.Exception.GetType().FullName
        $id = $Failure.FullyQualifiedErrorId
    }
    $issues.Add([ordered]@{ Operation = $Operation; InstanceId = $InstanceId; ErrorType = $type; ErrorId = $id })
}

if ([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess) {
    throw 'Please double-click Run-Diagnostics.cmd to use 64-bit Windows PowerShell.'
}
$collectedAt = [DateTimeOffset]::Now
$suffix = '{0}-{1}' -f $collectedAt.ToString('yyyyMMdd-HHmmss-fff'), [guid]::NewGuid().ToString('N').Substring(0, 8)
$basePath = Join-Path $PSScriptRoot ('ukey-{0}-{1}' -f $ConnectionMode, $suffix)
$hasCim = $null -ne (Get-Command Get-CimInstance -ErrorAction SilentlyContinue)
$hasPnp = $null -ne (Get-Command Get-PnpDevice -ErrorAction SilentlyContinue)
$hasProperties = $null -ne (Get-Command Get-PnpDeviceProperty -ErrorAction SilentlyContinue)
if (-not $hasCim) { Add-Issue 'Get-CimInstance' '' 'CommandNotAvailable' }
if (-not $hasPnp) { Add-Issue 'Get-PnpDevice' '' 'CommandNotAvailable' }
if (-not $hasProperties) { Add-Issue 'Get-PnpDeviceProperty' '' 'CommandNotAvailable' }

Write-Host ('Collecting VID 096E / PID A010 device status ({0})...' -f $ConnectionMode)
$queue = New-Object 'System.Collections.Generic.Queue[object]'
$cimCache = @{}
$seen = @{}
if ($hasCim) {
    try {
        # Provider-side filtering avoids collecting a full machine inventory.
        # Regex below also excludes WQL LIKE's underscore wildcard near-matches.
        $roots = @(Get-CimInstance -ClassName Win32_PnPEntity -Filter "PNPDeviceID LIKE '%VID_096E&PID_A010%'" -ErrorAction Stop)
        foreach ($root in $roots) {
            $instanceId = [string](Read-Field $root 'PNPDeviceID')
            if ($instanceId -notmatch $targetPattern) { continue }
            $cimCache[$instanceId] = $root
            $queue.Enqueue([pscustomobject]@{ InstanceId = $instanceId; DiscoveredFrom = ''; Depth = 0 })
        }
    } catch { Add-Issue 'FindMatchingPnPEntities' '' $_ }
}

# Follow children only. Parent IDs are recorded as relationships, but parent
# hubs/controllers and their other devices are never enumerated.
while ($queue.Count -gt 0 -and $devices.Count -lt 64) {
    $entry = $queue.Dequeue()
    $instanceId = [string]$entry.InstanceId
    if ($seen.ContainsKey($instanceId)) { continue }
    $seen[$instanceId] = $true
    $entity = $cimCache[$instanceId]
    if ($null -eq $entity -and $hasCim) {
        try {
            $entity = @(Get-CimInstance -ClassName Win32_PnPEntity -Filter ('DeviceID = ' + (Quote-WqlLiteral $instanceId)) -ErrorAction Stop) | Select-Object -First 1
        } catch { Add-Issue 'ReadPnPEntity' $instanceId $_ }
    }
    $pnp = $null
    if ($hasPnp) {
        try { $pnp = Get-PnpDevice -InstanceId $instanceId -ErrorAction Stop | Select-Object -First 1 }
        catch { Add-Issue 'ReadPnpDevice' $instanceId $_ }
    }
    $properties = [ordered]@{}
    $unavailableProperties = @()
    if ($hasProperties) {
        try {
            $values = @(Get-PnpDeviceProperty -InstanceId $instanceId -KeyName $propertyKeys -ErrorAction SilentlyContinue -ErrorVariable unavailableProperties)
            foreach ($value in $values) {
                if ($propertyKeys -contains $value.KeyName) { $properties[$value.KeyName] = Convert-ReportValue $value.Data }
            }
        } catch { Add-Issue 'ReadPnpProperties' $instanceId $_ }
    }
    $children = @($properties['DEVPKEY_Device_Children'] | Where-Object { -not [string]::IsNullOrWhiteSpace([string]$_) })
    if ($entry.Depth -lt 8) {
        foreach ($child in $children) {
            if (-not $seen.ContainsKey([string]$child)) {
                $queue.Enqueue([pscustomobject]@{ InstanceId = [string]$child; DiscoveredFrom = $instanceId; Depth = $entry.Depth + 1 })
            }
        }
    } elseif ($children.Count -gt 0) { Add-Issue 'TraverseChildren' $instanceId 'DepthLimitReached' }

    $drivers = @()
    if ($hasCim) {
        try {
            $signedDrivers = @(Get-CimInstance -ClassName Win32_PnPSignedDriver -Filter ('DeviceID = ' + (Quote-WqlLiteral $instanceId)) -ErrorAction Stop)
            $drivers = @($signedDrivers | ForEach-Object {
                [ordered]@{
                    DeviceName = Read-Field $_ 'DeviceName'
                    DriverVersion = Read-Field $_ 'DriverVersion'
                    DriverProvider = Read-Field $_ 'DriverProviderName'
                    DriverDate = Convert-ReportValue (Read-Field $_ 'DriverDate')
                    InfName = Read-Field $_ 'InfName'
                    IsSigned = Read-Field $_ 'IsSigned'
                }
            })
        } catch { Add-Issue 'ReadSignedDriver' $instanceId $_ }
    }
    $devices.Add([ordered]@{
        InstanceId = $instanceId
        DiscoveredFrom = $entry.DiscoveredFrom
        ParentInstanceId = $properties['DEVPKEY_Device_Parent']
        ChildInstanceIds = $children
        Name = Read-Field $entity 'Name'
        PnpFriendlyName = Read-Field $pnp 'FriendlyName'
        PnpClass = Read-Field $entity 'PNPClass'
        GetPnpDeviceClass = Read-Field $pnp 'Class'
        Present = Read-Field $entity 'Present'
        CimStatus = Read-Field $entity 'Status'
        GetPnpDeviceStatus = Read-Field $pnp 'Status'
        GetPnpDeviceProblem = Convert-ReportValue (Read-Field $pnp 'Problem')
        ConfigManagerErrorCode = Read-Field $entity 'ConfigManagerErrorCode'
        Service = Read-Field $entity 'Service'
        HardwareIds = @(Read-Field $entity 'HardwareID')
        CompatibleIds = @(Read-Field $entity 'CompatibleID')
        Properties = $properties
        UnavailableOptionalPropertyCount = @($unavailableProperties).Count
        Drivers = $drivers
    })
}
if ($queue.Count -gt 0) { Add-Issue 'TraverseChildren' '' 'DeviceLimitReached' }
$status = 'Complete'
if ($issues.Count -gt 0) { $status = 'Partial' }
elseif ($devices.Count -eq 0) { $status = 'NoMatchingDevices' }
$report = [ordered]@{
    SchemaVersion = 1
    CollectedAt = $collectedAt.ToString('o')
    ConnectionMode = $ConnectionMode
    Target = 'VID_096E&PID_A010 and their child devices'
    CollectionStatus = $status
    PowerShellVersion = $PSVersionTable.PSVersion.ToString()
    Is64BitProcess = [Environment]::Is64BitProcess
    DeviceCount = $devices.Count
    Devices = @($devices.ToArray())
    Issues = @($issues.ToArray())
}
$text = New-Object 'System.Collections.Generic.List[string]'
$text.Add('U-key device diagnostics (read-only)')
$text.Add(('Collected: {0} | Connection: {1} | Status: {2}' -f $report.CollectedAt, $ConnectionMode, $status))
$text.Add(('Target: VID_096E&PID_A010 | Devices: {0} | 64-bit process: {1}' -f $devices.Count, $report.Is64BitProcess))
foreach ($device in $devices) {
    $text.Add('')
    $text.Add(('Instance: {0}' -f $device.InstanceId))
    $text.Add(('Name: {0} | PnP name: {1}' -f $device.Name, $device.PnpFriendlyName))
    $text.Add(('Class: {0} | Present: {1} | CIM: {2} | PnP: {3}' -f $device.PnpClass, $device.Present, $device.CimStatus, $device.GetPnpDeviceStatus))
    $text.Add(('ConfigManagerErrorCode: {0} | PnP problem: {1} | Service: {2}' -f $device.ConfigManagerErrorCode, $device.GetPnpDeviceProblem, $device.Service))
    $text.Add(('Parent: {0}' -f $device.ParentInstanceId))
    $text.Add(('Children: {0}' -f ($device.ChildInstanceIds -join '; ')))
    $text.Add(('Hardware IDs: {0}' -f ($device.HardwareIds -join '; ')))
    foreach ($driver in $device.Drivers) {
        $text.Add(('Driver: {0} | Provider: {1} | INF: {2} | Date: {3} | Signed: {4}' -f $driver.DriverVersion, $driver.DriverProvider, $driver.InfName, $driver.DriverDate, $driver.IsSigned))
    }
    $text.Add(('Optional unavailable properties: {0}; full selected properties are in JSON.' -f $device.UnavailableOptionalPropertyCount))
}
if ($devices.Count -eq 0) { $text.Add('No matching devices were returned. Keep the token connected and inspect Issues below if present.') }
if ($issues.Count -gt 0) {
    $text.Add(''); $text.Add('Unavailable queries / partial collection:')
    foreach ($issue in $issues) { $text.Add(('{0} | {1} | {2} | {3}' -f $issue.Operation, $issue.InstanceId, $issue.ErrorType, $issue.ErrorId)) }
}
$utf8 = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText($basePath + '.json', ($report | ConvertTo-Json -Depth 10), $utf8)
[IO.File]::WriteAllText($basePath + '.txt', ($text -join [Environment]::NewLine), $utf8)
Write-Host ('Done: {0} matching/child devices. Collection status: {1}' -f $devices.Count, $status)
Write-Host ($basePath + '.json')
Write-Host ($basePath + '.txt')
Write-Host 'Keep both files. Run again in the other connection mode for comparison.'
