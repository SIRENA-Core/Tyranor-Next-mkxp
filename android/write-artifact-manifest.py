"""Record the release files copied by collect-artifacts.sh."""
import argparse
import hashlib
import json
from pathlib import Path


def identity(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
        size = stream.tell()
    if not size:
        raise ValueError(f'Empty library: {path}')
    return {'name': path.name, 'size': size, 'sha256': digest.hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dest', type=Path)
    parser.add_argument('--with-libcxx', action='store_true')
    args = parser.parse_args()
    release = args.dest / 'stripped/arm64-v8a'
    kernel = identity(release / 'libmkxp-z.so')
    libraries = [kernel, identity(release / 'libSDL2_mkxp.so')]
    if args.with_libcxx:
        libraries.append(identity(args.dest / 'libs/arm64-v8a/libc++_shared.so'))
    manifest = {
        'schema': 1,
        'abi': 'arm64-v8a',
        'api': 26,
        'library': kernel['name'],
        'sha256': kernel['sha256'],
        'size': kernel['size'],
        'hostApiVersion': 1,
        'runtimeDataVersion': 1,
        'overlayFormatVersion': 1,
        'libraries': libraries,
    }
    target = args.dest / 'manifest.json'
    temp = args.dest / 'manifest.json.tmp'
    temp.write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    temp.replace(target)


if __name__ == '__main__':
    main()
