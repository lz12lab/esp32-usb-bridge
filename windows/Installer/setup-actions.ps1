#Requires -Version 5.1
#Requires -RunAsAdministrator
param([ValidateSet('Install','Remove')][string]$Action='Install', [string]$Payload=$PSScriptRoot)
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
$programFiles=[Environment]::GetFolderPath([Environment+SpecialFolder]::ProgramFiles)
$target=Join-Path $programFiles 'UsbBridge'
$exe=Join-Path $target 'UsbBridge.exe'
$runKey='HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Run'
$logRoot=Join-Path $env:ProgramData 'UsbBridge\SetupLogs'
New-Item $logRoot -ItemType Directory -Force | Out-Null
$logFile=Join-Path $logRoot 'latest.log'
Set-Content $logFile ("Lz12 USB Bridge setup: {0:u}; {1}" -f (Get-Date),$Action) -Encoding UTF8
function Log([string]$Message) { Add-Content $logFile ("{0:HH:mm:ss} {1}" -f (Get-Date),$Message) -Encoding UTF8; Write-Output $Message }
function Native([string]$File,[string[]]$Arguments) {
    $out=& $File @Arguments 2>&1 | Out-String
    $code=$LASTEXITCODE
    Add-Content $logFile $out -Encoding UTF8
    if($code -ne 0){throw "$File failed (exit $code). $out"}
    return $out
}
function Bridge-Service {
    $svc=Get-Service UsbBridge -ErrorAction SilentlyContinue
    if($svc){
        $info=Get-CimInstance Win32_Service -Filter "Name='UsbBridge'"
        $pattern='^(?:"'+[regex]::Escape($exe)+'"|'+[regex]::Escape($exe)+')(?:\s|$)'
        if($info.PathName -notmatch $pattern){throw 'The UsbBridge service belongs to another installation. Nothing was changed.'}
    }
    return $svc
}
function Stop-Bridge {
    $svc=Bridge-Service
    if($svc -and $svc.Status -ne 'Stopped') {Stop-Service UsbBridge -Force; $svc.WaitForStatus('Stopped',[TimeSpan]::FromSeconds(45))}
    # Do not terminate unrelated programs with a similar executable name.
    Get-Process UsbBridge -ErrorAction SilentlyContinue | Where-Object {$_.Path -eq $exe} | ForEach-Object {
        Stop-Process -Id $_.Id -Force
        if(-not $_.WaitForExit(10000)){throw 'The previous client did not exit. Close it and retry.'}
    }
}
function Validate-Driver([bool]$RebootPending) {
    $cli=Join-Path $programFiles 'USBip\usbip.exe'
    if(-not(Test-Path $cli)){throw 'The USB driver installer did not create usbip.exe.'}
    $v=Native $cli @('--version')
    if($v -notmatch '\b0\.9\.8\.1\b'){throw 'Installed USB driver version does not match 0.9.8.1.'}
    # PnP instance IDs are generated ROOT\USB\NNNN; identify the hardware ID
    # first, then correlate signature records by the actual instance ID.
    $devices=@(Get-CimInstance Win32_PnPEntity | Where-Object {@($_.HardwareID) -contains 'ROOT\USBIP_WIN2\UDE'})
    $ids=@($devices | ForEach-Object {$_.PNPDeviceID})
    $drivers=@(Get-CimInstance Win32_PnPSignedDriver | Where-Object {$_.DeviceID -in $ids})
    if($drivers | Where-Object {-not $_.IsSigned}){throw 'Windows did not confirm the USB driver signature.'}
    if((-not $devices.Count -or $drivers.Count -ne $devices.Count) -and -not $RebootPending){throw 'The signed USB virtual controller was not found after installation.'}
    if($devices | Where-Object {$_.ConfigManagerErrorCode -notin 0,14}){throw 'The USB virtual controller reports an error. See Device Manager and the setup log.'}
    return [bool]($RebootPending -or ($devices | Where-Object {$_.ConfigManagerErrorCode -eq 14}))
}
$backup=$null
$hadService=$false
$wasRunning=$false
$changedApp=$false
$bridgeTouched=$false
$createdService=$false
$runChanged=$false
$createdFirewall=$false
$previousRun=$null
try {
    Log ('PowerShell executable: '+[Diagnostics.Process]::GetCurrentProcess().MainModule.FileName+'; 64-bit process: '+[Environment]::Is64BitProcess+'; version: '+$PSVersionTable.PSVersion)
    if(-not [Environment]::Is64BitProcess){throw 'The installer must run 64-bit Windows PowerShell.'}
    if($Action -eq 'Remove') {
        Log 'Stopping USB Bridge...'
        Stop-Bridge
        if(Get-Service UsbBridge -ErrorAction SilentlyContinue){Native "$env:SystemRoot\System32\sc.exe" @('delete','UsbBridge') | Out-Null}
        Get-NetFirewallRule -Name 'Lz12UsbBridge-Discovery' -ErrorAction SilentlyContinue | Remove-NetFirewallRule
        Remove-ItemProperty $runKey -Name UsbBridge -ErrorAction SilentlyContinue
        Log 'Client removed. Saved pairing and the shared USB driver are preserved.'
        exit 0
    }
    Log 'Checking bundled files...'
    $hashes=Get-Content (Join-Path $Payload 'payload-hashes.json') -Raw | ConvertFrom-Json
    $lock=Get-Content (Join-Path $Payload 'driver-lock.json') -Raw | ConvertFrom-Json
    foreach($name in @('UsbBridge.exe',$lock.file)) {
        $file=Join-Path $Payload $name
        $expected=$hashes.PSObject.Properties[$name].Value
        if(-not $expected -or (Get-FileHash $file -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected){throw "Bundled file verification failed: $name"}
    }
    $installer=Join-Path $Payload $lock.file
    if((Get-FileHash $installer -Algorithm SHA256).Hash.ToLowerInvariant() -ne $lock.sha256){throw 'USB driver hash mismatch.'}
    $signature=Get-AuthenticodeSignature $installer
    if($signature.Status -ne 'Valid'){throw "Windows rejected the driver installer signature ($($signature.Status))."}
    $existing=Bridge-Service
    $hadService=[bool]$existing
    $wasRunning=$hadService -and $existing.Status -eq 'Running'
    $previousRun=(Get-ItemProperty $runKey -Name UsbBridge -ErrorAction SilentlyContinue).UsbBridge
    $reboot=$false
    $cli=Join-Path $programFiles 'USBip\usbip.exe'
    if(Test-Path $cli) {
        $v=Native $cli @('--version')
        if($v -notmatch '\b0\.9\.8\.1\b'){throw 'Another USBip version is already installed. This setup will not silently replace a shared driver.'}
        $reboot=Validate-Driver $false
    } else {
        Log 'Installing the signed USB driver and its bundled runtime...'
        $driverDir=Join-Path $programFiles 'USBip'
        $driverLog=Join-Path $logRoot 'driver.log'
        $arguments=@('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/RESTARTEXITCODE=3010','/SP-','/TYPE=compact','/COMPONENTS=main,client','/TASKS=vcredist',"/DIR=`"$driverDir`"","/LOG=`"$driverLog`"")
        $process=Start-Process -FilePath $installer -ArgumentList $arguments -Wait -PassThru
        if($process.ExitCode -notin 0,3010){throw "USB driver installation failed (exit $($process.ExitCode))."}
        $reboot=Validate-Driver ($process.ExitCode -eq 3010)
    }
    Log 'Installing the client and background service...'
    New-Item $target -ItemType Directory -Force | Out-Null
    $bridgeTouched=$true
    Stop-Bridge
    if(Test-Path $exe) {
        $backup=Join-Path $target ('UsbBridge.backup.'+[guid]::NewGuid().ToString('N')+'.exe')
        Copy-Item $exe $backup
    }
    $changedApp=$true
    Copy-Item (Join-Path $Payload 'UsbBridge.exe') $exe -Force
    New-Item (Join-Path $target 'licenses') -ItemType Directory -Force | Out-Null
    Copy-Item (Join-Path $Payload 'licenses\*') (Join-Path $target 'licenses') -Recurse -Force
    Copy-Item (Join-Path $Payload 'Uninstall.exe') (Join-Path $target 'Uninstall.exe') -Force
    New-Item (Join-Path $target 'Installer') -ItemType Directory -Force | Out-Null
    Copy-Item (Join-Path $Payload 'setup-actions.ps1') (Join-Path $target 'Installer\setup-actions.ps1') -Force
    if(-not $hadService){
        New-Service -Name UsbBridge -BinaryPathName "`"$exe`" --service" -DisplayName 'Lz12 USB Bridge' -StartupType Automatic | Out-Null
        $createdService=$true
    }
    $sc=Join-Path $env:SystemRoot 'System32\sc.exe'
    Native $sc @('config','UsbBridge','start=','auto') | Out-Null
    Native $sc @('failure','UsbBridge','reset=','86400','actions=','restart/10000/restart/30000/restart/60000') | Out-Null
    Native $sc @('failureflag','UsbBridge','1') | Out-Null
    $runChanged=$true
    New-ItemProperty $runKey -Name UsbBridge -Value "`"$exe`"" -PropertyType String -Force | Out-Null
    if(-not(Get-NetFirewallRule -Name 'Lz12UsbBridge-Discovery' -ErrorAction SilentlyContinue)) {
        New-NetFirewallRule -Name 'Lz12UsbBridge-Discovery' -DisplayName 'Lz12 USB Bridge LAN discovery' -Program $exe -Direction Inbound -Action Allow -Protocol UDP -RemotePort 3242 -RemoteAddress LocalSubnet -Profile Any | Out-Null
        $createdFirewall=$true
    }
    Start-Service UsbBridge
    (Get-Service UsbBridge).WaitForStatus('Running',[TimeSpan]::FromSeconds(30))
    if($backup){Remove-Item $backup -Force; $backup=$null}
    Log 'Installation completed. Open Lz12 USB Bridge, select your device and briefly press BOOT when prompted.'
    if($reboot){Log 'Windows restart is required to finish driver installation.';exit 3010}
    exit 0
} catch {
    $failure=$_.Exception.Message
    Log ('ERROR: '+$failure)
    if($Action -eq 'Install') {
        try {
            if($changedApp) {
                Stop-Bridge
                if($backup -and (Test-Path $backup)){Copy-Item $backup $exe -Force;Remove-Item $backup -Force}
                elseif(-not $hadService){Remove-Item $exe -Force -ErrorAction SilentlyContinue}
                if($createdService){Native "$env:SystemRoot\System32\sc.exe" @('delete','UsbBridge') | Out-Null}
            }
            if($createdFirewall){Remove-NetFirewallRule -Name 'Lz12UsbBridge-Discovery'}
            if($runChanged){
                if($null -ne $previousRun){New-ItemProperty $runKey -Name UsbBridge -Value $previousRun -PropertyType String -Force | Out-Null}
                else{Remove-ItemProperty $runKey -Name UsbBridge -ErrorAction SilentlyContinue}
            }
            if($wasRunning -and $bridgeTouched){Start-Service UsbBridge}
            Log 'Previous client restored where present. Pairing data was not changed. Shared driver was not removed.'
        }catch{Log ('Rollback needs attention: '+$_.Exception.Message)}
    }
    Write-Output ('Setup failed. Log: '+$logFile)
    exit 1
}
