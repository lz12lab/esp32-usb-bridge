"""Exercise the offline packager with synthetic archives, never USB hardware."""
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
import zipfile

SCRIPT = Path(__file__).resolve().parents[1] / 'tools/package-windows-flasher.py'


class WindowsFlashPackageTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name)
        self.root = self.base / 'source'
        launcher = self.root / 'tools/windows-flasher'
        launcher.mkdir(parents=True)
        for name in ['Flash.cmd', 'Flash.ps1', 'Flash.Core.ps1', 'README.md']:
            (launcher / name).write_text('public ' + name)
        (self.root / 'pairing-secret.json').write_text('PRIVATE')
        (self.root / 'LICENSE').write_text('Original license')
        self.fw = self.base / 'firmware.zip'
        with zipfile.ZipFile(self.fw, 'w') as z:
            for name in ['bootloader.bin', 'partition-table.bin', 'usb_bridge.bin']:
                z.writestr('fw/firmware/' + name, ('binary-' + name).encode())
            z.writestr('fw/licenses/vendor/LICENSE', 'vendor notice')
            z.writestr('fw/BUILD_INFO.json', '{"firmware_version":"0.3.6"}')
            z.writestr('fw/THIRD_PARTY.md', 'firmware notices')
        self.tool = self.base / 'esptool.zip'
        with zipfile.ZipFile(self.tool, 'w') as z:
            for name, content in [('esptool.exe', b'MZfixture'), ('LICENSE', b'GPL'), ('README.md', b'upstream'), ('espefuse.exe', b'excluded')]:
                z.writestr('esptool-windows-amd64/' + name, content)
        self.src = self.base / 'source.tar.gz'
        self.src.write_bytes(b'pinned source archive')
        self.lock = {'firmware': {'sha256': self.sha(self.fw)}, 'esptool': {'sha256': self.sha(self.tool)}, 'esptool_source': {'sha256': self.sha(self.src)}}
        self.out = self.base / 'Windows-Flash.zip'

    def tearDown(self):
        self.tmp.cleanup()

    @staticmethod
    def sha(p):
        return hashlib.sha256(p.read_bytes()).hexdigest()

    def module(self):
        self.assertTrue(SCRIPT.exists(), 'Windows offline packager has not been implemented')
        spec = importlib.util.spec_from_file_location('flash_package', SCRIPT)
        m = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(m)
        return m

    def run_package(self):
        return self.module().build(self.root, self.fw, self.tool, self.src, self.out, self.lock)

    def test_offline_payload_hashes_and_no_private_files(self):
        self.run_package()
        with zipfile.ZipFile(self.out) as z:
            self.assertIsNone(z.testzip())
            names = set(z.namelist())
            self.assertIn('Flash.cmd', names)
            self.assertIn('tools/esptool/esptool.exe', names)
            self.assertIn('sources/esptool-v5.1.0-source.tar.gz', names)
            self.assertNotIn('pairing-secret.json', names)
            self.assertFalse(any('espefuse' in n for n in names))
            m = json.loads(z.read('manifest.json'))
            self.assertEqual(set(m['sha256']), names - {'manifest.json'})
            for name, digest in m['sha256'].items():
                self.assertEqual(hashlib.sha256(z.read(name)).hexdigest(), digest)
            self.assertEqual([x['offset'] for x in m['firmware']], ['0x0', '0x8000', '0x20000'])
            self.assertEqual(z.read('firmware/usb_bridge.bin'), b'binary-usb_bridge.bin')

    def test_wrong_download_hash_rejected_without_output(self):
        self.tool.write_bytes(b'damaged download')
        with self.assertRaisesRegex(ValueError, 'SHA256'):
            self.run_package()
        self.assertFalse(self.out.exists())

    def test_existing_output_not_overwritten(self):
        self.out.write_bytes(b'keep existing')
        with self.assertRaises(FileExistsError):
            self.run_package()
        self.assertEqual(self.out.read_bytes(), b'keep existing')

    def test_traversal_in_archive_rejected(self):
        with zipfile.ZipFile(self.fw, 'a') as z:
            z.writestr('fw/licenses/../../escape.txt', 'bad')
        self.lock['firmware']['sha256'] = self.sha(self.fw)
        with self.assertRaisesRegex(ValueError, '[Uu]nsafe'):
            self.run_package()
        self.assertFalse(self.out.exists())

    def test_missing_firmware_rejected(self):
        with zipfile.ZipFile(self.fw, 'w') as z:
            z.writestr('fw/firmware/bootloader.bin', 'only boot')
        self.lock['firmware']['sha256'] = self.sha(self.fw)
        with self.assertRaises((ValueError, KeyError)):
            self.run_package()
        self.assertFalse(self.out.exists())


if __name__ == '__main__':
    unittest.main(verbosity=2)
