#!/usr/bin/env python3
"""Testy emulatora ecoMAX (tools/plum_sim.py). Bez sprzętu: logika w pamięci,
test integracyjny przez TCP z prawdziwym klientem PyPlumIO (pomijany bez pyplumio)."""

from __future__ import annotations

import asyncio
import json
import socket
import sys
import threading
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import plum_sim as sim  # noqa: E402

try:
    import pyplumio
except ImportError:  # pragma: no cover
    pyplumio = None

TESTDATA = Path(__file__).resolve().parent / "testdata"


def request(frame_type: int, payload: bytes = b"") -> bytes:
    """Ramka od klienta (ecoNET 0x56) do ecoMAX."""
    return sim.build_frame(sim.ADDR_ECOMAX, sim.ADDR_ECONET, frame_type, payload)


class FramingTests(unittest.TestCase):
    # Wektory z testów PyPlumIO (tests/test_stream.py) i policzone ręcznie.
    VECTORS = [
        # (bajty, odbiorca, nadawca, typ ramki)
        ("68 0A 00 10 56 30 05 01 10 16", 0x10, 0x56, 0x01),
        ("68 0A 00 00 10 30 05 01 46 16", 0x00, 0x10, 0x01),
        ("68 0A 00 56 45 30 05 30 74 16", 0x56, 0x45, 0x30),   # CheckDevice z ecoMAX
        ("68 0C 00 00 56 30 05", None, None, None),             # nagłówek bez ciała
    ]

    def test_crc_is_xor(self):
        self.assertEqual(sim.bcc(bytes.fromhex("68 0A 00 10 56 30 05 01")), 0x10)
        self.assertEqual(sim.bcc(bytes.fromhex("68 0A 00 00 10 30 05 01")), 0x46)
        self.assertEqual(sim.bcc(bytes.fromhex("68 0A 00 56 45 30 05 30")), 0x74)
        self.assertEqual(sim.bcc(b""), 0)

    def test_parse_vectors(self):
        for hexs, rcp, snd, typ in self.VECTORS[:3]:
            f = sim.parse_frame(bytes.fromhex(hexs))
            self.assertEqual((f.recipient, f.sender, f.frame_type), (rcp, snd, typ))
            self.assertEqual((f.sender_type, f.version, f.payload), (0x30, 5, b""))

    def test_build_matches_vectors(self):
        self.assertEqual(sim.build_frame(0x56, 0x45, 0x30),
                         bytes.fromhex("68 0A 00 56 45 30 05 30 74 16"))
        self.assertEqual(sim.build_frame(0x10, 0x56, 0x01),
                         bytes.fromhex("68 0A 00 10 56 30 05 01 10 16"))

    def test_build_size_includes_crc_and_end(self):
        raw = sim.build_frame(0, 0x45, 8, b"\x01\x02\x03")
        self.assertEqual(raw[1] | raw[2] << 8, len(raw))
        self.assertEqual(len(raw), 13)
        self.assertEqual(raw[-1], 0x16)

    def test_roundtrip_all_testdata_payloads(self):
        for name, payload in sim.load_payloads(TESTDATA).items():
            raw = sim.build_frame(0x56, 0x45, 53, payload)
            f = sim.parse_frame(raw)
            self.assertEqual(f.payload, payload, name)

    def test_parse_rejects_bad_crc_end_and_size(self):
        good = bytearray.fromhex("68 0A 00 56 45 30 05 30 74 16")
        for pos in (8, 9, 1):
            bad = bytearray(good)
            bad[pos] ^= 0x01
            with self.assertRaises(ValueError):
                sim.parse_frame(bytes(bad))

    def test_parser_fragmented_and_glued(self):
        a = sim.build_frame(0, 0x56, 25)
        b = sim.build_frame(0x45, 0x56, 57, b"\xaa" * 40)
        stream = b"\x00\x01" + a + b + a
        p = sim.FrameParser()
        frames = []
        for byte in stream:                       # bajt po bajcie (jak wolny UART)
            frames += [x for x in p.feed(bytes([byte]), 0.0) if isinstance(x, sim.Frame)]
        self.assertEqual([f.frame_type for f in frames], [25, 57, 25])
        p2 = sim.FrameParser()
        frames = [x for x in p2.feed(stream, 0.0) if isinstance(x, sim.Frame)]
        self.assertEqual(len(frames), 3)

    def test_parser_resyncs_after_bad_crc(self):
        bad = bytearray(sim.build_frame(0x45, 0x56, 57))
        bad[-2] ^= 0xFF
        good = sim.build_frame(0x45, 0x56, 85)
        p = sim.FrameParser()
        items = p.feed(bytes(bad) + good, 0.0)
        frames = [x for x in items if isinstance(x, sim.Frame)]
        self.assertEqual([f.frame_type for f in frames], [85])
        self.assertGreaterEqual(p.errors, 1)

    def test_parser_drops_stale_partial_frame(self):
        p = sim.FrameParser(stale_s=0.5)
        p.feed(sim.build_frame(0x45, 0x56, 57)[:5], 0.0)
        items = p.feed(sim.build_frame(0x45, 0x56, 85), 2.0)
        self.assertEqual([x.frame_type for x in items if isinstance(x, sim.Frame)], [85])


class EmulatorTests(unittest.TestCase):
    def setUp(self):
        self.emu = sim.PlumEcomax(sim.load_payloads(TESTDATA), interval=1.0, poll_interval=5.0)

    def frames(self, raws):
        return [sim.parse_frame(r) for r in raws]

    def test_first_tick_broadcasts_regdata_and_polls_client(self):
        fs = self.frames(self.emu.tick(0.0))
        self.assertEqual([(f.frame_type, f.recipient) for f in fs],
                         [(8, 0x00), (64, 0x56), (48, 0x56)])
        self.assertTrue(all(f.sender == 0x45 for f in fs))
        self.assertEqual(self.emu.tick(0.5), [])          # jeszcze nie czas

    def test_sensor_data_only_after_client_seen(self):
        self.emu.tick(0.0)
        self.assertEqual([f.frame_type for f in self.frames(self.emu.tick(1.0))], [8])
        self.assertEqual(self.emu.feed(request(sim.REQ_START_MASTER), 1.1), [])
        types = [f.frame_type for f in self.frames(self.emu.tick(2.0))]
        self.assertEqual(types, [8, 53])

    def test_require_start_master_silent_until_start_master(self):
        emu = sim.PlumEcomax(sim.load_payloads(TESTDATA), interval=1.0, poll_interval=5.0,
                             require_start_master=True)
        # Przed StartMaster: tylko RegulatorData, żadnych pytań do 0x56.
        self.assertEqual([f.frame_type for f in self.frames(emu.tick(0.0))], [8])
        # Żądania klienta bez StartMaster są ignorowane (brak odpowiedzi, brak SensorData).
        self.assertEqual(emu.feed(request(sim.REQ_REGDATA_SCHEMA), 0.5), [])
        self.assertEqual(emu.requests_served, 0)
        self.assertEqual([f.frame_type for f in self.frames(emu.tick(1.0))], [8])
        self.assertEqual([f.frame_type for f in self.frames(emu.tick(6.0))], [8])
        # Po StartMaster: SensorData i pytania do 0x56 wracają, żądania są obsługiwane.
        emu.feed(request(sim.REQ_START_MASTER), 6.1)
        self.assertEqual([f.frame_type for f in self.frames(emu.tick(7.0))], [8, 53])
        self.assertEqual([f.frame_type for f in self.frames(emu.tick(11.0))], [8, 53, 64, 48])
        resp = self.frames(emu.feed(request(sim.REQ_REGDATA_SCHEMA), 11.1))
        self.assertEqual([f.frame_type for f in resp], [213])
        self.assertEqual(emu.writes, [])
        # StopMaster cofa stan.
        emu.feed(request(sim.REQ_STOP_MASTER), 11.2)
        self.assertEqual([f.frame_type for f in self.frames(emu.tick(12.0))], [8])

    def test_received_lists_every_valid_client_frame(self):
        self.emu.feed(request(sim.REQ_START_MASTER) + request(sim.REQ_REGDATA_SCHEMA), 1.0)
        self.assertEqual([f.frame_type for f in self.emu.received], [25, 85])

    def test_requests_get_testdata_payloads_with_type_plus_128(self):
        data = sim.load_payloads(TESTDATA)
        cases = {57: ("uid", 185), 85: ("regdata_schema", 213), 49: ("ecomax_parameters", 177),
                 97: ("service_parameters", 225), 61: ("alerts", 189),
                 54: ("schedules", 182), 58: ("password", 186), 50: ("mixer_parameters", 178),
                 92: ("thermostat_parameters", 220)}
        for t, (name, resp) in cases.items():
            out = self.frames(self.emu.feed(request(t), 0.0))
            self.assertEqual(len(out), 1, t)
            self.assertEqual(out[0].frame_type, resp)
            self.assertEqual(out[0].recipient, 0x56)
            self.assertEqual(out[0].payload, data[name], name)

    def test_ignores_frames_for_other_devices(self):
        other = sim.build_frame(sim.ADDR_ECOSTER, sim.ADDR_ECONET, 57)
        self.assertEqual(self.emu.feed(other, 0.0), [])

    def test_versions_consistent_between_messages(self):
        reg = sim.read_versions(self.emu.regulator_data(), 4)
        sens = sim.read_versions(self.emu.sensor_data(), 0)
        for k in set(reg) & set(sens):
            self.assertEqual(reg[k], sens[k], k)

    def test_set_parameter_stored_acked_and_versioned(self):
        before = self.emu.parameter_value(0)
        v56 = sim.read_versions(self.emu.sensor_data(), 0)[56]
        out = self.frames(self.emu.feed(request(sim.REQ_SET_ECOMAX_PARAMETER, b"\x00\x50"), 0.0))
        self.assertEqual([(f.frame_type, f.payload) for f in out], [(179, b"")])
        self.assertNotEqual(before, 0x50)
        self.assertEqual(self.emu.parameter_value(0), 0x50)
        self.assertEqual(self.emu.writes, [("SetEcomaxParameter", b"\x00\x50")])
        self.assertEqual(sim.read_versions(self.emu.sensor_data(), 0)[56], v56 + 1)
        params = self.frames(self.emu.feed(request(49), 0.0))[0].payload
        self.assertEqual(params[3], 0x50)

    def test_other_writes_acked_and_remembered(self):
        for t, body in ((112, b"\x01\x17\x01"), (52, b"\x00\x00\x28"),
                        (93, b"\x00\x01\x05"), (59, b"\x01")):
            out = self.frames(self.emu.feed(request(t, body), 0.0))
            self.assertEqual([(f.frame_type, f.payload) for f in out], [(t + 128, b"")])
        self.assertEqual(len(self.emu.writes), 4)

    def test_bad_crc_rate_corrupts_tx(self):
        emu = sim.PlumEcomax(sim.load_payloads(TESTDATA), bad_crc_rate=1.0, seed=1)
        for raw in emu.tick(0.0):
            with self.assertRaises(ValueError):
                sim.parse_frame(raw)

    def test_drop_rate_silences_responses(self):
        emu = sim.PlumEcomax(sim.load_payloads(TESTDATA), drop_rate=1.0, seed=1)
        self.assertEqual(emu.feed(request(57), 0.0), [])

    def test_log_hook_sees_rx_and_tx(self):
        seen = []
        self.emu.log = lambda d, data, note="": seen.append((d, note))
        self.emu.feed(request(57), 0.0)
        self.assertIn(("RX", "UID"), seen)
        self.assertIn(("TX", "UIDResp"), seen)

    def test_serve_idle_waits_for_quiet_line(self):
        # Łącze skryptowe: kolejne read_some zwracają kawałki, zegar podaje
        # czas każdej iteracji. Klient nadaje UID w dwóch kawałkach; z idle_s
        # emulator nie nadaje w trakcie ramki ani tuż po niej.
        uid = request(57)
        reads = [uid[:5], uid[5:], b"", b"", b"", b"", b"", b""]
        # t0 serve, potem każda iteracja: zegar po read_some i (po write) drugi odczyt
        times = iter([0.0, 0.000, 0.002, 0.004, 0.030, 0.031, 0.040, 0.060, 0.061,
                      0.090, 0.091, 0.120, 0.121, 0.150, 0.151])
        writes = []
        now = [0.0]

        class Link:
            def read_some(self, timeout):
                return reads.pop(0)

            def write(self, data):
                writes.append((now[0], data))

        def tick_clock():
            now[0] = next(times)
            return now[0]

        sim.serve(Link(), self.emu, clock=tick_clock, stop=lambda: not reads, idle_s=0.020)
        stamps = [t for t, _ in writes]
        self.assertGreaterEqual(len(writes), 3)
        self.assertEqual(stamps[0], 0.030)                     # pierwsza dopiero po ciszy
        self.assertEqual(len(set(stamps)), len(stamps))        # po jednej ramce naraz
        self.assertTrue(all(b - a >= 0.020 for a, b in zip(stamps, stamps[1:])))
        types = [sim.parse_frame(d).frame_type for _, d in writes]
        self.assertIn(8, types)                                # RegulatorData z pierwszego tick


class TestdataTests(unittest.TestCase):
    def test_testdata_matches_pyplumio_values(self):
        """Ładunki w tools/testdata zawierają wartości, których potem szukamy u klienta."""
        sens = json.loads((TESTDATA / "messages/sensor_data.json").read_text())[0]
        self.assertEqual(sens["data"]["sensors"]["heating_target"], 41)
        uid = json.loads((TESTDATA / "responses/uid.json").read_text())[0]
        self.assertEqual(uid["data"]["product"]["model"], "ecoMAX 350P2-ZF")


@unittest.skipIf(pyplumio is None, "pyplumio nie jest zainstalowane")
class PyPlumIOIntegrationTests(unittest.TestCase):
    """Prawdziwy klient PyPlumIO po TCP do emulatora (port efemeryczny, wątek)."""

    def setUp(self):
        self.emu = sim.PlumEcomax(sim.load_payloads(TESTDATA), interval=0.3, poll_interval=1.0)
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        self.stop = threading.Event()
        self.thread = threading.Thread(
            target=sim.serve_tcp, args=(self.listener, self.emu), kwargs={"stop": self.stop.is_set},
            daemon=True)
        self.thread.start()

    def connect(self):
        # PyPlumIO 0.7.11: TCP przez serialx (url socket://), bez open_tcp_connection.
        return pyplumio.serial_for_url(f"socket://127.0.0.1:{self.port}",
                                       reconnect_on_failure=False)

    def tearDown(self):
        self.stop.set()
        self.thread.join(5)
        self.listener.close()

    def test_client_reads_sensors_parameters_regulator_data(self):
        async def run():
            async with self.connect() as conn:
                ecomax = await conn.get("ecomax")
                out = {"heating_target": await ecomax.get("heating_target", timeout=25),
                       "water_heater_target": await ecomax.get("water_heater_target", timeout=25),
                       "product": await ecomax.get("product", timeout=25),
                       "regdata": await ecomax.get("regdata", timeout=25),
                       "password": await ecomax.get("password", timeout=25),
                       "param": await ecomax.get("kindling_airflow_power", timeout=25)}
                return out

        res = asyncio.run(asyncio.wait_for(run(), 30))
        self.assertEqual(res["heating_target"], 41)             # sensor_data.json
        self.assertEqual(res["water_heater_target"], 45)
        self.assertEqual(res["product"].model, "ecoMAX 350P2-ZF")  # uid.json
        self.assertEqual(res["product"].uid, "D251PAKR3GCPZ1K8G05G0")
        self.assertEqual(res["password"], "0000")               # password.json
        self.assertTrue(res["regdata"])                         # regulator_data.json
        self.assertEqual((res["param"].value, res["param"].min_value,
                          res["param"].max_value), (30, 20, 50))  # ecomax_parameters.json
        self.assertGreaterEqual(self.emu.requests_served, 5)
        self.assertTrue(self.emu.client_replies, "klient powinien odpowiadać na poll")

    def test_client_writes_parameter(self):
        async def run():
            async with self.connect() as conn:
                ecomax = await conn.get("ecomax")
                param = await ecomax.get("kindling_airflow_power", timeout=25)
                # Klient dopytuje o zmienione parametry dopiero po zakończeniu setupu
                # (ostatnie żądanie setupu: hasło).
                await ecomax.get("password", timeout=25)
                await asyncio.sleep(1.0)
                ok = await param.set(40, timeout=10)
                return param.value, ok

        value, ok = asyncio.run(asyncio.wait_for(run(), 30))
        self.assertTrue(ok)
        self.assertEqual(value, 40)
        self.assertEqual(self.emu.parameter_value(41), 40)
        self.assertEqual(self.emu.writes[0][0], "SetEcomaxParameter")


if __name__ == "__main__":
    unittest.main()
