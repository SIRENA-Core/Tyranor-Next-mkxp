import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / 'write-artifact-manifest.py'


class ArtifactManifestTest(unittest.TestCase):
    def test_release_identity(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            release = root / 'stripped/arm64-v8a'
            release.mkdir(parents=True)
            libs = root / 'libs/arm64-v8a'
            libs.mkdir(parents=True)
            main = 'libmkxp-z.so'
            (libs / main).write_bytes(b'unstripped')
            (release / main).write_bytes(b'release')
            (release / 'libSDL2_mkxp.so').write_bytes(b'sdl')
            command = [sys.executable, str(SCRIPT), tmp]
            for include_runtime in (False, True):
                paths = [release / main, release / 'libSDL2_mkxp.so']
                if include_runtime:
                    runtime = libs / 'libc++_shared.so'
                    runtime.write_bytes(b'ndk')
                    paths.append(runtime)
                subprocess.run(command + (['--with-libcxx'] if include_runtime else []), check=True)
                data = json.loads((root / 'manifest.json').read_text(encoding='utf-8'))
                for key in ('hostApiVersion', 'runtimeDataVersion', 'overlayFormatVersion'):
                    self.assertIs(type(data[key]), int)
                    self.assertEqual(data[key], 1)
                expected = [dict(name=p.name, size=p.stat().st_size,
                                 sha256=hashlib.sha256(p.read_bytes()).hexdigest()) for p in paths]
                self.assertEqual(data['libraries'], expected)
                self.assertEqual(data['library'], main)
                for key in ('size', 'sha256'):
                    self.assertEqual(data[key], expected[0][key])


if __name__ == '__main__':
    unittest.main()
