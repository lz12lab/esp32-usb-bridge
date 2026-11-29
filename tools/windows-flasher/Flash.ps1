#requires -Version 5.1
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
try {
    [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false)
    Write-Host 'ESP32 USB Bridge 离线固件烧录' -ForegroundColor Cyan
    Write-Host '适用：Windows 10/11 64 位，ESP32-S3 N16R8（16MB Flash / 8MB PSRAM）。'
    Write-Host '请完整解压 ZIP，并使用数据线连接板卡的下载/串口 USB 口。'
    Write-Host '请先关闭 USBBridge 连接、串口监视器及其他占用串口的软件。'
    Write-Host '将写入引导程序、分区表和应用；不执行整片擦除。'
    Write-Host '相同分区布局通常保留 NVS 配置；首次刷入或旧分区布局不同不能保证保留。'
    if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT -or -not [Environment]::Is64BitOperatingSystem) {
        throw '此离线包需要 Windows 10/11 64 位。'
    }
    . (Join-Path $PSScriptRoot 'Flash.Core.ps1')
    Write-Host "`n正在检查离线包 SHA256..."
    $null = Test-FlashPackage -PackageRoot $PSScriptRoot
    Write-Host '包完整性检查通过。'
    $ports = @([IO.Ports.SerialPort]::GetPortNames() | Sort-Object -Unique)
    $descriptions = @{}
    try {
        foreach ($device in Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%(COM%)'" -ErrorAction Stop) {
            if ($device.Name -match '\((COM[1-9][0-9]{0,3})\)') { $descriptions[$matches[1]] = $device.Name }
        }
    } catch { Write-Host '无法读取设备名称，仍可按 COM 端口选择。' }
    Write-Host "`n可用串口："
    for ($i = 0; $i -lt $ports.Count; $i++) {
        $detail = if ($descriptions.ContainsKey($ports[$i])) { $descriptions[$ports[$i]] } else { $ports[$i] }
        Write-Host ("  {0}. {1}" -f ($i + 1), $detail)
    }
    if ($ports.Count -eq 0) { Write-Host '  未发现串口。可查看设备管理器后手动输入 COM 号，或退出后重试。' }
    Write-Host '输入列表编号或完整 COM 号即开始识别和烧录；输入 Q 或直接回车取消。'
    $port = $null
    while ($null -eq $port) {
        $choice = (Read-Host '选择串口').Trim()
        if ([string]::IsNullOrEmpty($choice) -or $choice -ieq 'Q') { Write-Host '已取消，未烧录。'; exit 0 }
        $index = 0
        if ([int]::TryParse($choice, [ref]$index) -and $index -ge 1 -and $index -le $ports.Count) {
            $port = ConvertTo-FlashPort $ports[$index - 1]
        } else {
            try { $port = ConvertTo-FlashPort $choice }
            catch { Write-Host $_.Exception.Message -ForegroundColor Yellow }
        }
    }
    Invoke-BridgeFlash -PackageRoot $PSScriptRoot -Port $port
    Write-Host "`n烧录成功：esptool 已完成写入并校验数据。" -ForegroundColor Green
    Write-Host '板卡将自动重启；如未启动，请松开 BOOT 后按一下 RST/EN。'
    Write-Host '首次配置请按包内 README 的说明连接设备热点并完成配网。'
    exit 0
} catch {
    Write-Host "`n未完成烧录：$($_.Exception.Message)" -ForegroundColor Red
    Write-Host '排查方法：'
    Write-Host '  1. 关闭 USBBridge 连接和串口监视器，确认所选 COM 属于这块板卡。'
    Write-Host '  2. 按住 BOOT，按一下 RST/EN，再松开 BOOT；等待端口出现后重新运行。'
    Write-Host '  3. 若 COM 号变化，请重新选择；检查数据线、USB 口与设备管理器。'
    Write-Host '  4. USB 转串口板卡需安装芯片厂商的正确驱动，本工具不安装驱动或提权。'
    Write-Host '  5. 包校验失败时，请重新下载并解压到新的空文件夹。'
    exit 1
}
