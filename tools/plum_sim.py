#!/usr/bin/env python3
"""Emulator regulatora Plum ecoMAX.

Udaje ecoMAX (adres 0x45) na magistrali RS-485 albo na porcie TCP. Pozwala
sprawdzić klienta PyPlumIO, integrację HA `plum_ecomax` albo wsad MRB-Heat
bez prawdziwego kotła:

  tools/plum_sim.py --port /dev/ttyUSB0 --log          # adapter USB-RS485
  tools/plum_sim.py --tcp 127.0.0.1:8899 --log         # bez sprzętu

Opcje: --baud 115200 (8N1 na stałe), --interval 1.0 (okres RegulatorData/
SensorData w s), --poll-interval 5.0 (okres CheckDevice/ProgramVersion),
--bad-crc-rate 0..1 (psuje CRC wysyłanych ramek), --drop-rate 0..1 (losowo
nie odpowiada na żądanie klienta), --seed, --testdata KATALOG,
--require-start-master (bez StartMaster (25) od klienta emulator nie pyta 0x56
i nie wysyła SensorData, a żądania klienta ignoruje; tak może działać prawdziwy
ecoMAX, patrz R1 „Luka”; StopMaster (24) cofa stan).

Przez TCP klient PyPlumIO łączy się tak:
`pyplumio.serial_for_url("socket://127.0.0.1:8899")`. Przez RS-485: A-A, B-B,
wspólna masa, terminator 120 Ω na jednym końcu łącza. `--log` drukuje na stderr
każdą ramkę RX/TX w zapisie szesnastkowym, z czasem w ms i nazwą typu ramki.

─── Sekwencja połączenia (ustalona z kodu PyPlumIO 0.7.11) ──────────────────
1. ecoMAX nadaje sam, bez pytania: RegulatorData (typ 8, broadcast 0x00) co
   --interval, a gdy zna klienta, także SensorData (typ 53) na 0x56. Klient
   uznaje połączenie za martwe po 10 s bez żadnej ramki, więc cisza > 10 s
   rozłącza go.
2. Zaraz po połączeniu klient (ecoNET, adres 0x56, typ 48, wersja 5) wysyła
   StartMaster (25) do 0x45. To sygnał „klient jest” (bez odpowiedzi).
3. ecoMAX cyklicznie pyta klienta ProgramVersion (64) i CheckDevice (48);
   klient odpowiada ProgramVersion (192) i DeviceAvailable (176). Emulator tylko
   zapisuje i loguje te odpowiedzi.
4. Po pierwszym SensorData klient pyta (każde żądanie ma 3 s i 3 próby): UID (57),
   schemat RegulatorData (85), parametry (49), parametry serwisowe (97), alerty
   (61), harmonogramy (54), hasło (58), a gdy SensorData zgłasza miksery /
   termostaty, także parametry mikserów (50) i termostatów (92). Odpowiedź
   dostaje typ żądania + 128 (57->185, 85->213, 49->177, ...). Komplet trwa
   ułamki sekundy; całe uruchomienie klienta ma limit 60 s.
5. Zapis (51 parametr, 112 serwisowy, 52 mikser, 93 termostat, 59 sterowanie):
   emulator zapamiętuje wartość (`PlumEcomax.writes`), loguje, odpowiada pustą
   ramką typu +128. Dla parametru zwykłego (51) podmienia też wartość w tabeli
   parametrów i podbija wersję ramki 56 w SensorData, żeby klient ponownie
   pobrał parametry i potwierdził zapis.

CRC: wbrew nazwie w dokumentacji to XOR wszystkich bajtów od 0x68 do bajtu
przed CRC (sprawdzone na ramkach z testów PyPlumIO).

─── Czego emulator NIE odwzorowuje ─────────────────────────────────────────
- Prawdziwego sterownika: dane są statyczne (SensorData/RegulatorData z testdata
  PyPlumIO, model EM350P2), nic się nie spala, temperatury stoją w miejscu.
- Czasów odpowiedzi prawdziwego ecoMAX, arbitrażu magistrali, ecoSTERa i
  ecoNET300 na tej samej linii, ramek innych niż wyżej, żądań zakresów
  (start/count są ignorowane, odpowiedź zawsze pełna), 56 (zmiany parametrów).
- Zapisu parametrów serwisowych/mikserów/termostatów w tabelach (tylko log i
  `writes`), harmonogramów (55), echa łącza half-duplex.
- Wielu klientów naraz (tryb --tcp obsługuje jednego, kolejny po rozłączeniu).
- Adresu/typu nadawcy prawdziwego ecoMAX: ramki idą z sender 0x45, typ 48,
  wersja 5 (jak ecoNET), bo testdata tego nie rozstrzyga.
Dane testowe pochodzą z PyPlumIO (MIT), patrz NOTICE.

Logika w czystych klasach (FrameParser, PlumEcomax: bajty na wejściu, bajty
ramek na wyjściu); pętla łącza (serve) osobno, żeby testy nie potrzebowały
sprzętu. Tylko stdlib i pyserial.
"""

from __future__ import annotations

import argparse
import json
import random
import socket
import sys
import threading
import time
from dataclasses import dataclass
from pathlib import Path

# ─── Ramkowanie ─────────────────────────────────────────────────────────────

FRAME_START = 0x68
FRAME_END = 0x16
HEADER_SIZE = 7          # 0x68, rozmiar (2), odbiorca, nadawca, typ nadawcy, wersja
MIN_FRAME = 10           # nagłówek + typ ramki + CRC + koniec
MAX_FRAME = 1000         # jak limit klienta PyPlumIO

ADDR_ALL = 0x00
ADDR_ECOMAX = 0x45
ADDR_ECOSTER = 0x51
ADDR_ECONET = 0x56
ECONET_TYPE = 48
ECONET_VERSION = 5

# Typy ramek (numeracja z dokumentacji protokołu).
REQ_STOP_MASTER, REQ_START_MASTER = 24, 25
REQ_CHECK_DEVICE = 48
REQ_ECOMAX_PARAMETERS, REQ_MIXER_PARAMETERS = 49, 50
REQ_SET_ECOMAX_PARAMETER, REQ_SET_MIXER_PARAMETER = 51, 52
REQ_SCHEDULES, REQ_SET_SCHEDULE = 54, 55
REQ_PARAMETER_CHANGES, REQ_UID, REQ_PASSWORD, REQ_ECOMAX_CONTROL = 56, 57, 58, 59
REQ_ALERTS, REQ_PROGRAM_VERSION = 61, 64
REQ_REGDATA_SCHEMA = 85
REQ_THERMOSTAT_PARAMETERS, REQ_SET_THERMOSTAT_PARAMETER = 92, 93
REQ_SERVICE_PARAMETERS, REQ_SET_SERVICE_PARAMETER = 97, 112
RESP_DEVICE_AVAILABLE, RESP_PROGRAM_VERSION = 176, 192
MSG_REGULATOR_DATA, MSG_SENSOR_DATA = 8, 53

FRAME_NAMES = {
    24: "StopMaster", 25: "StartMaster", 48: "CheckDevice",
    49: "EcomaxParameters", 50: "MixerParameters", 51: "SetEcomaxParameter",
    52: "SetMixerParameter", 54: "Schedules", 55: "SetSchedule",
    56: "ParameterChanges", 57: "UID", 58: "Password", 59: "EcomaxControl",
    61: "Alerts", 64: "ProgramVersion", 85: "RegulatorDataSchema",
    92: "ThermostatParameters", 93: "SetThermostatParameter",
    97: "ServiceParameters", 112: "SetServiceParameter",
    8: "RegulatorData", 53: "SensorData",
}
for _req in (49, 50, 51, 52, 54, 56, 57, 58, 59, 61, 64, 85, 92, 93, 97, 112, 48):
    FRAME_NAMES.setdefault(_req + 128, FRAME_NAMES[_req] + "Resp")
FRAME_NAMES[176] = "DeviceAvailable"
FRAME_NAMES[192] = "ProgramVersionResp"


def bcc(data: bytes) -> int:
    """CRC ramki Plum: XOR bajtów od 0x68 do bajtu przed CRC."""
    crc = 0
    for b in data:
        crc ^= b
    return crc


@dataclass(frozen=True)
class Frame:
    recipient: int
    sender: int
    sender_type: int
    version: int
    frame_type: int
    payload: bytes

    @property
    def name(self) -> str:
        return FRAME_NAMES.get(self.frame_type, f"type{self.frame_type}")


def build_frame(recipient: int, sender: int, frame_type: int, payload: bytes = b"",
                sender_type: int = ECONET_TYPE, version: int = ECONET_VERSION) -> bytes:
    """Składa ramkę: 0x68, rozmiar LE, nagłówek, typ, dane, CRC, 0x16."""
    size = HEADER_SIZE + 1 + len(payload) + 2
    body = bytes([FRAME_START, size & 0xFF, size >> 8, recipient, sender,
                  sender_type, version, frame_type]) + payload
    return body + bytes([bcc(body), FRAME_END])


def parse_frame(raw: bytes) -> Frame:
    """Dekoduje kompletną ramkę; ValueError przy złej długości, CRC lub końcu."""
    if len(raw) < MIN_FRAME or raw[0] != FRAME_START:
        raise ValueError("za krótka ramka albo brak 0x68")
    if raw[1] | (raw[2] << 8) != len(raw):
        raise ValueError("rozmiar w nagłówku różny od długości")
    if raw[-1] != FRAME_END:
        raise ValueError("brak znaku końca 0x16")
    if bcc(raw[:-2]) != raw[-2]:
        raise ValueError("zła suma kontrolna")
    return Frame(raw[3], raw[4], raw[5], raw[6], raw[7], bytes(raw[8:-2]))


class FrameParser:
    """Wyłuskuje ramki ze strumienia bajtów (dowolna fragmentacja).

    Jak czytnik PyPlumIO: szuka 0x68, czyta rozmiar z nagłówka, przy złym CRC
    lub końcu odrzuca jeden bajt i szuka dalej. Niedokończona ramka, na którą
    nie dochodzą bajty dłużej niż `stale_s`, jest porzucana.
    """

    def __init__(self, stale_s: float = 0.5):
        self.buf = bytearray()
        self.stale_s = stale_s
        self.last_rx = 0.0
        self.errors = 0

    def reset(self):
        self.buf.clear()

    def feed(self, data: bytes, now: float = 0.0) -> list:
        """Zwraca listę Frame albo (ValueError-tekst, surowe bajty) dla błędów."""
        out: list = []
        if self.buf and now - self.last_rx > self.stale_s:
            self._error(out, "ramka ucięta (timeout)", bytes(self.buf[:1]))
            del self.buf[:1]
        self.buf += data
        self.last_rx = now
        while True:
            i = self.buf.find(FRAME_START)
            if i < 0:
                if self.buf:
                    self._error(out, "bajty poza ramką", bytes(self.buf))
                    self.buf.clear()
                return out
            if i > 0:
                self._error(out, "bajty poza ramką", bytes(self.buf[:i]))
                del self.buf[:i]
            if len(self.buf) < HEADER_SIZE:
                return out
            size = self.buf[1] | (self.buf[2] << 8)
            if size < MIN_FRAME or size > MAX_FRAME:
                self._error(out, f"zły rozmiar {size}", bytes(self.buf[:1]))
                del self.buf[:1]
                continue
            if len(self.buf) < size:
                return out
            raw = bytes(self.buf[:size])
            try:
                out.append(parse_frame(raw))
                del self.buf[:size]
            except ValueError as e:
                self._error(out, str(e), raw)
                del self.buf[:1]

    def _error(self, out: list, text: str, raw: bytes):
        self.errors += 1
        out.append((text, raw))


# ─── Dane (testdata z PyPlumIO) ─────────────────────────────────────────────

TESTDATA = Path(__file__).resolve().parent / "testdata"

# nazwa ładunku -> (plik, id wpisu). Spójny model EM350P2; SensorData zgłasza
# 1 mikser i 1 termostat, więc klient dopyta o ich parametry.
PAYLOADS = {
    "regulator_data": ("messages/regulator_data.json", "EM350P2_regulator_data"),
    "sensor_data": ("messages/sensor_data.json", "full_sensor_data"),
    "uid": ("responses/uid.json", "EM350P2_uid"),
    "program_version": ("responses/program_version.json", "EN300_program_version"),
    "password": ("responses/password.json", "EM_service_password_0000"),
    "device_available": ("responses/device_available.json", "EN300_device_available"),
    "ecomax_parameters": ("responses/ecomax_parameters.json", "EM350P2_parameters"),
    # Parametry serwisowe 350P2-ZF (jedyny wpis w pliku, bez id) pasują do UID EM350P2.
    "service_parameters": ("parameters/ecomax_350p2_zf.json", None),
    "mixer_parameters": ("responses/mixer_parameters.json", "1_mixer_detected"),
    "thermostat_parameters": ("responses/thermostat_parameters.json",
                              "3_thermostats_connected"),
    "schedules": ("responses/schedules.json", "EM_heating_and_water_heater_schedule"),
    "alerts": ("responses/alerts.json", "alerts"),
    "regdata_schema": ("responses/regulator_data_schema.json", "EM350P2_data_schema"),
}


def load_payloads(directory: Path = TESTDATA) -> dict[str, bytes]:
    """Czyta ładunki z plików JSON testdata (pole message.items = hex w kawałkach)."""
    out = {}
    for name, (rel, entry_id) in PAYLOADS.items():
        entries = json.loads((Path(directory) / rel).read_text())
        entry = entries[0] if entry_id is None else \
            next(e for e in entries if e.get("id") == entry_id)
        out[name] = bytes.fromhex("".join(entry["message"]["items"]))
    return out


def _versions_span(payload: bytes, offset: int) -> tuple[int, int]:
    """Zwraca (początek, koniec) tabeli wersji ramek: bajt licznika + 3 B na wpis."""
    return offset, offset + 1 + 3 * payload[offset]


def read_versions(payload: bytes, offset: int) -> dict[int, int]:
    start, _ = _versions_span(payload, offset)
    return {payload[start + 1 + 3 * i]:
            payload[start + 2 + 3 * i] | (payload[start + 3 + 3 * i] << 8)
            for i in range(payload[start])}


def write_versions(payload: bytes, offset: int, versions: dict[int, int]) -> bytes:
    """Podmienia wersje tych wpisów tabeli, które występują w `versions`."""
    out = bytearray(payload)
    for i in range(payload[offset]):
        p = offset + 1 + 3 * i
        if out[p] in versions:
            v = versions[out[p]] & 0xFFFF
            out[p + 1], out[p + 2] = v & 0xFF, v >> 8
    return bytes(out)


# ─── Emulator ecoMAX ────────────────────────────────────────────────────────

class PlumEcomax:
    """Stan i zachowanie ecoMAX: feed(bajty) -> ramki odpowiedzi, tick() -> ramki
    cykliczne. Czas dostarcza wywołujący (sekundy, monotoniczny)."""

    # Odpowiedzi na żądania klienta: typ żądania -> nazwa ładunku (typ odpowiedzi
    # to zawsze typ żądania + 128).
    SIMPLE_RESPONSES = {
        REQ_UID: "uid",
        REQ_REGDATA_SCHEMA: "regdata_schema",
        REQ_ECOMAX_PARAMETERS: "ecomax_parameters",
        REQ_SERVICE_PARAMETERS: "service_parameters",
        REQ_MIXER_PARAMETERS: "mixer_parameters",
        REQ_THERMOSTAT_PARAMETERS: "thermostat_parameters",
        REQ_SCHEDULES: "schedules",
        REQ_ALERTS: "alerts",
        REQ_PASSWORD: "password",
        REQ_PROGRAM_VERSION: "program_version",
        REQ_CHECK_DEVICE: "device_available",
    }
    # Zapisy: ramka odpowiedzi jest pusta (potwierdzenie).
    WRITES = {REQ_SET_ECOMAX_PARAMETER, REQ_SET_SERVICE_PARAMETER,
              REQ_SET_MIXER_PARAMETER, REQ_SET_THERMOSTAT_PARAMETER, REQ_ECOMAX_CONTROL}

    def __init__(self, payloads: dict[str, bytes] | None = None, interval: float = 1.0,
                 poll_interval: float = 5.0, bad_crc_rate: float = 0.0,
                 drop_rate: float = 0.0, seed: int | None = None, log=None,
                 require_start_master: bool = False):
        self.payloads = dict(payloads if payloads is not None else load_payloads())
        self.interval = interval
        self.poll_interval = poll_interval
        self.bad_crc_rate = bad_crc_rate
        self.drop_rate = drop_rate
        self.require_start_master = require_start_master
        self.master_started = False         # klient wysłał StartMaster (ważne przy require_start_master)
        self.received: list[Frame] = []     # każda poprawna ramka odebrana od klienta
        self.rng = random.Random(seed)
        self.log = log                      # log(direction, data, note) albo None
        self.parser = FrameParser()
        self.client: int | None = None      # adres klienta po pierwszej ramce
        self.writes: list[tuple[str, bytes]] = []
        self.client_replies: list[Frame] = []
        self.requests_served = 0
        # Wspólna tabela wersji ramek dla obu komunikatów (inaczej klient widziałby
        # naprzemiennie różne wersje i dopytywał bez końca). Wartości regdata mają
        # pierwszeństwo, 56 (zmiany parametrów) jest tylko w SensorData.
        self.versions = (read_versions(self.payloads["sensor_data"], 0)
                         | read_versions(self.payloads["regulator_data"], 4))
        self.params = bytearray(self.payloads["ecomax_parameters"])
        self._next_cycle = 0.0
        self._next_poll = 0.0
        self.started = False

    # -- cykl życia ---------------------------------------------------------

    def reset_link(self):
        """Nowe połączenie: czyści parser i harmonogram, zachowuje zapisane dane."""
        self.parser.reset()
        self.client = None
        self.started = False
        self.master_started = False

    def _note(self, direction: str, data: bytes, note: str = ""):
        if self.log:
            self.log(direction, data, note)

    # -- ramki nadawane -----------------------------------------------------

    def _emit(self, recipient: int, frame_type: int, payload: bytes = b"") -> bytes:
        raw = build_frame(recipient, ADDR_ECOMAX, frame_type, payload)
        note = FRAME_NAMES.get(frame_type, str(frame_type))
        if self.bad_crc_rate and self.rng.random() < self.bad_crc_rate:
            raw = raw[:-2] + bytes([raw[-2] ^ 0xFF, raw[-1]])
            note += " (zły CRC)"
        self._note("TX", raw, note)
        return raw

    def regulator_data(self) -> bytes:
        return write_versions(self.payloads["regulator_data"], 4, self.versions)

    def sensor_data(self) -> bytes:
        return write_versions(self.payloads["sensor_data"], 0, self.versions)

    def tick(self, now: float) -> list[bytes]:
        """Ramki, które ecoMAX nadaje sam: RegulatorData (broadcast), SensorData
        do znanego klienta, a okresowo ProgramVersion i CheckDevice do 0x56."""
        out: list[bytes] = []
        if not self.started:
            self.started = True
            self._next_cycle = self._next_poll = now
        if now >= self._next_cycle:
            self._next_cycle = now + self.interval
            out.append(self._emit(ADDR_ALL, MSG_REGULATOR_DATA, self.regulator_data()))
            if self.client is not None and self._master_ok():
                out.append(self._emit(self.client, MSG_SENSOR_DATA, self.sensor_data()))
        if now >= self._next_poll:
            self._next_poll = now + self.poll_interval
            if self._master_ok():
                out.append(self._emit(ADDR_ECONET, REQ_PROGRAM_VERSION))
                out.append(self._emit(ADDR_ECONET, REQ_CHECK_DEVICE))
        return out

    def _master_ok(self) -> bool:
        return self.master_started or not self.require_start_master

    # -- ramki odbierane ----------------------------------------------------

    def feed(self, data: bytes, now: float) -> list[bytes]:
        """Przetwarza bajty z łącza; zwraca ramki odpowiedzi do wysłania."""
        out: list[bytes] = []
        for item in self.parser.feed(data, now):
            if isinstance(item, Frame):
                self.received.append(item)
                self._note("RX", build_frame(item.recipient, item.sender, item.frame_type,
                                             item.payload, item.sender_type, item.version),
                           item.name)
                out += self.handle(item)
            else:
                text, raw = item
                self._note("RX", raw, f"odrzucone: {text}")
        return out

    def handle(self, f: Frame) -> list[bytes]:
        if f.recipient not in (ADDR_ECOMAX, ADDR_ALL) or f.sender == ADDR_ECOMAX:
            return []                       # nie do nas (albo nasze własne echo)
        if f.sender == ADDR_ECONET or self.client is None:
            self.client = f.sender
        t = f.frame_type
        if t == REQ_START_MASTER:
            self.master_started = True
        elif t == REQ_STOP_MASTER:
            self.master_started = False
        elif not self._master_ok():
            self._note("--", b"", f"ignoruję {f.name}: brak StartMaster")
            return []
        if t in (RESP_DEVICE_AVAILABLE, RESP_PROGRAM_VERSION):
            self.client_replies.append(f)   # odpowiedź klienta na nasz poll
            return []
        if t in (REQ_START_MASTER, REQ_STOP_MASTER):
            return []                       # bez odpowiedzi
        if t in self.WRITES:
            return self._write(f)
        if t in self.SIMPLE_RESPONSES:
            if self.drop_rate and self.rng.random() < self.drop_rate:
                self._note("--", b"", f"pominięto odpowiedź na {f.name}")
                return []
            self.requests_served += 1
            payload = self.params if t == REQ_ECOMAX_PARAMETERS else \
                self.payloads[self.SIMPLE_RESPONSES[t]]
            return [self._emit(f.sender, t + 128, bytes(payload))]
        self._note("--", b"", f"nieobsługiwana ramka {f.frame_type}")
        return []

    def _write(self, f: Frame) -> list[bytes]:
        """Zapis parametru: zapamiętaj, zaloguj, odpowiedz pustą ramką +128."""
        self.writes.append((f.name, f.payload))
        self._note("--", f.payload, f"zapis {f.name}: {f.payload.hex(' ')}")
        if f.frame_type == REQ_SET_ECOMAX_PARAMETER and len(f.payload) >= 2:
            index, value = f.payload[0], f.payload[1]
            pos = 3 + 3 * index
            if pos < len(self.params) and index < self.params[2]:
                self.params[pos] = value
                self.versions[REQ_PARAMETER_CHANGES] = \
                    (self.versions.get(REQ_PARAMETER_CHANGES, 0) + 1) & 0xFFFF
            else:
                self._note("--", b"", f"parametr {index} poza tabelą, nie zmieniono")
        return [self._emit(f.sender, f.frame_type + 128)]

    def parameter_value(self, index: int) -> int:
        return self.params[3 + 3 * index]


# ─── Łącza i pętla ──────────────────────────────────────────────────────────

class LinkClosed(Exception):
    """Druga strona zamknęła łącze (TCP)."""


class SerialLink:
    def __init__(self, ser):
        self.ser = ser

    def read_some(self, timeout: float) -> bytes:
        self.ser.timeout = timeout
        data = self.ser.read(1)
        if data and self.ser.in_waiting:
            data += self.ser.read(self.ser.in_waiting)
        return data

    def write(self, data: bytes):
        self.ser.write(data)
        self.ser.flush()


class SocketLink:
    def __init__(self, sock: socket.socket):
        self.sock = sock

    def read_some(self, timeout: float) -> bytes:
        self.sock.settimeout(timeout)
        try:
            data = self.sock.recv(4096)
        except socket.timeout:
            return b""
        except OSError as e:
            raise LinkClosed(str(e)) from e
        if not data:
            raise LinkClosed("połączenie zamknięte")
        return data

    def write(self, data: bytes):
        try:
            self.sock.sendall(data)
        except OSError as e:
            raise LinkClosed(str(e)) from e


def serve(link, emu: PlumEcomax, log=None, stop=lambda: False, clock=time.monotonic,
          poll_s: float = 0.02, idle_s: float = 0.0):
    """Pętla łącza: czyta bajty, odpowiada, nadaje ramki cykliczne.
    `log(ms, kierunek, bajty, opis)`; LinkClosed kończy pętlę.

    `idle_s` > 0 = słuchaj przed nadawaniem i nadawaj po jednej ramce: każda
    ramka czeka, aż od ostatniego bajtu na linii (odebranego albo własnego
    nadanego) minie `idle_s`. Półdupleks RS485: nadawanie w trakcie cudzej
    ramki psuje obie, a prawdziwy master czeka na odpowiedź przed następnym
    zapytaniem. Odpowiedź spóźnia się wtedy o <= idle_s + poll_s."""
    t0 = clock()
    if log:
        emu.log = lambda d, data, note="": log((clock() - t0) * 1000.0, d, data, note)
    emu.reset_link()
    pending: list[bytes] = []
    last_activity = float("-inf")
    while not stop():
        data = link.read_some(poll_s)
        now = clock()
        if data:
            last_activity = now
            pending += emu.feed(data, now)
        pending += emu.tick(now)
        if not idle_s:
            for raw in pending:
                link.write(raw)
            pending = []
        elif pending and now - last_activity >= idle_s:
            link.write(pending.pop(0))   # write() czeka na koniec nadawania
            last_activity = clock()


def serve_tcp(listener: socket.socket, emu: PlumEcomax, log=None, stop=lambda: False):
    """Serwer TCP: jeden klient naraz, po rozłączeniu czeka na następnego."""
    listener.settimeout(0.2)
    while not stop():
        try:
            conn, addr = listener.accept()
        except socket.timeout:
            continue
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        if log:
            log(0.0, "--", b"", f"klient TCP {addr[0]}:{addr[1]}")
        try:
            serve(SocketLink(conn), emu, log=log, stop=stop)
        except LinkClosed:
            if log:
                log(0.0, "--", b"", "klient TCP rozłączony")
        finally:
            conn.close()


def _make_log(enabled: bool):
    if not enabled:
        return None

    def log(ms, direction, data, note=""):
        print(f"{ms:10.1f} ms {direction} {data.hex(' ').upper()}  {note}".rstrip(),
              file=sys.stderr, flush=True)
    return log


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Emulator regulatora Plum ecoMAX")
    ap.add_argument("--port", help="port szeregowy, np. /dev/ttyUSB0")
    ap.add_argument("--tcp", metavar="HOST:PORT", help="serwer TCP zamiast portu")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--log", action="store_true", help="hex każdej ramki RX/TX na stderr")
    ap.add_argument("--interval", type=float, default=1.0)
    ap.add_argument("--poll-interval", type=float, default=5.0)
    ap.add_argument("--bad-crc-rate", type=float, default=0.0)
    ap.add_argument("--drop-rate", type=float, default=0.0)
    ap.add_argument("--seed", type=int)
    ap.add_argument("--idle-ms", type=float, default=0.0,
                    help="nadawaj dopiero po tylu ms ciszy na linii (0 = od razu)")
    ap.add_argument("--require-start-master", action="store_true",
                    help="bez StartMaster od klienta: brak pytań do 0x56 i brak SensorData")
    ap.add_argument("--testdata", type=Path, default=TESTDATA)
    a = ap.parse_args(argv)
    if bool(a.port) == bool(a.tcp):
        ap.error("podaj dokładnie jedno z --port, --tcp")
    emu = PlumEcomax(load_payloads(a.testdata), a.interval, a.poll_interval,
                     a.bad_crc_rate, a.drop_rate, a.seed,
                     require_start_master=a.require_start_master)
    log = _make_log(a.log)
    try:
        if a.tcp:
            host, _, port = a.tcp.rpartition(":")
            listener = socket.create_server((host or "0.0.0.0", int(port)))
            print(f"plum_sim: nasłuch TCP {host}:{port}", file=sys.stderr)
            serve_tcp(listener, emu, log)
        else:
            import serial  # pyserial, tylko dla trybu --port
            ser = serial.Serial(a.port, a.baud, bytesize=8, parity="N", stopbits=1)
            print(f"plum_sim: {a.port} {a.baud} 8N1", file=sys.stderr)
            serve(SerialLink(ser), emu, log, idle_s=a.idle_ms / 1000.0)
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
