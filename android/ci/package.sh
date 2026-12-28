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
if [entry['name'] for entry in data['libraries']] != names:
    raise SystemExit('Expected exactly the three Android libraries')
for entry in data['libraries']:
    path = out / entry['name']
    if path.stat().st_size != entry['size'] or hashlib.sha256(path.read_bytes()).hexdigest() != entry['sha256']:
        raise SystemExit(f'Artifact mismatch: {path.name}')
if data['library'] != names[0] or data['sha256'] != data['libraries'][0]['sha256']:
    raise SystemExit('Kernel identity mismatch')
data.update(sourceCommit=sys.argv[3], abi='arm64-v8a', api=26, schema=1)
(out / 'manifest.json').write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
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
tar --append --file="$tmp/source.tar" --exclude=.git --transform='s,^subprojects/,dependencies/,' \
    subprojects/packagecache subprojects/sdl2_image
xz -T2 -3 -c "$tmp/source.tar" > "$out/mkxp-source.tar.xz"
(
    cd "$out"
    sha256sum libmkxp-z.so libSDL2_mkxp.so libc++_shared.so manifest.json \
        mkxp-symbols.zip mkxp-source.tar.xz > SHA256SUMS
    sha256sum --check --strict SHA256SUMS
)
