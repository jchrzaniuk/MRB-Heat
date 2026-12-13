#!/usr/bin/env python3
"""Testy emulatora Modbus (tools/modbus_sim.py), mapy tools/maps/gree-versati3.json
i spójności pakietu esphome/packages/devices/gree-versati.yaml z mapą.

Stdlib. Testy pakietu YAML wymagają PyYAML (system python3 go nie ma; ma go
.venv-esphome/bin/python), bez niego są pomijane. Emulator i mapa są testowane zawsze.
"""

from __future__ import annotations

import re
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import modbus_sim as ms  # noqa: E402

try:
    import yaml
except ImportError:  # pragma: no cover
    yaml = None

PACKAGE = HERE.parent / "esphome" / "packages" / "devices" / "gree-versati.yaml"
SLAVE = 7


def req(fc: int, start: int, count: int, addr: int = SLAVE) -> bytes:
    return ms.with_crc(bytes((addr, fc)) + start.to_bytes(2, "big") + count.to_bytes(2, "big"))


def new_slave(**kw) -> ms.ModbusSlave:
    return ms.ModbusSlave(ms.ModbusMap.load(), SLAVE, **kw)


def words(resp: bytes) -> list[int]:
    assert ms.crc_ok(resp) and resp[2] == len(resp) - 5, resp.hex()
    return [int.from_bytes(resp[3 + i:5 + i], "big") for i in range(0, resp[2], 2)]


class CrcTests(unittest.TestCase):
    # Wektory: przykłady z dokumentacji Gree (policzone, zgadzają się z CRC) i standardowe.
    VECTORS = [
        ("0A 01 00 05 00 0A", "AD 77"),
        ("0A 03 00 01 00 02", "94 B0"),
        ("0A 01 02 AA 02", "E3 5C"),
        ("0A 03 04 AA 55 55 AA", "CE 14"),
        ("0A 83 03", "70 F3"),
        ("0A 10 00 02 00 03 06 00 12 00 23 00 34", "15 DF"),
        ("01 03 00 00 00 01", "84 0A"),
        ("01 04 00 00 00 0A", "70 0D"),
    ]

    def test_vectors(self):
        for body, crc in self.VECTORS:
            self.assertEqual(ms.with_crc(bytes.fromhex(body)), bytes.fromhex(body + " " + crc), body)

    def test_empty_and_check(self):
        self.assertEqual(ms.crc16(b""), 0xFFFF)
        self.assertTrue(ms.crc_ok(bytes.fromhex("01 03 00 00 00 01 84 0A")))
        self.assertFalse(ms.crc_ok(bytes.fromhex("01 03 00 00 00 01 84 0B")))
        self.assertFalse(ms.crc_ok(b"\x01\x03"))


class MapTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.m = ms.ModbusMap.load()

    def test_basic_shape(self):
        self.assertGreaterEqual(len(self.m.entries), 25)
        self.assertLessEqual(len(self.m.entries), 45)
        keys = [e["key"] for e in self.m.entries]
        self.assertEqual(len(keys), len(set(keys)))
        self.assertEqual(self.m.data["serial"], {"baud": 9600, "data_bits": 8, "parity": "N", "stop_bits": 1})
        self.assertEqual(self.m.slave_forbidden, (0, 126))
        self.assertNotIn(self.m.slave_default, self.m.slave_forbidden)

    def test_entries_are_read_only_and_in_range(self):
        for e in self.m.entries:
            self.assertIn(e["fc"], (1, 3), e["key"])       # mapa Gree: tylko FC01 i FC03
            lo, hi = self.m.ranges[ms.READ_KINDS[e["fc"]]]
            self.assertTrue(lo <= e["address"] <= hi, e["key"])
            self.assertTrue(12 <= e["pdf_page"] <= 23, e["key"])
            self.assertEqual(e["type"] == "bit", e["fc"] == 1, e["key"])
            self.assertTrue(e["name_pl"], e["key"])
            raw = self.m.raw(e)                              # nie rzuca: wartość mieści się w typie
            if "enum" in e:
                self.assertIn(str(raw), e["enum"], e["key"])

    def test_negative_temperature_encoding(self):
        e = self.m.entry("t_outdoor")
        self.assertEqual(self.m.physical(e), -3.0)
        self.assertEqual(self.m.raw(e), 0xFFFD)

    def test_power_limit_scale(self):
        e = self.m.entry("set_power_limit")
        self.assertEqual((e["scale"], e["unit"], self.m.raw(e)), (0.1, "kW", 30))


class SlaveTests(unittest.TestCase):
    def setUp(self):
        self.s = new_slave()
        self.m = self.s.map

    def test_fc03_known_registers(self):
        resp = self.s.handle(req(3, 117, 3))                # stan, zewnętrzna, tłoczenie
        self.assertEqual(resp[:3], bytes((SLAVE, 3, 6)))
        self.assertEqual(words(resp), [2, 0xFFFD, 62])
        self.assertEqual(self.s.violations, 0)

    def test_fc03_reserved_inside_range_is_zero(self):
        self.assertEqual(words(self.s.handle(req(3, 138, 4))), [0, 0, 0, 0])

    def test_fc03_max_count_and_limit(self):
        self.assertEqual(len(words(self.s.handle(req(3, 0, 127)))), 127)
        self.assertEqual(self.s.handle(req(3, 0, 128))[1:3], bytes((0x83, 0x03)))

    def test_fc01_bits_lsb_first(self):
        # 80 sprężarka=1, 81 wentylator=1, 82 =0, 83 zawór=0, 84..87 = 0
        resp = self.s.handle(req(1, 80, 8))
        self.assertEqual(resp[:4], bytes((SLAVE, 1, 1, 0b00000011)))
        self.assertTrue(ms.crc_ok(resp))
        # 10 bitów od 80 -> 2 bajty, nieużywane bity wyzerowane
        resp = self.s.handle(req(1, 80, 10))
        self.assertEqual(resp[2:5], bytes((2, 0b00000011, 0)))

    def test_fc01_across_gap_bits(self):
        resp = self.s.handle(req(1, 169, 7))                # 169..175: 0,1,0,0,0,0,1 (przepływ, pompa)
        self.assertEqual(resp[3], 0b1000010)

    def test_unknown_address_exception(self):
        for fc, start, count in ((3, 160, 10), (3, 167, 1), (3, 500, 1), (1, 195, 10), (1, 200, 1)):
            resp = self.s.handle(req(fc, start, count))
            self.assertEqual(resp[:3], bytes((SLAVE, fc | 0x80, 0x02)), (fc, start))
            self.assertTrue(ms.crc_ok(resp))
        self.assertEqual(self.s.violations, 0)

    def test_oob_exception_configurable_like_pdf_example(self):
        s = new_slave(oob_exception=0x03)
        self.assertEqual(s.handle(req(3, 500, 1))[2], 0x03)

    def test_zero_count_exception(self):
        self.assertEqual(self.s.handle(req(3, 117, 0))[1:3], bytes((0x83, 0x03)))
        self.assertEqual(self.s.handle(req(1, 80, 0))[1:3], bytes((0x81, 0x03)))

    def test_unsupported_read_functions_illegal_function(self):
        # mapa Gree nie ma input registers ani discrete inputs
        for fc in (2, 4, 0x2B):
            self.assertEqual(self.s.handle(req(fc, 0, 1))[1:3], bytes((fc | 0x80, 0x01)), fc)

    def test_writes_get_exception_and_are_counted(self):
        frames = [
            req(5, 80, 0xFF00),                                                    # FC05
            req(6, 2, 1),                                                          # FC06
            ms.with_crc(bytes((SLAVE, 0x0F, 0, 6, 0, 11, 2, 0xFF, 0x07))),         # FC0F
            ms.with_crc(bytes((SLAVE, 0x10, 0, 2, 0, 3, 6, 0, 0x12, 0, 0x23, 0, 0x34))),  # FC10
        ]
        for i, f in enumerate(frames, 1):
            resp = self.s.handle(f)
            self.assertEqual(resp[0], SLAVE)
            self.assertEqual(resp[1], f[1] | 0x80)
            self.assertEqual(resp[2], 0x01)
            self.assertTrue(ms.crc_ok(resp))
            self.assertEqual(self.s.violations, i)
        self.assertEqual([fc for fc, _ in self.s.violation_log], [5, 6, 15, 16])

    def test_write_broadcast_counted_without_reply(self):
        self.assertIsNone(self.s.handle(req(6, 2, 1, addr=0)))
        self.assertEqual(self.s.violations, 1)

    def test_write_to_other_slave_or_bad_crc_not_counted(self):
        self.assertIsNone(self.s.handle(req(6, 2, 1, addr=SLAVE + 1)))
        bad = bytearray(req(6, 2, 1))
        bad[-1] ^= 0xFF
        self.assertIsNone(self.s.handle(bytes(bad)))
        self.assertEqual(self.s.violations, 0)

    def test_bad_crc_ignored(self):
        f = bytearray(req(3, 117, 1))
        f[-2] ^= 0x01
        self.assertIsNone(self.s.handle(bytes(f)))
        self.assertIsNone(self.s.handle(b""))
        self.assertIsNone(self.s.handle(b"\x07\x03"))
        self.assertEqual(self.s.ignored, 3)

    def test_other_address_ignored(self):
        self.assertIsNone(self.s.handle(req(3, 117, 1, addr=SLAVE + 1)))
        self.assertIsNone(self.s.handle(req(3, 117, 1, addr=0)))   # odczyt na broadcast
        self.assertEqual(self.s.served, 0)

    def test_forbidden_slave_addresses(self):
        for a in (0, 126, 248):
            with self.assertRaises(ValueError):
                ms.ModbusSlave(self.m, a)

    def test_drift_is_deterministic_and_changes(self):
        t = [0.0]
        s = new_slave(clock=lambda: t[0], drift=True)
        t[0] = 30.0
        a = words(s.handle(req(3, 119, 1)))
        self.assertEqual(a, words(s.handle(req(3, 119, 1))))
        t[0] = 90.0
        self.assertNotEqual(a, words(s.handle(req(3, 119, 1))))
        # bez --drift wartość stała
        s2 = new_slave(clock=lambda: t[0])
        self.assertEqual(words(s2.handle(req(3, 119, 1))), [62])

    def test_fc04_and_fc02_with_synthetic_map(self):
        m = ms.ModbusMap({
            "ranges": {"input": [10, 20], "discrete": [0, 15]},
            "entries": [
                {"key": "a", "fc": 4, "address": 10, "type": "s16", "scale": 0.1, "sim": {"value": -2.5}},
                {"key": "b", "fc": 4, "address": 12, "type": "u16", "scale": 1, "sim": {"value": 500}},
                {"key": "c", "fc": 2, "address": 3, "type": "bit", "sim": {"value": 1}},
            ]})
        s = ms.ModbusSlave(m, 1)
        r = s.handle(req(4, 10, 3, addr=1))
        self.assertEqual(words(r), [0xFFE7, 0, 500])
        self.assertEqual(s.handle(req(2, 0, 8, addr=1))[3], 0b00001000)
        self.assertEqual(s.handle(req(4, 9, 1, addr=1))[2], 0x02)
        self.assertEqual(s.handle(req(3, 10, 1, addr=1))[2], 0x01)   # brak holding w tej mapie


# ─── Pakiet ESPHome kontra mapa ────────────────────────────────────────────

def load_package() -> dict:
    class Loader(yaml.SafeLoader):
        pass

    Loader.add_multi_constructor("!", lambda l, suffix, node: l.construct_scalar(node))
    text = PACKAGE.read_text(encoding="utf-8")
    data = yaml.load(text, Loader)           # noqa: S506 (SafeLoader)
    subs = data.get("substitutions", {})

    def sub(o):
        if isinstance(o, str):
            return re.sub(r"\$\{(\w+)\}", lambda mt: str(subs.get(mt.group(1), mt.group(0))), o)
        if isinstance(o, list):
            return [sub(x) for x in o]
        if isinstance(o, dict):
            return {k: sub(v) for k, v in o.items()}
        return o
    return sub(data)


def walk_keys(o):
    if isinstance(o, dict):
        for k, v in o.items():
            yield k
            yield from walk_keys(v)
    elif isinstance(o, list):
        for x in o:
            yield from walk_keys(x)


FC_FOR_REGISTER_TYPE = {"coil": 1, "discrete_input": 2, "holding": 3, "read": 4, "input": 4}
TYPE_FOR_VALUE_TYPE = {"U_WORD": "u16", "S_WORD": "s16"}


def multiply_of(item: dict) -> float:
    f = 1.0
    for flt in item.get("filters", []):
        if set(flt) != {"multiply"}:
            raise AssertionError(f"niedozwolony filtr {flt} w {item['id']}")
        f *= float(flt["multiply"])
    return f


@unittest.skipIf(yaml is None, "brak PyYAML (system python3); uruchom .venv-esphome/bin/python")
class PackageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.pkg = load_package()
        cls.m = ms.ModbusMap.load()
        cls.items = [x for sec in ("sensor", "binary_sensor") for x in cls.pkg.get(sec, [])
                     if x.get("platform") == "modbus_controller"]
        cls.by_id = {x["id"]: x for x in cls.items}

    def entry_of(self, item):
        self.assertTrue(item["id"].startswith("gree_"), item["id"])
        return self.m.entry(item["id"][len("gree_"):])

    # -- tylko odczyt --
    def test_no_write_entities_or_commands(self):
        allowed_top = {"substitutions", "uart", "modbus", "modbus_controller", "sensor",
                       "text_sensor", "binary_sensor"}
        self.assertLessEqual(set(self.pkg), allowed_top)
        for sec, platforms in (("sensor", {"modbus_controller"}), ("binary_sensor", {"modbus_controller"}),
                               ("text_sensor", {"template"})):
            for x in self.pkg.get(sec, []):
                self.assertIn(x["platform"], platforms, x)
        bad = {"write_lambda", "custom_command", "custom_pdu", "use_write_multiple", "on_command_sent",
               "number", "select", "switch", "output", "button", "climate", "server_registers"}
        self.assertFalse(bad & set(walk_keys(self.pkg)), bad & set(walk_keys(self.pkg)))
        # także surowy tekst bez komentarzy (np. ukryte w lambdach)
        code = "\n".join(re.sub(r"\s#.*$", "", ln) for ln in PACKAGE.read_text(encoding="utf-8").splitlines()
                         if not ln.lstrip().startswith("#"))
        for word in ("write_lambda", "custom_command", "custom_pdu", "write_", "modbus_controller::"):
            self.assertNotIn(word, code)
        for item in self.items:
            self.assertIn(item["register_type"], ("coil", "holding"), item["id"])  # tylko FC01 i FC03

    # -- uart / modbus --
    def test_serial_and_address(self):
        u = self.pkg["uart"]
        ser = self.m.data["serial"]
        self.assertEqual((u["baud_rate"], u["data_bits"], u["parity"], u["stop_bits"]),
                         (ser["baud"], ser["data_bits"], "NONE", ser["stop_bits"]))
        self.assertEqual(self.pkg["modbus"].get("role", "client"), "client")
        self.assertNotIn("flow_control_pin", self.pkg["modbus"])
        (ctl,) = self.pkg["modbus_controller"]
        self.assertEqual(int(ctl["address"]), self.m.slave_default)
        self.assertNotIn(int(ctl["address"]), self.m.slave_forbidden)

    # -- spójność z mapą --
    def test_every_item_matches_map(self):
        for x in self.items:
            e = self.entry_of(x)
            self.assertEqual(FC_FOR_REGISTER_TYPE[x["register_type"]], e["fc"], x["id"])
            self.assertEqual(int(x["address"]), e["address"], x["id"])
            if e["type"] == "bit":
                self.assertNotIn("value_type", x)
                self.assertEqual(x["name"], e["name_pl"])
                continue
            self.assertEqual(TYPE_FOR_VALUE_TYPE[x["value_type"]], e["type"], x["id"])
            self.assertAlmostEqual(multiply_of(x), e["scale"], places=9, msg=x["id"])
            if "enum" in e:
                self.assertTrue(x.get("internal"), x["id"])
                self.assertEqual(x["name"].split(",")[0], e["name_pl"])
            else:
                self.assertEqual(x["name"], e["name_pl"])
                self.assertEqual(x.get("unit_of_measurement"), e.get("unit"), x["id"])

    def test_map_fully_covered(self):
        self.assertEqual({x["id"] for x in self.items}, {"gree_" + e["key"] for e in self.m.entries})
        self.assertEqual(len(self.items), len(self.by_id))

    def test_enum_text_sensors_match_map(self):
        texts = {t["id"]: t for t in self.pkg["text_sensor"]}
        for e in self.m.entries:
            if "enum" not in e:
                continue
            t = texts.pop(f"gree_{e['key']}_tekst")
            self.assertEqual(t["name"], e["name_pl"])
            self.assertIn(f"id(gree_{e['key']})", t["lambda"])
            cases = dict(re.findall(r'case (\d+): return std::string\("([^"]*)"\)', t["lambda"]))
            self.assertEqual(cases, e["enum"], e["key"])
        self.assertFalse(texts, "text_sensor bez wpisu enum w mapie")

    # -- koniec do końca: żądania z pakietu przez emulator --
    def test_e2e_each_item_through_emulator(self):
        (ctl,) = self.pkg["modbus_controller"]
        slave = ms.ModbusSlave(self.m, int(ctl["address"]))
        for x in self.items:
            e = self.entry_of(x)
            fc = FC_FOR_REGISTER_TYPE[x["register_type"]]
            resp = slave.handle(req(fc, int(x["address"]), 1, addr=int(ctl["address"])))
            self.assertIsNotNone(resp, x["id"])
            self.assertEqual(resp[1], fc, f"{x['id']}: wyjątek {resp.hex()}")
            expected = self.m.physical(e)
            if fc == 1:
                self.assertEqual(resp[3] & 1, int(expected), x["id"])
                continue
            raw = words(resp)[0]
            if x["value_type"] == "S_WORD" and raw >= 0x8000:
                raw -= 0x10000
            value = raw * multiply_of(x)
            self.assertAlmostEqual(value, expected, places=6, msg=x["id"])
        self.assertEqual(slave.violations, 0)
        self.assertEqual(slave.exceptions, 0)

    def test_e2e_enum_texts_through_lambdas(self):
        slave = ms.ModbusSlave(self.m, int(self.pkg["modbus_controller"][0]["address"]))
        for t in self.pkg["text_sensor"]:
            key = t["id"][len("gree_"):-len("_tekst")]
            e = self.m.entry(key)
            raw = words(slave.handle(req(3, e["address"], 1, addr=slave.address)))[0]
            cases = dict(re.findall(r'case (\d+): return std::string\("([^"]*)"\)', t["lambda"]))
            self.assertEqual(cases[str(raw)], e["enum"][str(self.m.raw(e))], key)

    def test_e2e_batched_ranges_like_esphome(self):
        # ESPHome skleja sąsiednie rejestry w jeden odczyt, także z lukami (zarezerwowane = 0)
        slave = ms.ModbusSlave(self.m, 1)
        regs = sorted((e for e in self.m.entries if e["fc"] == 3), key=lambda e: e["address"])
        lo, hi = regs[0]["address"], regs[-1]["address"]
        got = []
        for start in range(lo, hi + 1, 100):               # limit 127 słów na odczyt
            got += words(slave.handle(req(3, start, min(100, hi + 1 - start), addr=1)))
        for e in regs:
            self.assertEqual(got[e["address"] - lo], self.m.raw(e), e["key"])
        bits = sorted((e for e in self.m.entries if e["fc"] == 1), key=lambda e: e["address"])
        lo, hi = bits[0]["address"], bits[-1]["address"]
        resp = slave.handle(req(1, lo, hi - lo + 1, addr=1))
        for e in bits:
            i = e["address"] - lo
            self.assertEqual(resp[3 + i // 8] >> (i % 8) & 1, self.m.raw(e), e["key"])
        self.assertEqual(slave.exceptions, 0)


if __name__ == "__main__":
    unittest.main()
