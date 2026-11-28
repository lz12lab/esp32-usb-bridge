#!/usr/bin/env python3
"""Build the offline NSIS installer from the published application and pinned driver."""
import argparse, hashlib, json, pathlib, shutil, subprocess
here=pathlib.Path(__file__).resolve().parent
root=here.parent
parser=argparse.ArgumentParser()
parser.add_argument('--driver',type=pathlib.Path,required=True)
parser.add_argument('--makensis',default='makensis')
args=parser.parse_args()
lock=json.loads((root/'driver-lock.json').read_text())
if not args.driver.is_file():raise SystemExit('Pinned driver installer is missing')
if hashlib.sha256(args.driver.read_bytes()).hexdigest()!=lock['sha256']:raise SystemExit('Driver SHA256 mismatch; refusing to package')
app=root/'dist/app/UsbBridge.exe'
if not app.is_file() or app.read_bytes()[:2]!=b'MZ':raise SystemExit('Publish the Windows x64 application first')
stage=here/'payload'
if stage.exists():shutil.rmtree(stage)
stage.mkdir()
shutil.copy2(app,stage/'UsbBridge.exe')
shutil.copy2(args.driver,stage/lock['file'])
shutil.copy2(root/'driver-lock.json',stage/'driver-lock.json')
shutil.copytree(root/'licenses',stage/'licenses')
shutil.copy2(here/'setup-actions.ps1',stage/'setup-actions.ps1')
manifest={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in [stage/'UsbBridge.exe',stage/lock['file']]}
(stage/'payload-hashes.json').write_text(json.dumps(manifest,indent=2)+'\n')
subprocess.run([args.makensis,'-WX',str(here/'setup.nsi')],cwd=here,check=True)
output=root/'Lz12-USB-Bridge-0.4.3-Setup-x64.exe'
if output.read_bytes()[:2]!=b'MZ':raise SystemExit('Installer is not a PE executable')
(output.with_suffix('.exe.sha256')).write_text(hashlib.sha256(output.read_bytes()).hexdigest()+'  '+output.name+'\n')
print('Verified installer:',output)
