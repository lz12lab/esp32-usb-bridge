#!/usr/bin/env python3
"""Create a public release from Git-index blobs plus explicit build outputs.

Run after staging the intended public source. Untracked/unstaged documents are
never copied. Existing release directories/archives are never merged or replaced.
"""
from pathlib import Path, PurePosixPath
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import zipfile

CLIENT_VERSION = '0.4.3'
FIRMWARE_VERSION = '0.3.6'
RELEASE_NAME = f'esp32-usb-bridge-v{CLIENT_VERSION}-fw{FIRMWARE_VERSION}-alpha'
FIRMWARE_NAME = f'esp32-usb-bridge-fw{FIRMWARE_VERSION}-alpha'
INSTALLER_NAME = f'Lz12-USB-Bridge-{CLIENT_VERSION}-Setup-x64.exe'
PUBLIC_NOTICES = ('README.md', 'THIRD_PARTY.md', 'LICENSE')
FLASH_FILES = {'0x0': 'bootloader/bootloader.bin',
               '0x8000': 'partition_table/partition-table.bin', '0x20000': 'usb_bridge.bin'}
FLASH_SETTINGS = {'flash_mode': 'dio', 'flash_size': '16MB', 'flash_freq': '80m'}


class PackageError(RuntimeError):
    pass


def sha256(path):
    digest = hashlib.sha256()
    with path.open('rb') as source:
        for block in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def git(root, *args, data=None):
    result = subprocess.run(['git', '-C', str(root), *args], input=data, capture_output=True)
    if result.returncode:
        raise PackageError(result.stderr.decode(errors='replace').strip())
    return result.stdout


def forbidden_source(name):
    """Defense in depth if a private/generated file was force-added to Git."""
    path = PurePosixPath(name)
    lower = name.lower()
    basename = path.name.lower()
    return (lower.startswith(('docs/hardware/', 'docs/superpowers/', 'releases/',
                              'firmware/build/', 'firmware/managed_components/',
                              'windows/dist/', 'windows/installer/payload/', '.git/', '.tools/'))
            or lower in {'docs/progress.md', 'docs/validation.md', 'docs/design.md',
                         'windows/validation.md', 'firmware/sdkconfig', 'firmware/sdkconfig.old'}
            or basename.startswith('.env')
            or (basename.startswith(('pairing', 'usbbridge-diagnostics')) and basename.endswith('.json'))
            or (basename.startswith('nvs') and path.suffix.lower() in {'.csv', '.json'})
            or path.suffix.lower() in {'.pem', '.key', '.pfx', '.p12', '.log', '.exe', '.dll', '.bin', '.pdb', '.zip'}
            or lower.endswith('.tar.gz'))


def index_blobs(root):
    entries = []
    for record in git(root, 'ls-files', '--stage', '-z').split(b'\0'):
        if not record:
            continue
        metadata, raw_name = record.split(b'\t', 1)
        mode, oid, stage = metadata.decode('ascii').split()
        name = raw_name.decode('utf-8')
        path = PurePosixPath(name)
        if stage != '0' or mode not in {'100644', '100755'}:
            raise PackageError(f'Index must contain resolved regular files, not symlinks/submodules: {name}')
        if path.is_absolute() or '..' in path.parts or '\\' in name or '\n' in name or '\r' in name:
            raise PackageError(f'Unsafe indexed path: {name!r}')
        if forbidden_source(name):
            raise PackageError(f'Private/generated path is staged; remove it from the Git index: {name}')
        entries.append((name, mode, oid))
    if not entries:
        raise PackageError('Git index is empty. Stage the intended public source with git add first.')
    # Read the actual indexed versions, not potentially private working-tree edits.
    stream = git(root, 'cat-file', '--batch', data=''.join(oid+'\n' for _, _, oid in entries).encode())
    result = {}
    position = 0
    for name, mode, oid in entries:
        end = stream.index(b'\n', position)
        found_oid, kind, raw_size = stream[position:end].decode('ascii').split()
        size = int(raw_size)
        position = end + 1
        content = stream[position:position+size]
        if found_oid != oid or kind != 'blob' or len(content) != size or stream[position+size:position+size+1] != b'\n':
            raise PackageError(f'Invalid Git blob response: {name}')
        position += size + 1
        result[name] = {'mode': mode, 'git_blob': oid, 'content': content}
    return result


def write_bytes(path, content, mode=0o644):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(content)
    path.chmod(mode)


def write_json(path, value):
    write_bytes(path, (json.dumps(value, ensure_ascii=False, indent=2, sort_keys=True)+'\n').encode())


def copy_artifact(source, destination):
    if source.is_symlink() or not source.is_file():
        raise PackageError(f'Missing or symlinked build output: {source}')
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination)


def zip_tree(destination, folder, prefix):
    with zipfile.ZipFile(destination, 'w', zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(folder.rglob('*')):
            if path.is_file():
                archive.write(path, str(PurePosixPath(prefix) / path.relative_to(folder).as_posix()))
    with zipfile.ZipFile(destination) as archive:
        if archive.testzip() is not None:
            raise PackageError(f'ZIP integrity failure: {destination.name}')


def source_zip(destination, blobs):
    with zipfile.ZipFile(destination, 'w', zipfile.ZIP_DEFLATED) as archive:
        for name, blob in sorted(blobs.items()):
            info = zipfile.ZipInfo('esp32-usb-bridge/'+name)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3
            info.external_attr = int(blob['mode'], 8) << 16
            archive.writestr(info, blob['content'])
    with zipfile.ZipFile(destination) as archive:
        if archive.testzip() is not None:
            raise PackageError('Source ZIP integrity failure')


def is_notice(name):
    return name.lower().startswith(('license', 'copying', 'notice', 'third_party', 'third-party'))


def external_notices(base, destination):
    """Only license/notice files from explicitly authorized SDK/dependency roots."""
    if not base.is_dir():
        raise PackageError(f'Missing dependency source for license notices: {base}')
    count = 0
    for directory, dirs, files in os.walk(base, followlinks=False):
        dirs[:] = sorted(d for d in dirs if d not in {'.git', '__pycache__'})
        for name in sorted(files):
            if not is_notice(name):
                continue
            source = Path(directory)/name
            if not source.resolve().is_relative_to(base.resolve()):
                raise PackageError(f'License symlink escapes its dependency root: {source}')
            if source.is_file():
                write_bytes(destination/source.relative_to(base), source.read_bytes())
                count += 1
    if not count:
        raise PackageError(f'No dependency license notices found: {base}')


def check_build(root):
    build = root/'firmware/build'
    description = json.loads((build/'project_description.json').read_text())
    if description.get('project_version') != FIRMWARE_VERSION or description.get('target') != 'esp32s3':
        raise PackageError('Build metadata does not match firmware 0.3.6 for ESP32-S3.')
    flash = json.loads((build/'flasher_args.json').read_text())
    if (flash.get('flash_files') != FLASH_FILES or flash.get('flash_settings') != FLASH_SETTINGS
            or flash.get('extra_esptool_args', {}).get('chip') != 'esp32s3'):
        raise PackageError('Unexpected firmware flash layout/settings; refusing to package incorrect flash scripts.')
    idf_name = os.environ.get('IDF_PATH') or description.get('idf_path')
    if not idf_name:
        raise PackageError('Set IDF_PATH or build with project_description.json identifying the SDK.')
    idf = Path(idf_name).expanduser().resolve()
    recorded = Path(description['idf_path']).expanduser().resolve() if description.get('idf_path') else None
    if recorded and recorded.exists() and idf != recorded:
        raise PackageError('IDF_PATH differs from the SDK recorded for this build; use the build SDK for notices.')
    if not (idf/'LICENSE').is_file():
        raise PackageError('SDK LICENSE is missing; use IDF_PATH for the SDK source used to build.')
    return build, description, idf


def populate(root, output, blobs, build, description, idf):
    for name in (*PUBLIC_NOTICES, 'firmware/dependencies.lock'):
        if name not in blobs:
            raise PackageError(f'Required public file is not in the Git index: {name}')
    output.mkdir()
    firmware = output/'firmware'
    firmware.mkdir()
    for name in FLASH_FILES.values():
        copy_artifact(build/name, firmware/Path(name).name)
    copy_artifact(root/'windows'/INSTALLER_NAME, output/INSTALLER_NAME)
    for name in PUBLIC_NOTICES:
        write_bytes(output/name, blobs[name]['content'])
    for name, blob in blobs.items():
        if name.startswith('docs/'):
            write_bytes(output/name, blob['content'])
    write_bytes(firmware/'dependencies.lock', blobs['firmware/dependencies.lock']['content'])
    write_bytes(firmware/'flash.ps1', b'''param([Parameter(Mandatory=$true)][string]$Port)
$ErrorActionPreference='Stop'
Push-Location $PSScriptRoot
try {
  python -m esptool --chip esp32s3 --port $Port --baud 115200 write_flash --flash_mode dio --flash_size 16MB --flash_freq 80m 0x0 bootloader.bin 0x8000 partition-table.bin 0x20000 usb_bridge.bin
  if ($LASTEXITCODE -ne 0) { throw 'Flashing failed' }
} finally { Pop-Location }
''')
    write_bytes(firmware/'flash.sh', b'''#!/bin/sh
set -eu
[ "$#" -eq 1 ] || { echo "Usage: $0 SERIAL_PORT" >&2; exit 2; }
cd "$(dirname "$0")"
python3 -m esptool --chip esp32s3 --port "$1" --baud 115200 write_flash --flash_mode dio --flash_size 16MB --flash_freq 80m 0x0 bootloader.bin 0x8000 partition-table.bin 0x20000 usb_bridge.bin
''', 0o755)

    licenses = output/'licenses'
    for name, blob in blobs.items():
        if name.startswith('firmware/components/') and is_notice(PurePosixPath(name).name):
            write_bytes(licenses/'vendored'/name.removeprefix('firmware/components/'), blob['content'])
        elif name.startswith('windows/licenses/'):
            write_bytes(licenses/'windows'/name.removeprefix('windows/licenses/'), blob['content'])
    external_notices(root/'firmware/managed_components', licenses/'managed')
    external_notices(idf, licenses/'esp-idf')
    inventory = [{'path': p.relative_to(output).as_posix(), 'sha256': sha256(p)}
                 for p in sorted(licenses.rglob('*')) if p.is_file()]
    write_json(output/'LICENSES.json', inventory)
    write_json(output/'BUILD_INFO.json', {
        'project': 'ESP32 远程U盾加密狗传输器', 'client_version': CLIENT_VERSION,
        'firmware_version': FIRMWARE_VERSION, 'release_status': 'alpha diagnostic firmware; not flashed or hardware-validated',
        'target': 'esp32s3', 'sdk': {'name': 'ESP-IDF', 'version': description.get('git_revision', 'unknown')},
        'components': sorted(x for x in description.get('build_components', []) if x),
        'dependency_lock': 'firmware/dependencies.lock',
        'dependency_lock_sha256': sha256(firmware/'dependencies.lock'),
        'source': 'Git index blobs (not working-tree files)', 'license_inventory': 'LICENSES.json',
    })
    write_json(output/'SOURCE_INDEX.json', [
        {'path': name, 'git_blob': blob['git_blob'], 'mode': blob['mode'],
         'sha256': hashlib.sha256(blob['content']).hexdigest()}
        for name, blob in sorted(blobs.items())])

    # Standalone firmware distribution includes its flashing tools and notices.
    with tempfile.TemporaryDirectory(prefix='firmware-', dir=output.parent) as temporary:
        standalone = Path(temporary)
        shutil.copytree(firmware, standalone/'firmware')
        shutil.copytree(licenses, standalone/'licenses')
        if (output/'docs').is_dir():
            shutil.copytree(output/'docs', standalone/'docs')
        for name in (*PUBLIC_NOTICES, 'BUILD_INFO.json', 'LICENSES.json'):
            shutil.copy2(output/name, standalone/name)
        write_checksums(standalone)
        zip_tree(output/(FIRMWARE_NAME+'.zip'), standalone, FIRMWARE_NAME)
    source_zip(output/(RELEASE_NAME+'-source.zip'), blobs)
    write_checksums(output)


def write_checksums(folder):
    entries = [sha256(p)+'  '+p.relative_to(folder).as_posix()+'\n'
               for p in sorted(folder.rglob('*')) if p.is_file() and p.name != 'SHA256SUMS.txt']
    write_bytes(folder/'SHA256SUMS.txt', ''.join(entries).encode())


def package(root):
    parent = root/'releases'
    destination = parent/RELEASE_NAME
    archive = parent/(RELEASE_NAME+'.zip')
    archive_sum = parent/(RELEASE_NAME+'.zip.sha256')
    outputs = (destination, archive, archive_sum)
    if any(os.path.lexists(p) for p in outputs):
        raise PackageError('Public output already exists; refusing to merge or overwrite it: '+str(destination))
    blobs = index_blobs(root)
    build, description, idf = check_build(root)
    parent.mkdir(exist_ok=True)
    lock = parent/('.'+RELEASE_NAME+'.lock')
    try:
        fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    except FileExistsError:
        raise PackageError('Another packaging run owns the output lock: '+str(lock)) from None
    os.close(fd)
    try:
        with tempfile.TemporaryDirectory(prefix='.public-package-', dir=parent) as temporary:
            stage = Path(temporary)
            staged_output = stage/RELEASE_NAME
            populate(root, staged_output, blobs, build, description, idf)
            staged_archive = stage/archive.name
            zip_tree(staged_archive, staged_output, RELEASE_NAME)
            write_bytes(stage/archive_sum.name, (sha256(staged_archive)+'  '+archive.name+'\n').encode())
            if any(os.path.lexists(p) for p in outputs):
                raise PackageError('Public output appeared during packaging; refusing to overwrite it.')
            staged_output.rename(destination)
            staged_archive.rename(archive)
            (stage/archive_sum.name).rename(archive_sum)
    finally:
        lock.unlink()
    return destination, archive


def main():
    try:
        destination, archive = package(Path(__file__).resolve().parents[1])
    except (PackageError, OSError, ValueError) as error:
        raise SystemExit('Packaging failed: '+str(error)) from error
    print(f'Public release: {destination}\nComplete suite: {archive}\nSHA256 {sha256(archive)}')


if __name__ == '__main__':
    main()
