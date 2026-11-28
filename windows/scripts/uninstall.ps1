#Requires -RunAsAdministrator
param([switch]$RemovePairing)
$ErrorActionPreference = 'Stop'
$service = Get-Service UsbBridge -ErrorAction SilentlyContinue
if ($service) { Stop-Service UsbBridge -Force; $service.WaitForStatus('Stopped',[TimeSpan]::FromSeconds(45)); & sc.exe delete UsbBridge | Out-Null }
Get-Process UsbBridge -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Run' -Name UsbBridge -ErrorAction SilentlyContinue
Remove-Item (Join-Path $env:ProgramFiles 'UsbBridge') -Recurse -Force -ErrorAction SilentlyContinue
if ($RemovePairing) { Remove-Item (Join-Path $env:ProgramData 'UsbBridge') -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host 'Bridge removed. usbip-win2 and original USB vendor drivers remain installed.'
