#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
$lockPath = Join-Path $PSScriptRoot 'driver-lock.json'
if (!(Test-Path $lockPath)) { $lockPath = Join-Path (Split-Path $PSScriptRoot) 'driver-lock.json' }
$lock = Get-Content $lockPath -Raw | ConvertFrom-Json
$installer = Join-Path $env:TEMP $lock.file
Invoke-WebRequest -Uri $lock.url -OutFile $installer
if ((Get-FileHash $installer -Algorithm SHA256).Hash.ToLower() -ne $lock.sha256) { Remove-Item $installer; throw 'Driver installer hash mismatch' }
# The pinned release is distributed as an installer; Windows verifies the installed
# driver catalog. Do not bypass Code Integrity, Secure Boot, or enable test signing.
$signature = Get-AuthenticodeSignature $installer
if ($signature.Status -ne 'Valid') { throw "Installer signature is not valid ($($signature.Status)). Stop and verify the upstream release manually; no trust bypass is provided." }
$p = Start-Process $installer -Wait -PassThru
if ($p.ExitCode -notin 0,3010) { throw "Driver installer returned $($p.ExitCode)" }
$drivers = Get-CimInstance Win32_PnPSignedDriver | Where-Object { $_.InfName -and $_.DeviceID -like '*USBIP_WIN2*' }
if (!$drivers -or ($drivers | Where-Object { !$_.IsSigned })) { throw 'A signed USBIP_WIN2 device was not confirmed. Inspect Device Manager before installing the bridge service.' }
Write-Host 'Driver installer completed. Check Device Manager and restart if requested.'
