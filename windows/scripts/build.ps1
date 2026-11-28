$ErrorActionPreference = 'Stop'
Set-Location (Split-Path $PSScriptRoot)
dotnet run --project Tests -c Release
if ($LASTEXITCODE -ne 0) { throw 'Core integration tests failed' }
dotnet publish App -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -o dist/app
if ($LASTEXITCODE -ne 0) { throw 'Publish failed' }
Copy-Item scripts/install.ps1,scripts/uninstall.ps1,scripts/install-driver.ps1,README.md,driver-lock.json -Destination dist
Copy-Item licenses -Destination dist -Recurse -Force
Remove-Item dist/SHA256SUMS.txt -ErrorAction SilentlyContinue
Get-ChildItem dist -File -Recurse | ForEach-Object { '{0}  {1}' -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower(),$_.FullName.Substring((Resolve-Path dist).Path.Length + 1) } | Set-Content dist/SHA256SUMS.txt
Compress-Archive -Path dist/* -DestinationPath UsbBridge-0.4.3-win-x64.zip -Force
