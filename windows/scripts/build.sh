#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
dotnet run --project Tests -c Release
dotnet publish App -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -o dist/app
cp scripts/install.ps1 scripts/uninstall.ps1 scripts/install-driver.ps1 README.md driver-lock.json dist/
cp -R licenses dist/
python3 - <<'PY'
from pathlib import Path
import hashlib,zipfile
root=Path('dist')
files=sorted(p for p in root.rglob('*') if p.is_file() and p.name!='SHA256SUMS.txt')
(root/'SHA256SUMS.txt').write_text(''.join(hashlib.sha256(p.read_bytes()).hexdigest()+'  '+p.relative_to(root).as_posix()+'\n' for p in files))
with zipfile.ZipFile('UsbBridge-0.4.1-win-x64.zip','w',zipfile.ZIP_DEFLATED) as z:
 for p in sorted(root.rglob('*')):
  if p.is_file():z.write(p,p.relative_to(root))
PY
