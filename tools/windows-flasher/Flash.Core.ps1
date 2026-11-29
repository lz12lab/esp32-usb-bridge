#requires -Version 5.1
# Helpers do not enumerate or open serial ports when this file is loaded.
Set-StrictMode -Version 2.0

function ConvertTo-FlashPort {
    param([AllowEmptyString()][string]$Port)
    $normalized = $Port.Trim().ToUpperInvariant()
    if ($normalized -notmatch '^COM[1-9][0-9]{0,3}$') {
        throw '串口格式无效。请输入 COM3 这样的端口名称（COM1 至 COM9999）。'
    }
    return $normalized
}

function Test-FlashPackage {
    param([Parameter(Mandatory = $true)][string]$PackageRoot)
    $root = [IO.Path]::GetFullPath($PackageRoot).TrimEnd([char[]]@('/', '\'))
    $manifestPath = Join-Path $root 'manifest.json'
    if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
        throw '缺少 manifest.json。请先完整解压 ZIP，再运行 Flash.cmd。'
    }
    # Reject symlinks/junctions before walking or hashing their contents.
    $rootItem = Get-Item -LiteralPath $root -Force
    if ($rootItem.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw '包路径不能是链接或重解析点。请解压到普通文件夹。'
    }
    $pending = New-Object 'System.Collections.Generic.Queue[string]'
    $pending.Enqueue($root)
    $files = New-Object 'System.Collections.Generic.List[string]'
    while ($pending.Count -gt 0) {
        foreach ($item in Get-ChildItem -LiteralPath $pending.Dequeue() -Force) {
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "包路径不能包含链接或重解析点: $($item.Name)"
            }
            if ($item.PSIsContainer) { $pending.Enqueue($item.FullName) }
            else { $files.Add($item.FullName) }
        }
    }
    try { $manifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json }
    catch { throw "无法读取 manifest.json: $($_.Exception.Message)" }
    $requiredSettings = @{ schema = '1'; chip = 'esp32s3'; flash_size = '16MB'; flash_mode = 'dio'; flash_freq = '80m' }
    foreach ($key in $requiredSettings.Keys) {
        $property = $manifest.PSObject.Properties[$key]
        if ($null -eq $property -or [string]$property.Value -cne $requiredSettings[$key]) {
            throw "manifest 参数不受支持: $key"
        }
    }
    $firmwarePaths = @('firmware/bootloader.bin', 'firmware/partition-table.bin', 'firmware/usb_bridge.bin')
    $offsets = @('0x0', '0x8000', '0x20000')
    $firmwareProperty = $manifest.PSObject.Properties['firmware']
    if ($null -eq $firmwareProperty -or @($firmwareProperty.Value).Count -ne 3) {
        throw 'manifest 固件布局不受支持。'
    }
    for ($i = 0; $i -lt 3; $i++) {
        $entry = $firmwareProperty.Value[$i]
        if ($null -eq $entry.PSObject.Properties['path'] -or $entry.path -cne $firmwarePaths[$i] -or
            $null -eq $entry.PSObject.Properties['offset'] -or $entry.offset -cne $offsets[$i]) {
            throw 'manifest 固件路径或偏移不受支持。'
        }
    }
    $hashProperty = $manifest.PSObject.Properties['sha256']
    if ($null -eq $hashProperty -or $null -eq $hashProperty.Value -or $hashProperty.Value -isnot [pscustomobject]) {
        throw 'manifest 缺少 SHA256 文件列表。'
    }
    $verified = @{}
    foreach ($entry in $hashProperty.Value.PSObject.Properties) {
        $relative = [string]$entry.Name
        # Manifest paths are portable forward-slash paths, never drive/UNC/ADS paths.
        if ([string]::IsNullOrWhiteSpace($relative) -or $relative -match '[\\<>:"|?*\x00-\x1f]' -or
            $relative.StartsWith('/') -or $relative -eq 'manifest.json') {
            throw "manifest 路径无效 (path): $relative"
        }
        foreach ($segment in $relative.Split('/')) {
            if ([string]::IsNullOrEmpty($segment) -or $segment -eq '.' -or $segment -eq '..' -or $segment -match '[. ]$') {
                throw "manifest 路径无效 (path): $relative"
            }
        }
        $fullPath = [IO.Path]::GetFullPath((Join-Path $root $relative))
        if (-not $fullPath.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
            throw "manifest 路径越界 (path): $relative"
        }
        if ($verified.ContainsKey($relative) -or [string]$entry.Value -notmatch '^[0-9a-fA-F]{64}$') {
            throw "manifest SHA256 无效或重复: $relative"
        }
        if (-not (Test-Path -LiteralPath $fullPath -PathType Leaf)) { throw "缺少文件: $relative" }
        if ((Get-FileHash -LiteralPath $fullPath -Algorithm SHA256).Hash -ine [string]$entry.Value) {
            throw "SHA256 校验失败: $relative。请重新下载并完整解压。"
        }
        $verified[$relative] = $fullPath
    }
    foreach ($required in (@('Flash.cmd', 'Flash.ps1', 'Flash.Core.ps1', 'tools/esptool/esptool.exe') + $firmwarePaths)) {
        if (-not $verified.ContainsKey($required)) { throw "manifest 缺少 SHA256: $required" }
    }
    foreach ($file in $files) {
        $relative = $file.Substring($root.Length + 1).Replace('\', '/')
        if ($relative -cne 'manifest.json' -and -not $verified.ContainsKey($relative)) {
            throw "文件不在 manifest SHA256 列表中: $relative。请将 ZIP 解压到新的空文件夹。"
        }
    }
    return @{ Root = $root; Executable = $verified['tools/esptool/esptool.exe']; Files = $verified }
}

function Invoke-FlashTool {
    param([Parameter(Mandatory = $true)][string]$Executable, [string[]]$Arguments)
    $lines = New-Object 'System.Collections.Generic.List[string]'
    # Windows PowerShell wraps native stderr in ErrorRecord objects. Preserve the
    # native exit code instead of treating every stderr line as a terminating error.
    $ErrorActionPreference = 'Continue'
    # Native commands update the global automatic variable; a local variable
    # would hide that update. A launch failure must not inherit a prior zero.
    $global:LASTEXITCODE = $null
    try {
        & $Executable @Arguments 2>&1 | ForEach-Object {
            $line = [string]$_
            $lines.Add($line)
            Write-Host $line
        }
    } catch {
        throw "无法启动包内 esptool.exe: $($_.Exception.Message)"
    }
    $code = $global:LASTEXITCODE
    if ($null -eq $code) { throw '无法启动包内 esptool.exe。请确认使用 Windows 10/11 64 位。' }
    return @{ ExitCode = $code; Output = ($lines -join "`n") }
}

function Invoke-BridgeFlash {
    param([Parameter(Mandatory = $true)][string]$PackageRoot, [AllowEmptyString()][string]$Port)
    $selectedPort = ConvertTo-FlashPort $Port
    $package = Test-FlashPackage $PackageRoot
    $common = @('--chip', 'esp32s3', '--port', $selectedPort, '--baud', '115200')
    Write-Host "`n正在识别 ESP32-S3 与 Flash 容量（$selectedPort）..."
    $probe = Invoke-FlashTool -Executable $package.Executable -Arguments ($common + @('--after', 'no-reset', 'flash-id'))
    if ($probe.ExitCode -ne 0) { throw "芯片/Flash 检查失败，esptool 退出码 $($probe.ExitCode)。尚未写入固件。" }
    $plainOutput = $probe.Output -replace '\x1b\[[0-9;]*m', ''
    if ($plainOutput -notmatch '(?im)^\s*Detected flash size:\s*16\s*MB\s*$') {
        throw '未确认 Flash 容量为 16MB，已停止。此固件仅适用于 ESP32-S3 N16R8；尚未写入固件。'
    }
    Write-Host "`n检查通过，开始烧录。请勿拔出 USB 或关闭窗口。"
    $writeArgs = $common + @('--after', 'hard-reset', 'write-flash', '--flash-mode', 'dio', '--flash-size', '16MB', '--flash-freq', '80m',
        '0x0', $package.Files['firmware/bootloader.bin'], '0x8000', $package.Files['firmware/partition-table.bin'],
        '0x20000', $package.Files['firmware/usb_bridge.bin'])
    $write = Invoke-FlashTool -Executable $package.Executable -Arguments $writeArgs
    if ($write.ExitCode -ne 0) { throw "烧录失败，esptool 退出码 $($write.ExitCode)。请排查后重新烧录；不要将本次操作视为成功。" }
}
