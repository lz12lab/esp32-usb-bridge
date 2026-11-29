# Run with PowerShell 5.1+; no serial port is opened by these tests.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
$repo = Split-Path $PSScriptRoot -Parent
$core = Join-Path $repo 'tools/windows-flasher/Flash.Core.ps1'
if (-not (Test-Path -LiteralPath $core)) { throw 'FAIL: offline flashing safety implementation is missing' }
. $core

function Assert-True($Value, [string]$Message) {
    if (-not $Value) { throw "FAIL: $Message" }
}
function Assert-Throws([scriptblock]$Action, [string]$Pattern) {
    $message = $null
    try { & $Action | Out-Null } catch { $message = $_.Exception.Message }
    Assert-True ($null -ne $message) 'operation should have failed'
    Assert-True ($message -match $Pattern) "expected '$Pattern', got '$message'"
}

$testRoot = Join-Path ([IO.Path]::GetTempPath()) ('usbbridge-flasher-tests-' + [guid]::NewGuid().ToString('N'))
$script:passed = 0
$script:calls = @()
$realInvoke = ${function:Invoke-FlashTool}
function Invoke-FlashTool {
    param([string]$Executable, [string[]]$Arguments)
    $script:calls += ,$Arguments
    if ($Arguments -contains 'flash-id') { return $script:probeResult }
    if ($Arguments -contains 'write-flash') { return $script:writeResult }
    throw 'Unexpected esptool operation'
}
function New-Fixture {
    $root = Join-Path $testRoot ([guid]::NewGuid().ToString('N') + ' space 中文')
    [void](New-Item -ItemType Directory -Path (Join-Path $root 'firmware') -Force)
    [void](New-Item -ItemType Directory -Path (Join-Path $root 'tools/esptool/_internal') -Force)
    $files = @('Flash.cmd', 'Flash.ps1', 'Flash.Core.ps1', 'firmware/bootloader.bin',
        'firmware/partition-table.bin', 'firmware/usb_bridge.bin', 'tools/esptool/esptool.exe',
        'tools/esptool/_internal/runtime.dll', 'README.txt')
    $hashes = [ordered]@{}
    foreach ($file in $files) {
        $path = Join-Path $root $file
        [IO.File]::WriteAllText($path, "fixture $file", [Text.UTF8Encoding]::new($false))
        $hashes[$file] = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    $manifest = [ordered]@{
        schema = 1; chip = 'esp32s3'; flash_size = '16MB'; flash_mode = 'dio'; flash_freq = '80m'
        firmware = @(
            @{ path = 'firmware/bootloader.bin'; offset = '0x0' },
            @{ path = 'firmware/partition-table.bin'; offset = '0x8000' },
            @{ path = 'firmware/usb_bridge.bin'; offset = '0x20000' }
        )
        sha256 = $hashes
    }
    Write-Manifest $root $manifest
    return @{ Root = $root; Manifest = $manifest }
}
function Write-Manifest($Root, $Manifest) {
    [IO.File]::WriteAllText((Join-Path $Root 'manifest.json'), ($Manifest | ConvertTo-Json -Depth 8), [Text.UTF8Encoding]::new($false))
}
function Test-Case([string]$Name, [scriptblock]$Body) {
    $script:calls = @()
    $script:probeResult = @{ ExitCode = 0; Output = "esptool v5.1.0`nChip type: ESP32-S3 (QFN56)`nDetected flash size: 16MB`n" }
    $script:writeResult = @{ ExitCode = 0; Output = 'Hash of data verified.' }
    & $Body
    $script:passed++
    Write-Host "PASS $Name"
}
try {
    Test-Case 'native process failure is retained even when stderr is emitted' {
        $engine = (Get-Process -Id $PID).Path
        $result = & $realInvoke -Executable $engine -Arguments @('-NoProfile', '-Command', '[Console]::Error.WriteLine("simulated error"); exit 7')
        Assert-True ($result.ExitCode -eq 7) 'nonzero native exit code must not be lost'
        Assert-True ($result.Output -match 'simulated error') 'stderr must be available for troubleshooting'
    }
    Test-Case 'tool launch failure cannot reuse a prior successful exit code' {
        $global:LASTEXITCODE = 0
        Assert-Throws { & $realInvoke -Executable (Join-Path $testRoot 'missing-esptool.exe') -Arguments @('flash-id') 2>$null } 'esptool'
    }
    Test-Case 'nonterminating launch failure without a new exit code cannot report success' {
        # Model the shell emitting an error without starting a native process.
        # A script with no exit statement leaves the previous LASTEXITCODE intact.
        [void](New-Item -ItemType Directory -Path $testRoot -Force)
        $failedLaunch = Join-Path $testRoot 'failed-launch.ps1'
        [IO.File]::WriteAllText($failedLaunch, 'Write-Error -Message "Simulated process launch denied" -ErrorAction Continue', [Text.UTF8Encoding]::new($false))
        $global:LASTEXITCODE = 0
        Assert-Throws { & $realInvoke -Executable $failedLaunch -Arguments @('flash-id') } 'esptool'
    }
    Test-Case 'a real successful process replaces a stale failure code' {
        $global:LASTEXITCODE = 42
        $engine = (Get-Process -Id $PID).Path
        $result = & $realInvoke -Executable $engine -Arguments @('-NoProfile', '-Command', 'exit 0')
        Assert-True ($result.ExitCode -eq 0) 'native success must read the scope updated by PowerShell'
    }
    Test-Case 'valid package with Unicode and spaces writes only three fixed regions' {
        $fixture = New-Fixture
        Invoke-BridgeFlash -PackageRoot $fixture.Root -Port ' com12 '
        Assert-True ($script:calls.Count -eq 2) 'probe must precede write'
        Assert-True (($script:calls[0] -join ' ') -eq '--chip esp32s3 --port COM12 --baud 115200 --after no-reset flash-id') 'probe must target explicit S3 port'
        $expected = @('--chip', 'esp32s3', '--port', 'COM12', '--baud', '115200', '--after', 'hard-reset',
            'write-flash', '--flash-mode', 'dio', '--flash-size', '16MB', '--flash-freq', '80m',
            '0x0', (Join-Path $fixture.Root 'firmware/bootloader.bin'),
            '0x8000', (Join-Path $fixture.Root 'firmware/partition-table.bin'),
            '0x20000', (Join-Path $fixture.Root 'firmware/usb_bridge.bin'))
        Assert-True (($script:calls[1] | ConvertTo-Json -Compress) -eq ($expected | ConvertTo-Json -Compress)) 'write must preserve argument boundaries and NVS region'
    }
    Test-Case 'unsafe and missing port input never invokes the tool' {
        $fixture = New-Fixture
        foreach ($port in @('', 'COM0', 'COM01', 'COM12;calc', 'COM1 & whoami', '../COM1', 'COM1`n', '1', 'COM999999')) {
            Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port $port } 'COM'
        }
        Assert-True ($script:calls.Count -eq 0) 'bad port must not reach esptool'
    }
    Test-Case 'damaged firmware and tool runtime prevent any serial operation' {
        foreach ($name in @('firmware/usb_bridge.bin', 'tools/esptool/_internal/runtime.dll', 'Flash.Core.ps1')) {
            $fixture = New-Fixture
            [IO.File]::AppendAllText((Join-Path $fixture.Root $name), 'damaged')
            Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } 'SHA256'
        }
        Assert-True ($script:calls.Count -eq 0) 'integrity error must not reach esptool'
    }
    Test-Case 'missing runtime or checksum prevents all tool calls' {
        $fixture = New-Fixture
        Remove-Item -LiteralPath (Join-Path $fixture.Root 'tools/esptool/_internal/runtime.dll')
        Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } 'runtime.dll'
        $fixture = New-Fixture
        $fixture.Manifest.sha256.Remove('firmware/usb_bridge.bin')
        Write-Manifest $fixture.Root $fixture.Manifest
        Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } 'usb_bridge.bin'
        Assert-True ($script:calls.Count -eq 0) 'missing file must not reach esptool'
    }
    Test-Case 'unsafe manifest paths are rejected before opening a port' {
        foreach ($name in @('../outside.bin', '/absolute.bin', 'C:/outside.bin', 'tools/../outside.bin', 'tools\esptool\esptool.exe', 'file.bin:stream', 'tools/./file', 'tools/trailing.')) {
            $fixture = New-Fixture
            $fixture.Manifest.sha256[$name] = '0' * 64
            Write-Manifest $fixture.Root $fixture.Manifest
            Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } 'path|路径'
        }
        Assert-True ($script:calls.Count -eq 0) 'unsafe manifest must not reach esptool'
    }
    Test-Case 'unlisted tool files cannot bypass package integrity' {
        $fixture = New-Fixture
        [IO.File]::WriteAllText((Join-Path $fixture.Root 'tools/esptool/injected.dll'), 'not in manifest')
        Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } 'injected.dll'
        Assert-True ($script:calls.Count -eq 0) 'unverified runtime must not load'
    }
    Test-Case 'unsupported schema or changed flash layout is rejected' {
        foreach ($key in @('schema', 'chip', 'flash_size', 'flash_mode', 'flash_freq')) {
            $fixture = New-Fixture
            $fixture.Manifest[$key] = 'wrong'
            Write-Manifest $fixture.Root $fixture.Manifest
            Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } 'manifest'
        }
        $fixture = New-Fixture
        $fixture.Manifest.firmware[2].offset = '0x9000'
        Write-Manifest $fixture.Root $fixture.Manifest
        Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } 'manifest'
        Assert-True ($script:calls.Count -eq 0) 'unexpected layout must not reach esptool'
    }
    Test-Case 'chip mismatch and probe failure never write flash' {
        $fixture = New-Fixture
        $script:probeResult = @{ ExitCode = 2; Output = 'This chip is ESP32, not ESP32-S3. Wrong --chip argument?' }
        Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } '2'
        Assert-True ($script:calls.Count -eq 1) 'failed chip check must not write'
    }
    Test-Case 'wrong or unknown flash size never writes flash' {
        foreach ($output in @('Detected flash size: 8MB', 'Detected flash size: 32MB', 'unrecognized response')) {
            $fixture = New-Fixture
            $script:probeResult = @{ ExitCode = 0; Output = $output }
            Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } '16MB'
        }
        Assert-True ($script:calls.Count -eq 3) 'capacity failures must only issue probes'
    }
    Test-Case 'write failure propagates and cannot report success' {
        $fixture = New-Fixture
        $script:writeResult = @{ ExitCode = 5; Output = 'serial write failed' }
        Assert-Throws { Invoke-BridgeFlash -PackageRoot $fixture.Root -Port 'COM3' } '5'
        Assert-True ($script:calls.Count -eq 2) 'write failure must not retry or erase'
    }
    Write-Host "All $script:passed offline flasher tests passed. No serial port was opened."
} finally {
    if (Test-Path -LiteralPath $testRoot) { Remove-Item -LiteralPath $testRoot -Recurse -Force }
    ${function:Invoke-FlashTool} = $realInvoke
}
