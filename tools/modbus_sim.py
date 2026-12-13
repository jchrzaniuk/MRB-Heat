#!/usr/bin/env python3
"""Emulator urządzenia Modbus RTU (slave) karmiony mapą JSON.

Domyślna mapa: tools/maps/gree-versati3.json (Gree Versati III, złącze BMS panelu).
Pozwala sprawdzić konfigurację ESPHome (esphome/packages/devices/gree-versati.yaml)
albo inny master bez pompy ciepła:

  tools/modbus_sim.py --port /dev/ttyUSB0 --log            # adapter USB-RS485, 9600 8N1
  tools/modbus_sim.py --port /dev/ttyUSB0 --address 5 --drift --gap-ms 20

Odpowiada na odczyty FC01 (cewki/bity), FC02, FC03 (rejestry), FC04, o ile mapa
je definiuje (blok "ranges": "coil", "discrete", "holding", "input"). Wartości
bierze z pola "sim" wpisu (stałe); z --drift temperatury i częstotliwości
falują wg "drift", więc na wykresie coś się dzieje. Odczyt komórki w zakresie
bez wpisu (zarezerwowanej) daje 0.

Tylko odczyt, tak jak wsad MRB-Heat: FC05/06/0F/10 (i 16/17) dostają wyjątek
0x01, a każde takie żądanie zwiększa licznik `violations` i jest logowane jako
naruszenie tylko-odczytu. Test na stole ma dowieść, że wsad nic nie zapisuje:
licznik musi zostać 0.

Reguły ramek: zła suma CRC i obcy adres slave są ignorowane (brak odpowiedzi);
adres poza zakresem mapy daje wyjątek (domyślnie 0x02; PDF Gree w przykładzie
pokazuje 0x03 dla nieistniejącego adresu, patrz --oob-exception); ilość 0 albo
ponad limit daje 0x03; nieznana funkcja 0x01.

Logika w klasie ModbusSlave (bajty żądania na wejściu, bajty odpowiedzi albo
None na wyjściu), pętla łącza (serve) osobno, żeby testy nie potrzebowały
sprzętu. Tylko stdlib; pyserial (opcjonalny) dopiero dla --port.

Czego emulator NIE odwzorowuje: czasów odpowiedzi panelu, zajętości magistrali
ani drugiego mastera, zmian wartości po zapisie (zapisów nie przyjmuje), błędów
transmisji poza złym CRC.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
import time
from pathlib import Path

DEFAULT_MAP = Path(__file__).resolve().parent / "maps" / "gree-versati3.json"

# funkcja odczytu -> nazwa bloku zakresów w mapie
READ_KINDS = {1: "coil", 2: "discrete", 3: "holding", 4: "input"}
BIT_FCS = (1, 2)
WRITE_FCS = (5, 6, 15, 16, 22, 23)

EX_ILLEGAL_FUNCTION = 0x01
EX_ILLEGAL_ADDRESS = 0x02
EX_ILLEGAL_VALUE = 0x03


def crc16(data: bytes) -> int:
    """CRC16 Modbus (wielomian 0xA001, start 0xFFFF)."""
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def with_crc(pdu: bytes) -> bytes:
    """Dokleja CRC, młodszy bajt pierwszy."""
    c = crc16(pdu)
    return pdu + bytes((c & 0xFF, c >> 8))


def crc_ok(frame: bytes) -> bool:
    return len(frame) >= 4 and crc16(frame[:-2]) == frame[-2] | frame[-1] << 8


class ModbusMap:
    """Mapa urządzenia z pliku JSON: zakresy adresów i wpisy z wartościami symulacji."""

    def __init__(self, data: dict):
        self.data = data
        self.ranges = {k: tuple(v) for k, v in data.get("ranges", {}).items()}
        self.max_registers = data.get("max_registers_per_read", 125)
        self.slave_default = data.get("slave", {}).get("default", 1)
        self.slave_forbidden = tuple(data.get("slave", {}).get("forbidden", [0]))
        self.entries = data["entries"]
        self.by_addr: dict[tuple[int, int], dict] = {}
        for e in self.entries:
            if e["fc"] not in READ_KINDS:
                raise ValueError(f"wpis {e['key']}: funkcja {e['fc']} nie jest odczytem")
            if READ_KINDS[e["fc"]] not in self.ranges:
                raise ValueError(f"wpis {e['key']}: brak zakresu {READ_KINDS[e['fc']]}")
            self.by_addr[(e["fc"], e["address"])] = e

    @classmethod
    def load(cls, path: Path | str = DEFAULT_MAP) -> "ModbusMap":
        return cls(json.loads(Path(path).read_text(encoding="utf-8")))

    def entry(self, key: str) -> dict:
        for e in self.entries:
            if e["key"] == key:
                return e
        raise KeyError(key)

    def physical(self, e: dict, t: float = 0.0, drift: bool = False) -> float:
        """Wartość fizyczna wpisu w chwili t (w jednostkach z mapy)."""
        sim = e["sim"]
        v = float(sim["value"])
        if drift:
            d = sim.get("drift")
            if d:
                v += d["amplitude"] * math.sin(2 * math.pi * t / d["period_s"])
        return v

    def raw(self, e: dict, t: float = 0.0, drift: bool = False) -> int:
        """Wartość surowa (słowo albo bit), tak jak idzie przez magistralę."""
        v = self.physical(e, t, drift)
        if e["type"] == "bit":
            return 1 if v else 0
        raw = round(v / e.get("scale", 1))
        if e["type"] == "u16":
            if not 0 <= raw <= 0xFFFF:
                raise ValueError(f"{e['key']}: {raw} poza u16")
        elif e["type"] == "s16":
            if not -0x8000 <= raw <= 0x7FFF:
                raise ValueError(f"{e['key']}: {raw} poza s16")
        else:
            raise ValueError(f"{e['key']}: nieobsługiwany typ {e['type']}")
        return raw & 0xFFFF


class ModbusSlave:
    """Slave Modbus RTU: handle(ramka) -> odpowiedź albo None (ignoruj)."""

    def __init__(self, mapping: ModbusMap, address: int | None = None, clock=None,
                 drift: bool = False, oob_exception: int = EX_ILLEGAL_ADDRESS, log=None):
        self.map = mapping
        self.address = mapping.slave_default if address is None else address
        if not 1 <= self.address <= 247 or self.address in mapping.slave_forbidden:
            raise ValueError(f"niedozwolony adres slave {self.address}")
        self.clock = clock or (lambda: 0.0)
        self.drift = drift
        self.oob_exception = oob_exception
        self.log = log or (lambda msg: None)
        self.violations = 0                 # żądania zapisu (naruszenia tylko-odczytu)
        self.violation_log: list[tuple[int, bytes]] = []
        self.ignored = 0                    # zły CRC, obcy adres, ramka za krótka
        self.served = 0                     # odpowiedzi normalne
        self.exceptions = 0                 # odpowiedzi wyjątkowe (bez naruszeń)

    # -- pomocnicze --
    def _exc(self, fc: int, code: int) -> bytes:
        return with_crc(bytes((self.address, fc | 0x80, code)))

    def _value(self, fc: int, addr: int, t: float) -> int:
        e = self.map.by_addr.get((fc, addr))
        return 0 if e is None else self.map.raw(e, t, self.drift)

    # -- główna funkcja --
    def handle(self, frame: bytes) -> bytes | None:
        if not crc_ok(frame):
            self.ignored += 1
            self.log("ignoruję: zły CRC albo za krótka ramka")
            return None
        addr, fc = frame[0], frame[1]
        if addr not in (self.address, 0):
            self.ignored += 1
            return None
        if fc in WRITE_FCS:
            self.violations += 1
            self.violation_log.append((fc, bytes(frame)))
            self.log(f"NARUSZENIE tylko-odczytu: FC{fc:02X} {frame.hex(' ').upper()}")
            return None if addr == 0 else self._exc(fc, EX_ILLEGAL_FUNCTION)
        if addr == 0:                       # odczyt na broadcast: nikt nie odpowiada
            self.ignored += 1
            return None
        kind = READ_KINDS.get(fc)
        if kind is None or kind not in self.map.ranges:
            return self._count_exc(fc, EX_ILLEGAL_FUNCTION)
        if len(frame) != 8:
            return self._count_exc(fc, EX_ILLEGAL_VALUE)
        start = frame[2] << 8 | frame[3]
        count = frame[4] << 8 | frame[5]
        limit = self.map.max_registers if fc not in BIT_FCS else 8 * 250
        if not 1 <= count <= limit:
            return self._count_exc(fc, EX_ILLEGAL_VALUE)
        lo, hi = self.map.ranges[kind]
        if start < lo or start + count - 1 > hi:
            return self._count_exc(fc, self.oob_exception)
        t = self.clock()
        if fc in BIT_FCS:
            data = bytearray((count + 7) // 8)
            for i in range(count):
                if self._value(fc, start + i, t):
                    data[i // 8] |= 1 << (i % 8)
            body = bytes((len(data),)) + bytes(data)
        else:
            words = b"".join(self._value(fc, start + i, t).to_bytes(2, "big") for i in range(count))
            body = bytes((len(words),)) + words
        self.served += 1
        return with_crc(bytes((self.address, fc)) + body)

    def _count_exc(self, fc: int, code: int) -> bytes:
        self.exceptions += 1
        self.log(f"wyjątek 0x{code:02X} dla FC{fc:02X}")
        return self._exc(fc, code)


# ─── Łącze szeregowe ────────────────────────────────────────────────────────

class SerialLink:
    """Cienka nakładka na pyserial: read() zwraca jedną ramkę (do przerwy w ciszy)."""

    def __init__(self, ser, gap_s: float):
        self.ser = ser
        ser.inter_byte_timeout = gap_s
        ser.timeout = 0.25

    def read(self) -> bytes:
        return self.ser.read(256)

    def write(self, data: bytes) -> None:
        self.ser.write(data)
        self.ser.flush()


def serve(link, slave: ModbusSlave, log=None, stop=lambda: False) -> None:
    """Pętla slave: ramka z łącza -> handle -> odpowiedź."""
    while not stop():
        frame = link.read()
        if not frame:
            continue
        resp = slave.handle(frame)
        if log:
            log("RX", frame)
            if resp:
                log("TX", resp)
        if resp:
            link.write(resp)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Emulator Modbus RTU slave z mapy JSON (tylko odczyt)")
    ap.add_argument("--port", required=True, help="port szeregowy, np. /dev/ttyUSB0")
    ap.add_argument("--map", type=Path, default=DEFAULT_MAP)
    ap.add_argument("--address", type=int, help="adres slave (domyślnie z mapy)")
    ap.add_argument("--baud", type=int)
    ap.add_argument("--log", action="store_true", help="hex każdej ramki RX/TX i naruszeń na stderr")
    ap.add_argument("--drift", action="store_true", help="wartości zmieniają się w czasie wg mapy")
    ap.add_argument("--oob-exception", type=lambda s: int(s, 0), default=EX_ILLEGAL_ADDRESS,
                    help="kod wyjątku dla adresu poza mapą (domyślnie 0x02; PDF Gree: 0x03)")
    ap.add_argument("--gap-ms", type=float, default=5.0,
                    help="cisza kończąca ramkę (adaptery USB często potrzebują 20)")
    a = ap.parse_args(argv)
    mapping = ModbusMap.load(a.map)
    ser_cfg = mapping.data.get("serial", {})
    baud = a.baud or ser_cfg.get("baud", 9600)
    t0 = time.monotonic()

    def say(msg: str) -> None:
        print(f"{(time.monotonic() - t0) * 1000:10.1f} ms {msg}", file=sys.stderr, flush=True)

    slave = ModbusSlave(mapping, a.address, clock=lambda: time.monotonic() - t0,
                        drift=a.drift, oob_exception=a.oob_exception,
                        log=say if a.log else None)

    def log(direction: str, data: bytes) -> None:
        say(f"{direction} {data.hex(' ').upper()}")

    try:
        try:
            import serial  # pyserial, tylko dla --port
        except ImportError:
            print("modbus_sim: brak pyserial (pip install -r tools/requirements.txt)", file=sys.stderr)
            return 2
        ser = serial.Serial(a.port, baud, bytesize=ser_cfg.get("data_bits", 8),
                            parity=ser_cfg.get("parity", "N"), stopbits=ser_cfg.get("stop_bits", 1))
        print(f"modbus_sim: {a.port} {baud} 8N1, slave {slave.address}, "
              f"{len(mapping.entries)} wpisów", file=sys.stderr)
        serve(SerialLink(ser, a.gap_ms / 1000.0), slave, log if a.log else None)
    except KeyboardInterrupt:
        pass
    finally:
        print(f"modbus_sim: odpowiedzi {slave.served}, wyjątki {slave.exceptions}, "
              f"zignorowane {slave.ignored}, NARUSZENIA tylko-odczytu {slave.violations}",
              file=sys.stderr)
    return 1 if slave.violations else 0


if __name__ == "__main__":
    sys.exit(main())
