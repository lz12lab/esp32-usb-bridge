"""Public-package boundaries using a real temporary Git index and build fixtures."""
from pathlib import Path
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile

SCRIPT = Path(__file__).resolve().parents[1] / 'tools/package.py'
RELEASE = 'esp32-usb-bridge-v0.4.3-fw0.3.6-alpha'
FIRMWARE_ZIP = 'esp32-usb-bridge-fw0.3.6-alpha.zip'
SOURCE_ZIP = RELEASE + '-source.zip'


class PublicPackageTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='usbbridge-public-package-')
        self.root = Path(self.temporary.name) / 'repo'
        self.root.mkdir()
        self.sdk = Path(self.temporary.name) / 'sdk'
        self.sdk.mkdir()
        (self.sdk / 'LICENSE').write_text('SDK license notice\n')
        self.env = dict(os.environ, IDF_PATH=str(self.sdk))
        self.put('tools/package.py', SCRIPT.read_bytes())
        tracked = {
            '.gitignore': 'firmware/build/\nfirmware/managed_components/\nreleases/\n*.exe\n*.zip\ndocs/hardware/\npairing*.json\n',
            'README.md': 'Public release guide\n',
            'THIRD_PARTY.md': 'Third-party public notices\n',
            'LICENSE': 'Project license\n',
            'docs/quickstart.md': 'Public quickstart\n',
            'firmware/main/main.c': 'int main(void) { return 0; }\n',
            'firmware/dependencies.lock': 'dependencies:\n  idf:\n    version: 5.5.2\n',
            'firmware/components/vendor/LICENSE': 'Vendored dependency notice\n',
            'windows/licenses/runtime-LICENSE.txt': 'Runtime license notice\n',
        }
        for name, content in tracked.items(): self.put(name, content)
        subprocess.run(['git', 'init', '-q', str(self.root)], check=True)
        self.git('add', '--', *tracked)
        self.put('README.md', 'UNSTAGED_PRIVATE_WORKING_COPY\n')
        self.put('docs/hardware/capture.txt', 'UNTRACKED_PRIVATE_HARDWARE\n')
        self.put('docs/progress.md', 'UNTRACKED_PRIVATE_PROGRESS\n')
        self.put('pairing-device.json', '{"token":"UNTRACKED_PAIRING_SECRET"}\n')
        self.put('windows/VALIDATION.md', 'UNTRACKED_PRIVATE_VALIDATION\n')
        self.put('releases/old/private.txt', 'OLD_RELEASE_PRIVATE\n')
        self.put('firmware/managed_components/dependency/LICENSE', 'Managed dependency notice\n')
        for name in ('bootloader/bootloader.bin', 'partition_table/partition-table.bin', 'usb_bridge.bin'):
            self.put('firmware/build/' + name, b'fixture-binary\x00' + name.encode())
        self.put('firmware/build/project_description.json', json.dumps({
            'project_name': 'usb_bridge', 'project_version': '0.3.6', 'target': 'esp32s3',
            'idf_path': str(self.sdk), 'git_revision': 'v5.5.2',
            'build_components': ['vendor', 'dependency'],
        }))
        self.put('firmware/build/flasher_args.json', json.dumps({
            'flash_files': {'0x0': 'bootloader/bootloader.bin', '0x8000': 'partition_table/partition-table.bin', '0x20000': 'usb_bridge.bin'},
            'flash_settings': {'flash_mode': 'dio', 'flash_size': '16MB', 'flash_freq': '80m'},
            'extra_esptool_args': {'chip': 'esp32s3'},
        }))
        self.put('windows/Lz12-USB-Bridge-0.4.3-Setup-x64.exe', b'current-installer-fixture')
        # Present only so the old packager can run as the RED baseline.
        self.put('windows/UsbBridge-0.4.3-win-x64.zip', b'old-developer-zip-fixture')

    def tearDown(self): self.temporary.cleanup()

    def put(self, name, content):
        target = self.root / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content.encode() if isinstance(content, str) else content)

    def git(self, *args):
        return subprocess.run(['git', '-C', str(self.root), *args], check=True, capture_output=True)

    def package(self, success=True):
        result = subprocess.run([sys.executable, str(self.root/'tools/package.py')], env=self.env,
                                text=True, capture_output=True, timeout=60)
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)
        return result

    def test_untracked_private_files_do_not_enter_source_or_public_docs(self):
        self.package()
        source = next((self.root/'releases').rglob('*source.zip'))
        with zipfile.ZipFile(source) as archive:
            names = archive.namelist()
            self.assertFalse(any('docs/hardware/' in p for p in names), names)
            self.assertFalse(any('docs/progress.md' in p or 'VALIDATION.md' in p or 'pairing-device.json' in p for p in names), names)
        release = self.root/'releases'/RELEASE
        self.assertFalse((release/'docs/hardware').exists())
        self.assertEqual((release/'docs/quickstart.md').read_text(), 'Public quickstart\n')

    def test_index_blob_content_artifacts_notices_and_checksums(self):
        self.package()
        release = self.root/'releases'/RELEASE
        self.assertEqual((release/'README.md').read_text(), 'Public release guide\n')
        with zipfile.ZipFile(release/SOURCE_ZIP) as archive:
            self.assertEqual(archive.read('esp32-usb-bridge/README.md'), b'Public release guide\n')
            self.assertIsNone(archive.testzip())
        with zipfile.ZipFile(release/FIRMWARE_ZIP) as archive:
            names = archive.namelist()
            self.assertTrue(any(p.endswith('/firmware/flash.ps1') for p in names))
            self.assertTrue(any(p.endswith('/licenses/esp-idf/LICENSE') for p in names))
            self.assertTrue(any(p.endswith('/licenses/managed/dependency/LICENSE') for p in names))
            self.assertTrue(any(p.endswith('/licenses/vendored/vendor/LICENSE') for p in names))
            self.assertIsNone(archive.testzip())
        self.assertTrue((release/'licenses/windows/runtime-LICENSE.txt').is_file())
        self.assertNotIn(str(self.root), (release/'BUILD_INFO.json').read_text())
        self.assertNotIn(str(self.sdk), (release/'BUILD_INFO.json').read_text())
        for row in (release/'SHA256SUMS.txt').read_text().splitlines():
            digest, name = row.split('  ', 1)
            self.assertEqual(hashlib.sha256((release/name).read_bytes()).hexdigest(), digest)
        with zipfile.ZipFile(self.root/'releases'/(RELEASE+'.zip')) as archive:
            self.assertIsNone(archive.testzip())

    def test_existing_release_is_not_merged_or_overwritten(self):
        self.put('releases/'+RELEASE+'/private.txt', 'KEEP_EXISTING_PRIVATE_FILE\n')
        self.package(False)
        self.assertEqual((self.root/'releases'/RELEASE/'private.txt').read_text(), 'KEEP_EXISTING_PRIVATE_FILE\n')
        self.assertEqual(list((self.root/'releases'/RELEASE).iterdir()), [self.root/'releases'/RELEASE/'private.txt'])

    def test_explicitly_staged_private_path_fails_closed(self):
        self.git('add', '-f', 'docs/hardware/capture.txt')
        self.package(False)
        self.assertFalse((self.root/'releases'/RELEASE).exists())

    def test_sdk_is_discovered_from_build_metadata_without_environment(self):
        self.env.pop('IDF_PATH', None)
        self.package()
        self.assertTrue((self.root/'releases'/RELEASE/'licenses/esp-idf/LICENSE').is_file())


if __name__ == '__main__': unittest.main(verbosity=2)
