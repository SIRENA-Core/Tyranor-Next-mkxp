#!/usr/bin/env bash
# Assemble the same flat assets for Actions downloads and stable Releases.
set -euo pipefail
src="${1:?collected artifact directory}"
out="${2:?new release directory}"
sha=$(git rev-parse HEAD)
test "$sha" = "${GITHUB_SHA:?checkout commit required}"
mkdir "$out"
cp "$src/stripped/arm64-v8a/"{libmkxp-z,libSDL2_mkxp}.so "$out/"
cp "$src/libs/arm64-v8a/libc++_shared.so" "$out/"

python3 - "$src" "$out" "$sha" <<'PY'
import hashlib
import json
from pathlib import Path
import sys
from zipfile import ZIP_DEFLATED, ZipFile

src, out = map(Path, sys.argv[1:3])
data = json.loads((src / 'manifest.json').read_text(encoding='utf-8'))
names = ['libmkxp-z.so', 'libSDL2_mkxp.so', 'libc++_shared.so']
if data.get('schema') != 1 or data.get('abi') != 'arm64-v8a' or data.get('api') != 26:
    raise SystemExit('Invalid manifest schema/abi/api')
for key in ('hostApiVersion', 'runtimeDataVersion', 'overlayFormatVersion'):
    if type(data.get(key)) is not int or data.get(key) != 1:
        raise SystemExit(f'Invalid kernel contract field: {key}')
if [entry['name'] for entry in data['libraries']] != names:
    raise SystemExit('Expected exactly the three Android libraries')
for entry in data['libraries']:
    path = out / entry['name']
    if path.stat().st_size != entry['size'] or hashlib.sha256(path.read_bytes()).hexdigest() != entry['sha256']:
        raise SystemExit(f'Artifact mismatch: {path.name}')
if data['library'] != names[0] or data['sha256'] != data['libraries'][0]['sha256'] or data['size'] != data['libraries'][0]['size']:
    raise SystemExit('Kernel identity mismatch')
required_evidence = {'summary.txt', 'readelf-mkxp-z.txt', 'readelf-SDL2_mkxp.txt',
                     'symbols-mkxp-z.txt', 'symbols-SDL2_mkxp.txt'}
present = {path.name for path in (src / 'evidence').glob('*.txt')}
missing = required_evidence - present
if missing:
    raise SystemExit(f'Missing evidence files: {sorted(missing)}')
data.update(sourceCommit=sys.argv[3])
target = out / 'manifest.json'
temp = out / 'manifest.json.tmp'
temp.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
temp.replace(target)
with ZipFile(out / 'mkxp-symbols.zip', 'w', ZIP_DEFLATED) as archive:
    for name in names[:2]:
        archive.write(src / 'libs/arm64-v8a' / name, 'arm64-v8a/' + name)
    for path in sorted((src / 'evidence').glob('*.txt')):
        archive.write(path, 'evidence/' + path.name)
PY

# Keep downloaded sources separate from the checkout so Meson doesn't reapply
# patches to the already patched SDL_image checkout when rebuilding.
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git archive --format=tar --prefix=mkxp-z/ "$sha" > "$tmp/source.tar"
printf '%s\n' "$sha" > "$tmp/SOURCE_COMMIT"
tar --append --file="$tmp/source.tar" --exclude=.git --transform='s,^subprojects/,dependencies/,' \
    subprojects/packagecache subprojects/sdl2_image
tar --append --file="$tmp/source.tar" -C "$tmp" --transform='s,^,mkxp-z/,' SOURCE_COMMIT
xz -T2 -3 -c "$tmp/source.tar" > "$out/mkxp-source.tar.xz"
(
    cd "$out"
    sha256sum libmkxp-z.so libSDL2_mkxp.so libc++_shared.so manifest.json \
        mkxp-symbols.zip mkxp-source.tar.xz > SHA256SUMS
    sha256sum --check --strict SHA256SUMS
)
