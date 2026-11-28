#Requires -RunAsAdministrator
param([string]$Source=(Join-Path $PSScriptRoot 'app'))
$ErrorActionPreference = 'Stop'
if (![Environment]::Is64BitOperatingSystem) { throw 'Windows x64 is required' }
$cli = Join-Path $env:ProgramFiles 'USBip/usbip.exe'
if (!(Test-Path $cli)) { throw 'Install the pinned signed usbip-win2 release using install-driver.ps1 first' }
$version = & $cli --version
if ($LASTEXITCODE -ne 0 -or $version -notmatch '0\.9\.8\.1') { throw 'usbip-win2 0.9.8.1 is required' }
$target = Join-Path $env:ProgramFiles 'UsbBridge'
if (Get-Service UsbBridge -ErrorAction SilentlyContinue) { Stop-Service UsbBridge -Force; (Get-Service UsbBridge).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(45)) }
New-Item $target -ItemType Directory -Force | Out-Null
Copy-Item (Join-Path $Source '*') $target -Recurse -Force
# Program Files protects binaries; credentials are DPAPI encrypted and ACL restricted.
$exe = Join-Path $target 'UsbBridge.exe'
if (!(Get-Service UsbBridge -ErrorAction SilentlyContinue)) { New-Service -Name UsbBridge -BinaryPathName "`"$exe`" --service" -DisplayName 'ESP32 USB Bridge' -StartupType Automatic | Out-Null }
& sc.exe config UsbBridge start= auto | Out-Null
& sc.exe failure UsbBridge reset= 86400 actions= restart/10000/restart/30000/restart/60000 | Out-Null
& sc.exe failureflag UsbBridge 1 | Out-Null
New-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Run' -Name UsbBridge -Value "`"$exe`"" -PropertyType String -Force | Out-Null
Start-Service UsbBridge
Start-Process $exe
Write-Host 'Installed. Use Add device in the tray menu, then choose the ESP32 and briefly press BOOT when prompted. Tray exit leaves the service running.'
