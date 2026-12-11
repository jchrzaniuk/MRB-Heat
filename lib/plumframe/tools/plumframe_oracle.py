#!/usr/bin/env python3
"""Wyrocznia dla plumframe: dekoduje wejście przez PyPlumIO 0.7.11 i zapisuje JSON.

  .venv/bin/python lib/plumframe/tools/plumframe_oracle.py --update   # regeneruje tests/expected/
  .venv/bin/python lib/plumframe/tools/plumframe_oracle.py --check    # czy expected są aktualne
  .venv/bin/python lib/plumframe/tools/plumframe_oracle.py stream FILE.bin   # JSON na stdout
  .venv/bin/python lib/plumframe/tools/plumframe_oracle.py cases FIXTURE.json sensor|version|regdata_schema
  .venv/bin/python lib/plumframe/tools/plumframe_oracle.py cases FIXTURE.json regdata SCHEMA_FIXTURE.json

Przypadki są w tests/fixtures/cases.txt. Format wyjścia jest ten sam co w
`plumframe_dump` (C++); klucze pól = ATTR_* z PyPlumIO.

Ramkowanie strumienia i liczniki błędów daje tools/plum_sim.py::FrameParser
(niezależna implementacja, ta sama co w emulatorze). Zawartość ramek typu 53
i 192 dekoduje PyPlumIO. Wywołujemy struktury PyPlumIO po kolei na własnym
słowniku, żeby przy urwanym payloadzie zachować to, co PyPlumIO zdążył zapisać
(PyPlumIO sam rzuca wtedy FrameDataError i oddaje nic) — tak działa też
dekoder C++. Jeśli payload jest kompletny, wynik jest porównywany z
`frame.data` z PyPlumIO (kontrola, że ta ścieżka nie zmienia semantyki).

RegulatorData (typ 8) wymaga schematu. Wyrocznia podaje go prawdziwemu
`EcoMAX` z PyPlumIO tak jak robi to sterownik: schemat z odpowiedzi 213 trafia
do urządzenia (`dispatch`) tylko gdy ramka się zdekoduje i ma wpisy; ramka 8
jest dekodowana po `frame.assign_to(device)`. W strumieniu schemat pochodzi z
wcześniejszej ramki 213, więc RegulatorData przed pierwszym schematem nie ma
wartości. W przypadkach "cases" schemat jest polem `schema` (surowy payload).

Rozbieżność znana: PyPlumIO liczy rozmiar String jako len(str)+1 po dekodowaniu
UTF-8 z zamianą błędnych bajtów, więc przy bajtach >= 0x80 w napisie odczyt jest
błędny (za krótki). C++ przeskakuje bajty do zera. Takie przypadki wyrocznia
pomija (wyjątek Diverges), pozostałe napisy ASCII są równoważne.
"""
from __future__ import annotations

import argparse
import asyncio
import dataclasses
import enum
import importlib.metadata
import json
import math
import random
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
LIB = HERE.parent
REPO = LIB.parents[1]
sys.path.insert(0, str(REPO / "tools"))

PYPLUMIO_VERSION = "0.7.11"
FORMAT = "plumframe-oracle-1"
MUTATIONS_PER_VECTOR = 40
PREFIX_STRIDE_OTHERS = 4  # pierwszy wektor: obcięcia na każdej długości, pozostałe co 4
SEED = 20261206

try:
    _ver = importlib.metadata.version("PyPlumIO")
except importlib.metadata.PackageNotFoundError:
    sys.exit("brak PyPlumIO; uruchom przez .venv/bin/python")
if _ver != PYPLUMIO_VERSION:
    sys.exit(f"wyrocznia wymaga PyPlumIO {PYPLUMIO_VERSION}, jest {_ver}")

import plum_sim  # noqa: E402  (tools/plum_sim.py, tylko czytany)
from pyplumio.const import FrameType  # noqa: E402
from pyplumio.data_types import (  # noqa: E402
    DATA_TYPES, BitArray, Double, Float, IPv4, IPv6, String, Undefined)
from pyplumio.devices.ecomax import EcoMAX  # noqa: E402
from pyplumio.frames.messages import RegulatorDataMessage, SensorDataMessage  # noqa: E402
from pyplumio.frames.responses import ProgramVersionResponse, RegulatorDataSchemaResponse  # noqa: E402
from pyplumio.structures.frame_versions import FrameVersionsStructure  # noqa: E402
from pyplumio.structures.network_info import NetworkInfo  # noqa: E402
from pyplumio.structures.regulator_data import ATTR_REGDATA, REGDATA_VERSION, RegulatorDataStructure  # noqa: E402
from pyplumio.structures.regulator_data_schema import ATTR_REGDATA_SCHEMA  # noqa: E402

SENSOR, VERSION, REGDATA, SCHEMA = 53, 192, 8, 213
DECODE_ERRORS = (struct.error, IndexError, OSError, ValueError)  # OSError/ValueError: IPv4/IPv6
GEN_REGDATA_SCHEMAS = 60  # losowe schematy z payloadami (wszystkie typy)


# ─── Normalizacja wartości PyPlumIO do JSON ─────────────────────────────────

def norm(v):
    if isinstance(v, bool) or v is None or isinstance(v, str):
        return v
    if isinstance(v, enum.IntEnum):
        return int(v)
    if isinstance(v, int):
        return v
    if isinstance(v, float):
        if math.isnan(v):
            return "nan"
        if math.isinf(v):
            return "inf" if v > 0 else "-inf"
        return v
    if isinstance(v, (bytes, bytearray)):
        return bytes(v).hex()
    if dataclasses.is_dataclass(v):
        return {f.name: norm(getattr(v, f.name)) for f in dataclasses.fields(v)}
    if isinstance(v, dict):
        return {str(int(k) if isinstance(k, int) else k): norm(x) for k, x in v.items()}
    raise TypeError(f"nieobsługiwany typ {type(v)}")


def decode_partial(frame_type: int, payload: bytes) -> dict:
    """{'complete': bool, 'sensors'|'version': {...}} jak plumframe_dump."""
    cls = SensorDataMessage if frame_type == SENSOR else ProgramVersionResponse
    frame = cls(message=payload)
    data: dict = {}
    offset = 0
    complete = True
    try:
        for structure in frame._structures:
            structure.decode(payload, data, offset)
            offset = structure.offset
    except (struct.error, IndexError):
        complete = False
    if complete:
        expected = {"sensors": data} if frame_type == SENSOR else data
        assert frame.data == expected, "ścieżka częściowa różni się od frame.data"
    else:
        try:
            frame.data
        except Exception as e:  # FrameDataError
            assert type(e).__name__ == "FrameDataError", e
        else:
            raise AssertionError("PyPlumIO nie zgłosił błędu dla urwanego payloadu")
    out = {"complete": complete}
    if frame_type == SENSOR:
        out["sensors"] = norm(data)
    elif "version" in data:
        out["version"] = norm(data["version"])
    return out


class Diverges(Exception):
    """Przypadek, w którym PyPlumIO ma znany błąd (patrz docstring modułu)."""


class Device:
    """Prawdziwy EcoMAX z PyPlumIO; schemat podajemy jak robi to jego pętla zdarzeń."""

    def __init__(self):
        self.loop = asyncio.new_event_loop()
        self.ecomax = EcoMAX(asyncio.Queue(), NetworkInfo())

    def feed_schema(self, payload: bytes) -> bool:
        """Zwraca true, gdy schemat został przyjęty (ramka dekoduje się i ma wpisy)."""
        frame = RegulatorDataSchemaResponse(message=payload)
        try:
            data = frame.data
        except Exception as e:  # FrameDataError, IndexError przy typie >= 17 jest opakowany
            assert type(e).__name__ == "FrameDataError", e
            return False
        for name, value in data.items():
            self.loop.run_until_complete(self.ecomax.dispatch(name, value))
        return ATTR_REGDATA_SCHEMA in data

    def close(self):
        self.loop.close()


def decode_schema_partial(payload: bytes) -> dict:
    frame = RegulatorDataSchemaResponse(message=payload)
    try:
        data = frame.data
    except Exception as e:
        assert type(e).__name__ == "FrameDataError", e
        return {"complete": False}
    out = {"complete": True}
    if ATTR_REGDATA_SCHEMA in data:
        out["regdata_schema"] = [[pid, type(dt).__name__] for pid, dt in data[ATTR_REGDATA_SCHEMA]]
    return out


def norm_regvalue(dt, v):
    if isinstance(dt, (String, IPv4, IPv6)):
        return "~unhandled"
    if isinstance(dt, Undefined):
        return None
    if isinstance(v, int) and not isinstance(v, bool) and abs(v) > 2 ** 53:
        return str(v)
    return norm(v)


def decode_regdata_partial(payload: bytes, device: Device) -> dict:
    """Jak RegulatorDataStructure.decode, ale zachowuje prefiks wartości przy urwaniu."""
    frame = RegulatorDataMessage(message=payload)
    frame.assign_to(device.ecomax)
    structure = RegulatorDataStructure(frame)
    data: dict = {}
    result: dict = {}
    complete = True
    try:
        offset = 2
        version = f"{payload[offset + 1]}.{payload[offset]}"
        result["version"] = version
        structure._offset = offset
        if version == REGDATA_VERSION:
            fvs = FrameVersionsStructure(frame)
            fvs.decode(payload, data, structure._offset + 2)
            structure._offset = fvs.offset
            result["frame_versions"] = norm(data["frame_versions"])
            schema = device.ecomax.get_nowait(ATTR_REGDATA_SCHEMA, [])
            if schema:
                structure._bitarray_index = 0
                raw = data[ATTR_REGDATA] = {}
                shown = result["regdata"] = {}
                for param_id, data_type in schema:
                    raw[param_id] = structure._unpack_regulator_data(payload, data_type)
                    if isinstance(data_type, String) and not raw[param_id].isascii():
                        raise Diverges
                    shown[str(param_id)] = norm_regvalue(data_type, raw[param_id])
    except DECODE_ERRORS:
        complete = False
    if complete:
        assert frame.data == data, "ścieżka częściowa różni się od frame.data"
    else:
        try:
            frame.data
        except Exception:
            pass
        else:
            raise AssertionError("PyPlumIO nie zgłosił błędu dla urwanego payloadu")
    return {"complete": complete, **result}


# ─── Przypadki "cases" (wektory) ────────────────────────────────────────────

def load_vectors(path: Path) -> list[tuple[str, bytes]]:
    entries = json.loads(path.read_text())
    return [(e["id"], bytes.fromhex("".join(e["message"]["items"]))) for e in entries]


def mutate(rng: random.Random, payload: bytes) -> bytes:
    b = bytearray(payload)
    for _ in range(rng.choice((1, 1, 2, 3))):
        op = rng.random()
        if op < 0.7 and b:
            b[rng.randrange(len(b))] = rng.choice((0x00, 0x01, 0x02, 0x7F, 0xFF, rng.randrange(256)))
        elif op < 0.85 and b:
            del b[rng.randrange(len(b)):]
        else:
            b += bytes(rng.randrange(256) for _ in range(rng.randrange(1, 12)))
    return bytes(b)


def random_schema(rng: random.Random) -> bytes:
    n = rng.randrange(1, 13)
    blocks = b"".join(bytes([rng.randrange(len(DATA_TYPES))]) + struct.pack("<H", rng.randrange(0, 3000))
                      for _ in range(n))
    return struct.pack("<H", n) + blocks


def random_regdata_payload(rng: random.Random) -> bytes:
    """Wersja 1.0, 0-2 wpisy frame_versions, reszta losowa (napisy dostają zera)."""
    fv = b"".join(bytes([rng.randrange(256)]) + struct.pack("<H", rng.randrange(65536))
                  for _ in range(rng.randrange(0, 3)))
    head = bytes([rng.randrange(256), rng.randrange(256), 0, 1]) + bytes([len(fv) // 3]) + fv
    body = bytes(rng.choice((0, 0, rng.randrange(0x80), rng.randrange(256))) for _ in range(rng.randrange(0, 90)))
    return head + body


def build_cases(path: Path, kind: str, schema_path: Path | None = None) -> list[dict]:
    rng = random.Random(SEED)
    cases = []
    schema_payload = b""

    def add(cid: str, payload: bytes, schema: bytes | None = None):
        extra = {}
        try:
            if kind == "regdata_schema":
                res = decode_schema_partial(payload)
            elif kind == "regdata":
                dev = Device()
                if schema:
                    dev.feed_schema(schema)
                try:
                    res = decode_regdata_partial(payload, dev)
                finally:
                    dev.close()
                extra = {"schema": (schema or b"").hex()}
            else:
                res = decode_partial(SENSOR if kind == "sensor" else VERSION, payload)
        except Diverges:
            return
        cases.append({"id": cid, "kind": kind, "payload": payload.hex(), **extra, **res})

    if kind == "regdata":
        schemas = load_vectors(schema_path)
        schema_payload = next(p for i, p in schemas if i == "EM350P2_data_schema")

    for vi, (vid, payload) in enumerate(load_vectors(path)):
        if kind == "regdata":
            add(vid, payload, schema_payload)
            add(f"{vid}/noschema", payload, None)
            for n in range(0, len(payload), 1 if vi == 0 else PREFIX_STRIDE_OTHERS):
                add(f"{vid}/prefix/{n}", payload[:n], schema_payload)
            add(f"{vid}/trailing", payload + b"\x00\x01\x02", schema_payload)
            for k in range(MUTATIONS_PER_VECTOR):
                add(f"{vid}/mut/{k}", mutate(rng, payload), schema_payload)
            for k in range(MUTATIONS_PER_VECTOR):  # zmutowany schemat dla niezmienionego payloadu
                add(f"{vid}/schema_mut/{k}", payload, mutate(rng, schema_payload))
            continue
        add(vid, payload)
        for n in range(0, len(payload), 1 if vi == 0 else PREFIX_STRIDE_OTHERS):
            add(f"{vid}/prefix/{n}", payload[:n])
        add(f"{vid}/trailing", payload + b"\x00\x01\x02")
        for k in range(MUTATIONS_PER_VECTOR):
            add(f"{vid}/mut/{k}", mutate(rng, payload))

    if kind == "regdata":
        # losowe schematy ze wszystkimi typami + losowe payloady, każdy z obcięciami
        for g in range(GEN_REGDATA_SCHEMAS):
            sch = random_schema(rng)
            body = random_regdata_payload(rng)
            add(f"gen/{g}", body, sch)
            for n in (0, 1, 4, 5, len(body) // 2, len(body) - 1):
                if 0 <= n < len(body):
                    add(f"gen/{g}/prefix/{n}", body[:n], sch)
            add(f"gen/{g}/mut", mutate(rng, body), sch)
    if kind == "regdata_schema":
        for g in range(GEN_REGDATA_SCHEMAS):
            sch = random_schema(rng)
            add(f"gen/{g}", sch)
            add(f"gen/{g}/trailing", sch + b"\x07\x00")
            for n in range(0, len(sch), 3):
                add(f"gen/{g}/prefix/{n}", sch[:n])
            add(f"gen/{g}/mut", mutate(rng, sch))
        add("bad_type_17", struct.pack("<H", 1) + bytes([17, 1, 0]))
        add("count_ffff", struct.pack("<H", 0xFFFF) + bytes(9))
    return cases


# ─── Strumień ───────────────────────────────────────────────────────────────

def classify(text: str) -> str:
    if text.startswith("bajty poza"):
        return "junk"
    if text.startswith("zły rozmiar"):
        return "len"
    if text.startswith("brak znaku końca"):
        return "end"
    if text.startswith("zła suma"):
        return "crc"
    raise ValueError(f"nieznany błąd plum_sim: {text}")


def build_stream(path: Path) -> dict:
    parser = plum_sim.FrameParser()
    items = parser.feed(path.read_bytes(), 0.0)
    counts = {"crc": 0, "end": 0, "len": 0, "junk": 0}
    junk_bytes = 0
    events, frames, decoded, decoded_index = [], [], [], {}
    device = Device()
    schema_hex = ""
    for it in items:
        if isinstance(it, plum_sim.Frame):
            events.append(["ok", 0])  # długość uzupełniona niżej
            payload = it.payload
            try:
                name = FrameType(it.frame_type).name
            except ValueError:
                name = None
            fr = {"type": it.frame_type, "name": name, "recipient": it.recipient,
                  "sender": it.sender, "sender_type": it.sender_type,
                  "econet_version": it.version, "payload_len": len(payload), "decoded": None}
            events[-1][1] = len(payload) + 10
            if it.frame_type in (SENSOR, VERSION, REGDATA, SCHEMA):
                key = (it.frame_type, payload, schema_hex if it.frame_type == REGDATA else "")
                if key not in decoded_index:
                    decoded_index[key] = len(decoded)
                    if it.frame_type == REGDATA:
                        entry = {**decode_regdata_partial(payload, device), "schema": schema_hex}
                    elif it.frame_type == SCHEMA:
                        entry = decode_schema_partial(payload)
                    else:
                        entry = decode_partial(it.frame_type, payload)
                    decoded.append({"type": it.frame_type, **entry})
                fr["decoded"] = decoded_index[key]
                if it.frame_type == SCHEMA and device.feed_schema(payload):
                    schema_hex = payload.hex()
            frames.append(fr)
        else:
            text, raw = it
            kind = classify(text)
            counts[kind] += 1
            if kind == "junk":
                junk_bytes += len(raw)
            events.append([kind, len(raw)])
    device.close()
    ok = len(frames)
    assert parser.errors == sum(counts.values())
    return {"stats": {"frames_ok": ok, "errors": parser.errors, "crc": counts["crc"],
                      "end": counts["end"], "len": counts["len"], "junk": counts["junk"],
                      "junk_bytes": junk_bytes},
            "events": events, "frames": frames, "decoded": decoded}


# ─── Zapis i manifest ───────────────────────────────────────────────────────

def dumps(o) -> str:
    return json.dumps(o, sort_keys=True, separators=(",", ":"), ensure_ascii=True)


def render_cases(cases: list[dict]) -> str:
    body = ",\n".join(dumps(c) for c in cases)
    return f'{{"format":"{FORMAT}","pyplumio":"{PYPLUMIO_VERSION}","cases":[\n{body}]}}\n'


def render_stream(doc: dict) -> str:
    return (f'{{"format":"{FORMAT}","pyplumio":"{PYPLUMIO_VERSION}",\n'
            f'"stats":{dumps(doc["stats"])},\n'
            f'"events":{dumps(doc["events"])},\n'
            f'"frames":[\n' + ",\n".join(dumps(f) for f in doc["frames"]) + '],\n'
            f'"decoded":[\n' + ",\n".join(dumps(d) for d in doc["decoded"]) + ']}\n')


def manifest() -> list[tuple[str, str, str, str | None, str | None]]:
    rows = []
    for line in (LIB / "tests/fixtures/cases.txt").read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        p = line.split()
        rows.append((p[0], p[1], p[2], p[3] if len(p) > 3 else None, p[4] if len(p) > 4 else None))
    return rows


def render_case(kind: str, input_rel: str, extra: str | None, schema_rel: str | None = None) -> str:
    path = LIB / "tests" / input_rel
    if kind == "stream":
        return render_stream(build_stream(path))
    if kind == "cases" and extra:
        schema = LIB / "tests" / schema_rel if schema_rel else None
        return render_cases(build_cases(path, extra, schema))
    raise SystemExit(f"nieznany rodzaj przypadku: {kind}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--update", action="store_true", help="zapisz tests/expected/")
    ap.add_argument("--check", action="store_true", help="porównaj tests/expected/ z wyrocznią")
    ap.add_argument("cmd", nargs="?", choices=("stream", "cases"))
    ap.add_argument("args", nargs="*")
    a = ap.parse_args()
    outdir = LIB / "tests/expected"
    if a.update or a.check:
        stale = []
        for kind, name, inp, extra, schema in manifest():
            text = render_case(kind, inp, extra, schema)
            target = outdir / f"{name}.expected.json"
            if a.update:
                outdir.mkdir(exist_ok=True)
                target.write_text(text)
                print(f"zapisano {target.relative_to(LIB)} ({len(text)} B)")
            elif not target.exists() or target.read_text() != text:
                stale.append(name)
        if a.check:
            if stale:
                print("NIEAKTUALNE expected: " + ", ".join(stale) +
                      "\nuruchom: plumframe_oracle.py --update", file=sys.stderr)
                return 1
            print(f"expected aktualne ({len(manifest())} plików)")
        return 0
    if a.cmd == "stream" and len(a.args) == 1:
        sys.stdout.write(render_stream(build_stream(Path(a.args[0]))))
        return 0
    if a.cmd == "cases" and len(a.args) in (2, 3):
        schema = Path(a.args[2]) if len(a.args) == 3 else None
        sys.stdout.write(render_cases(build_cases(Path(a.args[0]), a.args[1], schema)))
        return 0
    ap.error("podaj --update, --check, stream FILE albo cases FIXTURE RODZAJ [SCHEMAT]")


if __name__ == "__main__":
    sys.exit(main())
