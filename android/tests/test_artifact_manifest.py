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
                self.assertEqual(data['schema'], 1)
                self.assertEqual(data['abi'], 'arm64-v8a')
                self.assertEqual(data['api'], 26)
                for key in ('size', 'sha256'):
                    self.assertEqual(data[key], expected[0][key])

    def test_release_validation_rejects_malformed_manifest(self):
        # Mirrors package.sh: schema/abi/api/version fields and top-level size
        # must be present and consistent before a release manifest is published.
        def validate(data):
            if data.get('schema') != 1 or data.get('abi') != 'arm64-v8a' or data.get('api') != 26:
                return False
            for key in ('hostApiVersion', 'runtimeDataVersion', 'overlayFormatVersion'):
                value = data.get(key)
                if type(value) is not int or value != 1:
                    return False
            libs = data.get('libraries', [])
            if [item.get('name') for item in libs] != ['libmkxp-z.so', 'libSDL2_mkxp.so', 'libc++_shared.so']:
                return False
            if data.get('size') != libs[0].get('size') or data.get('sha256') != libs[0].get('sha256'):
                return False
            return True

        valid = {
            'schema': 1, 'abi': 'arm64-v8a', 'api': 26,
            'library': 'libmkxp-z.so', 'sha256': 'a' * 64, 'size': 10,
            'hostApiVersion': 1, 'runtimeDataVersion': 1, 'overlayFormatVersion': 1,
            'libraries': [
                {'name': 'libmkxp-z.so', 'size': 10, 'sha256': 'a' * 64},
                {'name': 'libSDL2_mkxp.so', 'size': 5, 'sha256': 'b' * 64},
                {'name': 'libc++_shared.so', 'size': 4, 'sha256': 'c' * 64},
            ],
        }
        self.assertTrue(validate(valid))
        for mutate in (
            lambda d: d.pop('schema'),
            lambda d: d.update(abi='armeabi-v7a'),
            lambda d: d.update(api=21),
            lambda d: d.update(hostApiVersion='1'),
            lambda d: d.update(overlayFormatVersion=2),
            lambda d: d.update(size=11),
            lambda d: d['libraries'].pop(),
        ):
            broken = json.loads(json.dumps(valid))
            mutate(broken)
            self.assertFalse(validate(broken))


if __name__ == '__main__':
    unittest.main()
