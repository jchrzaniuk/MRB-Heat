#!/usr/bin/env python3
"""Koniec do końca: harness hosta (plum_core + klient odpytywania tylko do odczytu) przez TCP
z emulatorem tools/plum_sim.py, także z --require-start-master. Sprawdza, że po kilkunastu
sekundach SensorData są odebrane, schemat jest `live`, a emulator nie zanotował żadnego
zapisu ani ramki spoza {25, 85, 176, 192}.

Harness buduje ctest (cel poll_harness); ścieżka w zmiennej PLUM_POLL_HARNESS. Bez niej test
jest pomijany (np. przy `python3 -m unittest discover` bez budowania).
"""
from __future__ import annotations

import os
import socket
import subprocess
import sys
import threading
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import plum_sim as sim  # noqa: E402

TESTDATA = Path(__file__).resolve().parent / "testdata"
HARNESS = os.environ.get("PLUM_POLL_HARNESS", "")
ALLOWED = {25, 85, 176, 192}


def res_types(emu):
    return [f.frame_type for f in emu.received]


def run_case(require_start_master: bool, listen_ms: int = 1000, duration_ms: int = 14000):
    emu = sim.PlumEcomax(sim.load_payloads(TESTDATA), interval=0.5, poll_interval=2.0,
                         require_start_master=require_start_master)
    listener = socket.create_server(("127.0.0.1", 0))
    port = listener.getsockname()[1]
    stop = threading.Event()
    th = threading.Thread(target=sim.serve_tcp, args=(listener, emu), kwargs={"stop": stop.is_set}, daemon=True)
    th.start()
    try:
        out = subprocess.run([HARNESS, "127.0.0.1", str(port), str(listen_ms), str(duration_ms)],
                             capture_output=True, text=True, timeout=60, check=True).stdout
    finally:
        stop.set()
        th.join(timeout=5)
        listener.close()
    res = dict(line.split("=", 1) for line in out.splitlines() if "=" in line)
    return emu, res


@unittest.skipUnless(HARNESS and Path(HARNESS).exists(), "brak PLUM_POLL_HARNESS (zbuduj poll_harness)")
class PollE2E(unittest.TestCase):
    def check(self, emu, res):
        self.assertEqual(res["sensor_seen"], "yes", res)
        self.assertEqual(res["schema"], "live", res)
        self.assertEqual(res["heating_temp"], "yes", res)
        self.assertEqual(res["state"], "active", res)
        # Emulator nie zanotował zapisu, a każda odebrana ramka ma typ z białej listy.
        self.assertEqual(emu.writes, [])
        types = [f.frame_type for f in emu.received]
        self.assertTrue(types, "emulator nic nie odebrał")
        self.assertLessEqual(set(types), ALLOWED, types)
        self.assertTrue(all(f.sender == 0x56 and f.recipient == 0x45 for f in emu.received))
        # Tyle ramek, ile harness policzył; każda z nich ma linię #TX w zrzucie.
        self.assertEqual(len(types), int(res["tx_writes"]))
        self.assertEqual(int(res["tx_writes"]), int(res["tx_total"]))
        self.assertEqual(int(res["dump_tx_lines"]), int(res["tx_total"]))
        self.assertIn(85, types)

    def test_emulator_domyslny(self):
        emu, res = run_case(False)
        self.check(emu, res)

    def test_emulator_wymaga_startmaster(self):
        emu, res = run_case(True)
        self.check(emu, res)
        self.assertIn(25, res_types(emu))  # bez StartMaster emulator milczy
        # Odpowiedzi na pytania emulatora (CheckDevice/ProgramVersion) też poszły i były dozwolone.
        self.assertGreaterEqual(int(res["tx_176"]), 1, res)
        self.assertGreaterEqual(int(res["tx_192"]), 1, res)


if __name__ == "__main__":
    unittest.main()
