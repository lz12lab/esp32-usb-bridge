#!/usr/bin/env python3
"""Package a pinned, offline Windows flasher without accessing serial ports."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import stat
import tempfile
import zipfile

FLASH_FILES = [
    {'path': 'firmware/bootloader.bin', 'offset': '0x0'},
    {'path': 'firmware/partition-table.bin', 'offset': '0x8000'},
    {'path': 'firmware/usb_bridge.bin', 'offset': '0x20000'},
]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def checked_archive(path, expected):
    data = path.read_bytes()
    if digest(data) != expected:
        raise ValueError('SHA256 mismatch: ' + path.name)
    return data


def read_zip(path):
    result = {}
    with zipfile.ZipFile(path) as archive:
        for member in archive.infolist():
            name = member.filename
            parts = PurePosixPath(name)
            mode = member.external_attr >> 16
            if (parts.is_absolute() or '..' in parts.parts or '\\' in name
                    or ':' in name or any(ord(c) < 32 for c in name)
                    or stat.S_ISLNK(mode) or name in result):
                raise ValueError('Unsafe ZIP member: ' + name)
            if not member.is_dir():
                result[name] = archive.read(member)
    return result


def build(root, firmware_zip, esptool_zip, source_tar, output, lock):
    if output.exists():
        raise FileExistsError('Refusing to overwrite ' + str(output))
    checked_archive(firmware_zip, lock['firmware']['sha256'])
    checked_archive(esptool_zip, lock['esptool']['sha256'])
    source_bytes = checked_archive(source_tar, lock['esptool_source']['sha256'])
    firmware = read_zip(firmware_zip)
    tools = read_zip(esptool_zip)
    roots = {name.split('/')[0] for name in firmware}
    if len(roots) != 1:
        raise ValueError('Firmware bundle must have one root')
    prefix = next(iter(roots)) + '/'
    payload = {}
    for entry in FLASH_FILES:
        payload[entry['path']] = firmware[prefix + entry['path']]
    info = firmware[prefix + 'BUILD_INFO.json']
    if json.loads(info).get('firmware_version') != '0.3.6':
        raise ValueError('Wrong firmware version')
    payload['firmware/BUILD_INFO.json'] = info
    payload['licenses/firmware/THIRD_PARTY.md'] = firmware[prefix + 'THIRD_PARTY.md']
    for name, data in firmware.items():
        relative = name.removeprefix(prefix)
        if relative.startswith('licenses/'):
            payload['licenses/firmware/' + relative.removeprefix('licenses/')] = data
    if not any(name.startswith('licenses/firmware/') and name != 'licenses/firmware/THIRD_PARTY.md' for name in payload):
        raise ValueError('Missing firmware license notices')
    for name in ['esptool.exe', 'LICENSE', 'README.md']:
        payload['tools/esptool/' + name] = tools['esptool-windows-amd64/' + name]
    if not payload['tools/esptool/esptool.exe'].startswith(b'MZ'):
        raise ValueError('esptool is not a Windows executable')
    payload['sources/esptool-v5.1.0-source.tar.gz'] = source_bytes
    launcher = root / 'tools/windows-flasher'
    for name in ['Flash.cmd', 'Flash.ps1', 'Flash.Core.ps1']:
        payload[name] = (launcher / name).read_bytes()
    payload['README.txt'] = (launcher / 'README.md').read_bytes()
    payload['LICENSE'] = (root / 'LICENSE').read_bytes()
    payload['sources/dependencies.json'] = (json.dumps(lock, indent=2, ensure_ascii=False) + '\n').encode()
    manifest = {
        'schema': 1, 'firmware_version': '0.3.6', 'package_version': '1',
        'chip': 'esp32s3', 'flash_size': '16MB', 'flash_mode': 'dio', 'flash_freq': '80m',
        'firmware': FLASH_FILES,
        'sha256': {name: digest(data) for name, data in sorted(payload.items())},
    }
    payload['manifest.json'] = (json.dumps(manifest, indent=2, ensure_ascii=False) + '\n').encode()
    output.parent.mkdir(parents=True, exist_ok=True)
    # Exclusive creation: never merge with a previous or private release tree.
    with tempfile.TemporaryDirectory(prefix='usbbridge-flash-', dir=output.parent) as tmp:
        candidate = Path(tmp) / output.name
        with zipfile.ZipFile(candidate, 'w', zipfile.ZIP_DEFLATED) as archive:
            for name, data in sorted(payload.items()):
                item = zipfile.ZipInfo(name)
                item.compress_type = zipfile.ZIP_DEFLATED
                item.external_attr = 0o100644 << 16
                archive.writestr(item, data)
        with zipfile.ZipFile(candidate) as archive:
            if archive.testzip() is not None:
                raise ValueError('ZIP integrity failed')
        with output.open('xb') as target, candidate.open('rb') as source:
            while block := source.read(1024 * 1024):
                target.write(block)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--firmware-bundle', required=True, type=Path)
    parser.add_argument('--esptool', required=True, type=Path)
    parser.add_argument('--esptool-source', required=True, type=Path)
    parser.add_argument('--output', type=Path, default=Path('releases/Lz12-USB-Bridge-Firmware-0.3.6-Windows-x64.zip'))
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    lock = json.loads((root / 'tools/windows-flasher/dependencies.json').read_text())
    output = build(root, args.firmware_bundle, args.esptool, args.esptool_source, args.output, lock)
    checksum = digest(output.read_bytes()) + '  ' + output.name + '\n'
    with output.with_suffix('.zip.sha256').open('x') as target:
        target.write(checksum)
    print('Built:', output)
    print(checksum.strip())


if __name__ == '__main__':
    main()
