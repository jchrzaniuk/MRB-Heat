#!/usr/bin/env python3
"""Wyrocznia dla atmosframe: ramkuje strumień przez py-atmos-serial 61c5e27 i zapisuje JSON.

  .venv/bin/python lib/atmosframe/tools/atmosframe_oracle.py --update   # regeneruje tests/expected/
  .venv/bin/python lib/atmosframe/tools/atmosframe_oracle.py --check    # czy expected i fixture są aktualne
  .venv/bin/python lib/atmosframe/tools/atmosframe_oracle.py stream FILE.bin    # JSON na stdout
  .venv/bin/python lib/atmosframe/tools/atmosframe_oracle.py summary FILE.bin

Przypadki są w tests/fixtures/cases.txt. Format wyjścia jest ten sam co w `atmosframe_dump`
(C++). Źródło prawdy: pyatmos_serial.protocol.frame.parse_buffer (FrameParser).
  stream:  frames = [[sekwencja, rodzaj, adres, payload hex], ...], discarded_bytes,
           crc_failures, truncated_tail (hex)
  telemetry: dla każdej poprawnej ramki (indeks od 0) obserwacje TelemetryPipeline.decode jako
           teksty "klucz|kanał|wartość|adres" (kanał 0 = brak, liczby %.2f, flagi true/false,
           zegar "rtc|0|pola|adres"), tylko ramki z obserwacjami; plus liczniki, by_key i
           events_sha256 (sha256 linii "INDEKS OBSERWACJA\\n"). Pomijane: device_identify
           (identyfikacja urządzeń nie jest portowana do C++). telemetry-summary: bez listy.
  summary: te same liczniki + frames (liczba), by_kind, by_address (hex 6 cyfr) i
           frames_sha256 = sha256 linii "SEQ KIND ADRES PAYLOAD\\n" (hex, małe litery,
           SEQ i KIND jako jedna cyfra szesnastkowa) dla kolejnych ramek.
Przypadek "summary" z brakującym plikiem (zrzut poza repo) jest pomijany z komunikatem.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.metadata
import json
import os
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
LIB = HERE.parent
sys.path.insert(0, str(HERE))

ORACLE_COMMIT = "61c5e27"
FORMAT = "atmosframe-oracle-1"

try:
    from pyatmos_serial.protocol.frame import parse_buffer
except ImportError:
    sys.exit("brak pyatmos_serial; uruchom przez .venv/bin/python")
_dist = importlib.metadata.distribution("py-atmos-serial")
_url = _dist.read_text("direct_url.json") or ""
if ORACLE_COMMIT not in _url:
    sys.exit(f"wyrocznia wymaga py-atmos-serial w commicie {ORACLE_COMMIT}; direct_url: {_url!r}")

import atmosframe_fixture_gen  # noqa: E402


def _report(path: Path):
    return parse_buffer(path.read_bytes())


def _base(rep) -> dict:
    return {"crc_failures": rep.crc_failures, "discarded_bytes": rep.discarded_bytes,
            "truncated_tail": rep.truncated_tail.hex()}


def build_stream(path: Path) -> dict:
    rep = _report(path)
    doc = _base(rep)
    doc["frames"] = [[f.sequence, f.kind, f.address, f.payload.hex()] for f in rep.frames]
    return doc


def build_summary(path: Path) -> dict:
    rep = _report(path)
    doc = _base(rep)
    sha = hashlib.sha256()
    for f in rep.frames:
        sha.update(f"{f.sequence:x} {f.kind:x} {f.address:06x} {f.payload.hex()}\n".encode())
    doc["frames"] = len(rep.frames)
    doc["by_kind"] = {str(k): n for k, n in sorted(Counter(f.kind for f in rep.frames).items())}
    doc["by_address"] = {f"{a:06x}": n for a, n in sorted(Counter(f.address for f in rep.frames).items())}
    doc["frames_sha256"] = sha.hexdigest()
    return doc


def _obs_text(o) -> str:
    if o.key == "rtc":
        v = o.value
        value = ("flags={flags},hour={hour},minute={minute},second={second},day={day},"
                 "month={month},year={year},weekday={weekday}".format(**v))
    elif isinstance(o.value, bool):
        value = "true" if o.value else "false"
    else:
        value = f"{o.value:.2f}"
    return f"{o.key}|{o.channel or 0}|{value}|{o.source_address:06x}"


def build_telemetry(path: Path, full: bool) -> dict:
    from pyatmos_serial.telemetry import TelemetryPipeline

    rep = _report(path)
    pipe = TelemetryPipeline()
    rows, by_key, sha, total = [], Counter(), hashlib.sha256(), 0
    for idx, frame in enumerate(rep.frames):
        batch = pipe.decode(frame, now=0.0)
        texts = []
        for o in batch.observations:
            if o.key == "device_identify":
                continue
            texts.append(_obs_text(o))
            by_key[o.key] += 1
            sha.update(f"{idx} {texts[-1]}\n".encode())
        if texts:
            rows.append([idx, texts])
            total += len(texts)
    doc = {"frames": len(rep.frames), "observations": total, "frames_with_observations": len(rows),
           "by_key": dict(sorted(by_key.items())), "events_sha256": sha.hexdigest()}
    if full:
        doc["events"] = rows
    return doc


def render_telemetry(doc: dict) -> str:
    events = doc.pop("events", None)
    head = dumps(doc)[:-1]
    tail = "" if events is None else ',\n"events":[\n' + ",\n".join(dumps(r) for r in events) + "]"
    return (f'{{"format":"{FORMAT}","oracle":"py-atmos-serial {ORACLE_COMMIT}",\n' + head[1:] + tail + "}\n")


def dumps(o) -> str:
    return json.dumps(o, sort_keys=True, separators=(",", ":"), ensure_ascii=True)


def render_stream(doc: dict) -> str:
    frames = doc.pop("frames")
    head = dumps(doc)[:-1]  # bez końcowego }
    return (f'{{"format":"{FORMAT}","oracle":"py-atmos-serial {ORACLE_COMMIT}",\n'
            + head[1:] + ',\n"frames":[\n' + ",\n".join(dumps(f) for f in frames) + "]}\n")


def render_summary(doc: dict) -> str:
    return (f'{{"format":"{FORMAT}","oracle":"py-atmos-serial {ORACLE_COMMIT}",\n'
            + dumps(doc)[1:] + "\n")


def manifest() -> list[tuple[str, str, str]]:
    rows = []
    for line in (LIB / "tests/fixtures/cases.txt").read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        p = line.split()
        rows.append((p[0], p[1], p[2]))
    return rows


def render_case(kind: str, input_rel: str) -> str | None:
    if input_rel == "@DROP@":
        drop = os.environ.get("ATMOSFRAME_DROP", "")
        if not drop:
            print("pomijam zrzut: brak zmiennej ATMOSFRAME_DROP", file=sys.stderr)
            return None
        input_rel = drop
    path = (LIB / "tests" / input_rel).resolve()
    if not path.exists():
        if kind.endswith("summary"):
            print(f"pomijam {input_rel}: brak pliku (zrzut poza repo)", file=sys.stderr)
            return None
        raise SystemExit(f"brak pliku {path}")
    if kind == "stream":
        return render_stream(build_stream(path))
    if kind == "summary":
        return render_summary(build_summary(path))
    if kind in ("telemetry", "telemetry-summary"):
        return render_telemetry(build_telemetry(path, kind == "telemetry"))
    raise SystemExit(f"nieznany rodzaj przypadku: {kind}")


def _cli(cmd: str, path: Path) -> str:
    if cmd == "stream":
        return render_stream(build_stream(path))
    if cmd == "summary":
        return render_summary(build_summary(path))
    return render_telemetry(build_telemetry(path, cmd == "telemetry"))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--update", action="store_true", help="zapisz tests/expected/")
    ap.add_argument("--check", action="store_true", help="porównaj tests/expected/ z wyrocznią")
    ap.add_argument("cmd", nargs="?", choices=("stream", "summary", "telemetry", "telemetry-summary"))
    ap.add_argument("args", nargs="*")
    a = ap.parse_args()
    outdir = LIB / "tests/expected"
    if a.update or a.check:
        stale, checked = [], 0
        if a.check and atmosframe_fixture_gen.main_check() != 0:
            stale.append("fixtures (synthetic.bin, telemetry.bin)")
        for kind, name, inp in manifest():
            text = render_case(kind, inp)
            if text is None:
                continue
            checked += 1
            target = outdir / f"{name}.expected.json"
            if a.update:
                outdir.mkdir(exist_ok=True)
                target.write_text(text)
                print(f"zapisano {target.relative_to(LIB)} ({len(text)} B)")
            elif not target.exists() or target.read_text() != text:
                stale.append(name)
        if a.check:
            if stale:
                print("NIEAKTUALNE: " + ", ".join(stale) +
                      "\nuruchom: atmosframe_fixture_gen.py i atmosframe_oracle.py --update", file=sys.stderr)
                return 1
            print(f"expected aktualne ({checked} plików)")
        return 0
    if a.cmd and len(a.args) == 1:
        sys.stdout.write(_cli(a.cmd, Path(a.args[0])))
        return 0
    ap.error("podaj --update, --check, stream FILE albo summary FILE")


if __name__ == "__main__":
    sys.exit(main())
