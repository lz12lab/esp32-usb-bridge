param([string]$Script=(Join-Path $PSScriptRoot 'setup-actions.ps1'))
$ErrorActionPreference='Stop'
$tokens=$null;$parseErrors=$null
$ast=[System.Management.Automation.Language.Parser]::ParseFile($Script,[ref]$tokens,[ref]$parseErrors)
if($parseErrors.Count){throw ($parseErrors | Out-String)}
$function=$ast.Find({param($n)$n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Validate-Driver'},$true)
if(-not $function){throw 'Driver validation function missing'}
# Execute the production validator, replacing only Windows OS queries.
Invoke-Expression $function.Extent.Text
$programFiles='/fake-program-files'
$script:version='USBip 0.9.8.1'
function Native {param($File,$Arguments);return $script:version}
function Test-Path {param($Path);return $true}
function Get-CimInstance {param($ClassName);if($ClassName -eq 'Win32_PnPEntity'){return $script:entities};if($ClassName -eq 'Win32_PnPSignedDriver'){return $script:drivers};throw 'Unexpected OS query'}
function Throws([scriptblock]$Action){$threw=$false;try{& $Action | Out-Null}catch{$threw=$true};if(-not $threw){throw 'Expected validation rejection'}}
$script:entities=@([pscustomobject]@{HardwareID=@('ROOT\USBIP_WIN2\UDE');PNPDeviceID='ROOT\USB\0000';ConfigManagerErrorCode=0})
$script:drivers=@([pscustomobject]@{DeviceID='ROOT\USB\0000';IsSigned=$true})
if((Validate-Driver $false) -ne $false){throw 'Healthy controller incorrectly requests restart'}
$script:entities[0].ConfigManagerErrorCode=14
if((Validate-Driver $false) -ne $true){throw 'Device restart required was ignored'}
$script:entities[0].ConfigManagerErrorCode=10
Throws {Validate-Driver $true}
$script:entities[0].ConfigManagerErrorCode=0
$script:drivers[0].IsSigned=$false
Throws {Validate-Driver $true}
$script:drivers[0].IsSigned=$true
$script:version='USBip 0.9.7.7'
Throws {Validate-Driver $false}
$script:version='USBip 0.9.8.1'
$script:entities=@();$script:drivers=@()
Throws {Validate-Driver $false}
if((Validate-Driver $true) -ne $true){throw 'Pending driver reboot should be preserved'}
Write-Output 'PASS: PowerShell syntax; real driver validator with generated instance ID, restart, wrong version, unsigned/error/missing controller.'
