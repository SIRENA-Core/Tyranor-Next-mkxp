#!/usr/bin/env python3
"""Verify all probe fixtures without requiring Ruby or Android tooling.

Checks:
  * RGSS1/2/3: Game.ini, Marshal 4.8 Scripts pack, zlib payload matches the
    committed scripts/main.rb, WAV tone parameters, and Tyranor scanner markers
    (Game.ini + data/*.rxdata|.rvdata|.rvdata2).
  * MV/MZ: scanner markers (index.html + js/rpg_core.js or js/rmmz_core.js)
    and valid minimal System.json.
  * EasyRPG: root RPG_RT.ldb + RPG_RT.lmt scan/migration placeholder pair.
"""

from __future__ import annotations

import json
import sys
import wave
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ruby_marshal  # noqa: E402

FIXTURES = Path(__file__).resolve().parent.parent / "fixtures"

RGSS_VERSIONS = (
    (1, "rxdata", "internal.rpgmxp", "RGSS1"),
    (2, "rvdata", "internal.rpgmvx", "RGSS2"),
    (3, "rvdata2", "internal.rpgmvxace", "RGSS3"),
)


class VerifyError(AssertionError):
    pass


def require(cond: bool, message: str) -> None:
    if not cond:
        raise VerifyError(message)


def parse_ini(path: Path) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    current = ""
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            current = line[1:-1].strip().lower()
            sections.setdefault(current, {})
            continue
        if "=" in line:
            key, value = line.split("=", 1)
            sections.setdefault(current, {})[key.strip().lower()] = value.strip()
    return sections


def verify_rgss(version: int, ext: str, alias: str, label: str) -> list[str]:
    root = FIXTURES / f"rgss{version}"
    out = [f"RGSS{version}"]
    ini = parse_ini(root / "Game.ini")
    game = ini.get("game", {})
    require(game.get("title") == f"Tyranor RGSS{version} Probe", f"{label}: bad Game.Title")
    scripts_rel = game.get("scripts", "")
    require(scripts_rel == f"Data/Scripts.{ext}", f"{label}: bad Game.Scripts {scripts_rel!r}")
    pack = root / scripts_rel
    require(pack.is_file(), f"{label}: missing {scripts_rel}")

    data = pack.read_bytes()
    parsed = ruby_marshal.loads(data)
    require(isinstance(parsed, list) and len(parsed) == 1, f"{label}: script pack root")
    entry = parsed[0]
    require(isinstance(entry, list) and len(entry) == 3, f"{label}: script entry shape")
    require(entry[0] == 1, f"{label}: script id")
    require(entry[1] == "Main", f"{label}: script name")
    require(isinstance(entry[2], bytes), f"{label}: compressed script must be binary")
    decoded = zlib.decompress(entry[2])
    source = (root / "scripts" / "main.rb").read_text(encoding="utf-8").encode("utf-8")
    require(decoded == source, f"{label}: Scripts pack is stale vs scripts/main.rb")
    text = decoded.decode("utf-8")
    require(all(ord(ch) < 128 for ch in text), f"{label}: fixture script should stay ASCII")
    require(f"RGSS{version}_PROBE" in text, f"{label}: missing milestone prefix")
    require("System.puts" in text, f"{label}: missing System.puts logging")

    # Tyranor EngineScanner markers: hasGameIni && data/*.<ext> -> RPGMAKER alias.
    require(pack.relative_to(root).as_posix().casefold() == f"data/scripts.{ext}",
            f"{label}: scanner data marker")
    out.append(f"pack={scripts_rel} bytes={len(data)} source_bytes={len(source)} alias={alias}")

    wav_path = root / "Audio" / "SE" / "probe_tone.wav"
    with wave.open(str(wav_path), "rb") as wav:
        require(wav.getnchannels() == 1, f"{label}: tone channels")
        require(wav.getsampwidth() == 2, f"{label}: tone sample width")
        require(wav.getframerate() == 22050, f"{label}: tone rate")
        require(wav.getnframes() == 6615, f"{label}: tone frames")
    out.append(f"tone={wav_path.relative_to(FIXTURES).as_posix()} bytes={wav_path.stat().st_size}")
    return out


def verify_web(engine: str, layout: str) -> list[str]:
    root = FIXTURES / engine
    if engine == "mv":
        index = root / "www" / "index.html"
        core = root / "www" / "js" / "rpg_core.js"
        system = root / "www" / "data" / "System.json"
    else:
        index = root / "index.html"
        core = root / "js" / "rmmz_core.js"
        system = root / "data" / "System.json"
    require(index.is_file(), f"{engine}: missing index.html")
    require(core.is_file(), f"{engine}: missing core marker {core.name}")
    require(system.is_file(), f"{engine}: missing data/System.json")
    data = json.loads(system.read_text(encoding="utf-8"))
    require(data.get("gameTitle") == f"Tyranor {engine.upper()} Probe", f"{engine}: System.gameTitle")
    require("NOT the proprietary" in core.read_text(encoding="utf-8"), f"{engine}: core stub marker")
    require("Tyranor" in index.read_text(encoding="utf-8"), f"{engine}: index page marker")
    return [
        f"{engine.upper()}",
        f"layout={layout} index={index.relative_to(FIXTURES).as_posix()} core={core.relative_to(FIXTURES).as_posix()}",
    ]


def verify_easyrpg() -> list[str]:
    root = FIXTURES / "easyrpg"
    ldb = root / "RPG_RT.ldb"
    lmt = root / "RPG_RT.lmt"
    ini = root / "RPG_RT.ini"
    require(ldb.is_file() and lmt.is_file(), "easyrpg: missing RPG_RT.ldb/lmt")
    require("TYRANOR_EASYRPG_PROBE_PLACEHOLDER" in ldb.read_text(encoding="utf-8"), "easyrpg: ldb marker")
    require("TYRANOR_EASYRPG_PROBE_PLACEHOLDER" in lmt.read_text(encoding="utf-8"), "easyrpg: lmt marker")
    require("Tyranor EasyRPG Probe" in ini.read_text(encoding="utf-8"), "easyrpg: ini title")
    return ["EASYRPG", "markers=RPG_RT.ldb+RPG_RT.lmt placeholder=scan-migration-only"]


def main() -> int:
    try:
        lines: list[str] = []
        for version, ext, alias, label in RGSS_VERSIONS:
            lines.extend(verify_rgss(version, ext, alias, label))
        lines.extend(verify_web("mv", "www/"))
        lines.extend(verify_web("mz", "root"))
        lines.extend(verify_easyrpg())
    except (VerifyError, OSError, ValueError, KeyError, zlib.error) as exc:
        print(f"FIXTURES_VERIFY status=error detail={exc}")
        return 1

    for line in lines:
        print("FIXTURES_VERIFY " + line)
    print(f"FIXTURES_VERIFY status=ok engines=RGSS1,RGSS2,RGSS3,MV,MZ,EASYRPG lines={len(lines)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
