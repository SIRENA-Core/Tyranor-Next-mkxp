#!/usr/bin/env python3
"""Build the original RGSS1/2/3 probe fixtures (Scripts packs and test tone).

Usage:
    python android/probe/tools/build_rgss_fixtures.py          # write files
    python android/probe/tools/build_rgss_fixtures.py --check  # verify up to date

Only original fixture data is generated: Ruby scripts from
fixtures/rgss{1,2,3}/scripts/*.rb and a synthesized 880 Hz sine SE tone.
No RTP, fonts, or commercial assets are involved.
"""

from __future__ import annotations

import argparse
import io
import math
import sys
import wave
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ruby_marshal  # noqa: E402

FIXTURES = Path(__file__).resolve().parent.parent / "fixtures"

RGSS_VERSIONS = (
    (1, "rxdata"),
    (2, "rvdata"),
    (3, "rvdata2"),
)

TONE_NAME = "probe_tone.wav"
TONE_RATE = 22050
TONE_SECONDS = 0.30
TONE_FREQ = 880.0
TONE_AMPLITUDE = 0.35


def build_tone_wav() -> bytes:
    frames = int(TONE_RATE * TONE_SECONDS)
    fade = int(TONE_RATE * 0.012)
    samples = []
    for i in range(frames):
        t = i / TONE_RATE
        gain = TONE_AMPLITUDE
        if i < fade:
            gain *= i / fade
        elif i >= frames - fade:
            gain *= (frames - 1 - i) / fade
        value = int(round(32767 * gain * math.sin(2.0 * math.pi * TONE_FREQ * t)))
        samples.append(value)

    buf = io.BytesIO()
    with wave.open(buf, "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(TONE_RATE)
        wav.writeframes(b"".join(int(s).to_bytes(2, "little", signed=True) for s in samples))
    return buf.getvalue()


def build_script_pack(ruby_source: str) -> bytes:
    # RGSS Scripts.* is a Marshal 4.8 array of [id, name, zlib_deflate(code)].
    # mkxp-z additionally fills index 3 with the decoded source at runtime.
    compressed = zlib.compress(ruby_source.encode("utf-8"), 6)
    return ruby_marshal.dumps([[1, "Main", compressed]])


def expected_files() -> dict[Path, bytes]:
    out: dict[Path, bytes] = {}
    tone = build_tone_wav()
    for version, ext in RGSS_VERSIONS:
        fixture = FIXTURES / f"rgss{version}"
        source_path = fixture / "scripts" / "main.rb"
        source = source_path.read_text(encoding="utf-8")
        out[fixture / "Data" / f"Scripts.{ext}"] = build_script_pack(source)
        out[fixture / "Audio" / "SE" / TONE_NAME] = tone
    return out


def matches_fixture(path: Path, expected: bytes) -> bool:
    actual = path.read_bytes()
    if actual == expected:
        return True
    # zlib and zlib-ng can encode the same script differently. Require the
    # exact Marshal envelope and a single complete stream with identical code.
    if path.stem != "Scripts":
        return False
    source = zlib.decompress(ruby_marshal.loads(expected)[0][2])
    try:
        compressed = ruby_marshal.loads(actual)[0][2]
        if not isinstance(compressed, bytes) or actual != ruby_marshal.dumps([[1, "Main", compressed]]):
            return False
        stream = zlib.decompressobj()
        decoded = stream.decompress(compressed, len(source) + 1)
    except (ValueError, IndexError, TypeError, zlib.error):
        return False
    return stream.eof and not stream.unused_data and decoded == source


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true", help="verify generated files without writing")
    args = parser.parse_args()

    files = expected_files()
    changed = 0
    for path, data in sorted(files.items()):
        rel = path.relative_to(FIXTURES)
        if args.check:
            if not path.is_file():
                print(f"MISSING {rel}")
                changed += 1
            elif not matches_fixture(path, data):
                print(f"STALE   {rel}")
                changed += 1
            else:
                print(f"OK      {rel} ({len(data)} bytes)")
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            print(f"WROTE   {rel} ({len(data)} bytes)")

    if args.check and changed:
        print(f"FIXTURE_BUILD_CHECK status=stale count={changed}")
        return 1
    if args.check:
        print(f"FIXTURE_BUILD_CHECK status=ok count={len(files)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
