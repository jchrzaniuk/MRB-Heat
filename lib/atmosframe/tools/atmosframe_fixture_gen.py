#!/usr/bin/env python3
"""Generuje fixtures: syntetyczne strumienie ATMOSNET (deterministyczne, SEED).

  tests/fixtures/synthetic.bin   ramkowanie: celowe uszkodzenia, losowe payloady
  tests/fixtures/telemetry.bin   telemetria: poprawne payloady C0/FFC0FF/wyświetlacza z
                                 przypadkami brzegowymi i losowymi mutacjami

  .venv/bin/python lib/atmosframe/tools/atmosframe_fixture_gen.py            # zapisuje pliki
  .venv/bin/python lib/atmosframe/tools/atmosframe_fixture_gen.py --check    # czy pliki są aktualne

Ramki powstają przez pyatmos_serial.protocol.frame.encode_frame (py-atmos-serial 61c5e27),
uszkodzenia są ręczne. Deterministyczne (SEED). Wynik interpretuje wyrocznia
(atmosframe_oracle.py), więc zawartość nie musi być "poprawna", tylko stała.
"""
from __future__ import annotations

import argparse
import random
import struct
import sys
from pathlib import Path

try:
    from pyatmos_serial.protocol.crc import header_crc, payload_crc
    from pyatmos_serial.protocol.frame import encode_frame
    from pyatmos_serial.protocol.half import quantity_to_half
except ImportError:
    sys.exit("brak pyatmos_serial; uruchom przez .venv/bin/python (pip install py-atmos-serial@61c5e27)")

HERE = Path(__file__).resolve().parent
OUT = HERE.parent / "tests/fixtures/synthetic.bin"
OUT_TELEMETRY = HERE.parent / "tests/fixtures/telemetry.bin"
SEED = 20261213
SEED_TELEMETRY = 20261214
SYNC = b"\xee\xbb"


def noise(rng: random.Random, n: int, allow_ee: bool = False) -> bytes:
    """Losowe bajty; domyślnie bez 0xEE, żeby śmieci nie tworzyły przypadkowego sync."""
    out = bytearray()
    while len(out) < n:
        b = rng.randrange(256)
        if b == 0xEE and not allow_ee:
            continue
        out.append(b)
    return bytes(out)


def rand_frame(rng: random.Random, kind: int | None = None, plen: int | None = None) -> bytes:
    kind = rng.choice([1, 2, 4, 0xF]) if kind is None else kind
    payload = b""
    if kind in (1, 2):
        plen = rng.choice([1, 2, 3, 8, 17, 64, 255, 256]) if plen is None else plen
        payload = bytes(rng.randrange(256) for _ in range(plen))
    return encode_frame(sequence=rng.randrange(16), kind=kind,
                        address=rng.choice([0x0308C2, 0x05041A, 0x0B0001, 0x000010, 0xFFC0FF,
                                            rng.randrange(1 << 24)]),
                        payload=payload)


def raw_header(typ: int, address: int, length: int, crc: int | None = None) -> bytes:
    head = bytes([typ]) + address.to_bytes(3, "big") + bytes([length])
    return SYNC + head + bytes([header_crc(head) if crc is None else crc])


def build() -> bytes:
    rng = random.Random(SEED)
    out = bytearray()

    def add(b: bytes) -> None:
        out.extend(b)

    # 1. Śmieci na początku, potem po jednej ramce każdego rodzaju i skrajnych rozmiarów.
    add(noise(rng, 5))
    for kind in (1, 2, 4, 0xF):
        add(rand_frame(rng, kind))
    add(rand_frame(rng, 1, 1))
    add(rand_frame(rng, 2, 256))   # największa ramka: 266 B
    add(rand_frame(rng, 1, 255))
    # 2. Ramki 4/F z niezerowym polem długości (parser ma je ignorować).
    add(raw_header(0x54, 0x0B0001, 0x77))
    add(raw_header(0x2F, 0x000010, 0xFF))
    # 3. Zły CRC nagłówka (zmieniony bajt adresu), potem dobra ramka.
    f = bytearray(rand_frame(rng, 1, 20)); f[4] ^= 0x40; add(bytes(f))
    add(rand_frame(rng, 2, 9))
    # 4. Zły rodzaj przy poprawnym CRC nagłówka (0, 3, 5, 0xE), z doklejonym "payloadem".
    for typ in (0x30, 0x13, 0x25, 0xAE):
        add(raw_header(typ, rng.randrange(1 << 24), 5) + noise(rng, 7))
        add(rand_frame(rng, 1, 4))
    # 5. Zły CRC payloadu (ostatni i pierwszy bajt payloadu), po nim dobre ramki.
    f = bytearray(rand_frame(rng, 1, 12)); f[-1] ^= 0x01; add(bytes(f))
    f = bytearray(rand_frame(rng, 2, 12)); f[8] ^= 0x80; add(bytes(f))
    add(rand_frame(rng, 1, 3)); add(rand_frame(rng, 4))
    # 6. EE BB w środku payloadu (poprawnej ramki) i na jego końcu.
    for payload in (b"\x01\xee\xbb\x02", b"\xee\xbb" * 5, b"\x00\x00\xee\xbb", b"\xee", b"\xee\xee\xbb\xbb"):
        add(encode_frame(sequence=rng.randrange(16), kind=1, address=0x05041A, payload=payload))
    # 7. Dobra ramka ukryta w uszkodzonej: pozornie długa ramka z uszkodzonym CRC nagłówka,
    #    wewnątrz której leży poprawna ramka (sync ramki zewnętrznej zostaje odrzucony).
    inner = rand_frame(rng, 1, 30)
    add(raw_header(0x21, 0x0308C2, 200, crc=0x00) + noise(rng, 3) + inner + rand_frame(rng, 2, 5))
    # to samo, ale ramka zewnętrzna ma dobry nagłówek i zły CRC payloadu
    outer_payload = noise(rng, 6) + rand_frame(rng, 2, 14) + noise(rng, 4)
    outer = bytearray(encode_frame(sequence=3, kind=1, address=0x0B0001, payload=outer_payload))
    outer[-2] ^= 0xFF
    add(bytes(outer)); add(rand_frame(rng, 1, 2))
    # 8. Śmieci między ramkami: krótkie, długie (kilka kawałków), pojedyncze EE, EE EE BB.
    add(noise(rng, 1)); add(rand_frame(rng, 4))
    add(noise(rng, 200)); add(rand_frame(rng, 1, 6))
    add(b"\xee" + noise(rng, 3)); add(rand_frame(rng, 0xF))
    add(b"\xee\xee" + rand_frame(rng, 2, 4))
    add(b"\xee\xbb\xee\xbb" + rand_frame(rng, 1, 4))
    add(SYNC + noise(rng, 3)); add(rand_frame(rng, 1, 7))   # sync + za krótki nagłówek, potem ramka
    # 9. Długa seria losowych ramek z losowymi uszkodzeniami.
    for _ in range(300):
        r = rng.random()
        f = bytearray(rand_frame(rng))
        if r < 0.10:
            f[rng.randrange(2, 8)] ^= 1 << rng.randrange(8)       # nagłówek (CRC albo rodzaj)
        elif r < 0.20 and len(f) > 8:
            f[rng.randrange(8, len(f))] ^= 1 << rng.randrange(8)  # payload albo CRC-16
        elif r < 0.27:
            del f[rng.randrange(1, len(f)):]                       # ucięta ramka
        elif r < 0.35:
            add(noise(rng, rng.randrange(1, 90), allow_ee=rng.random() < 0.3))
        add(bytes(f))
    # 10. Ucięty ogon: nagłówek i połowa payloadu ramki, której nie ma kto dokończyć.
    f = rand_frame(rng, 1, 40)
    add(f[:8 + 15])
    return bytes(out)

# --- fixture telemetrii ---------------------------------------------------------------

ADDR_DISPLAY, ADDR_WG, ADDR_REPLY = 0x000010, 0x0B0001, 0xFFC0FF
PREFIX = b"\x08\x05\x06\x10"


def h(value: float) -> int:
    return quantity_to_half(value)


def tag(t: int, data: bytes) -> bytes:
    return bytes([t, len(data) + 2]) + data


def t2_outdoor(af: int, mn: int, mx: int) -> bytes:
    return tag(2, bytes([0, 0, 0]) + struct.pack("<HHH", af, mn, mx))


def t2_room(sub: int, temp: int, humid: int, comfort: int, reduced: int, size: int = 21) -> bytes:
    d = bytearray(size)
    d[0] = sub
    struct.pack_into("<HH", d, 2, temp, humid)
    if size >= 21:
        struct.pack_into("<HH", d, 17, comfort, reduced)
    return tag(2, bytes(d))


def t3_rtc(flags=1, hour=13, minute=45, second=7, day=13, month=12, year=2026, weekday=7, size=11) -> bytes:
    d = struct.pack("<BBBBBBHB", flags, hour, minute, second, day, month, year, weekday)
    return tag(3, d + bytes(size - 11) if size >= 11 else d[: size - 2])


def c0(*tags: bytes, head: bytes = b"\xc0\x00\x00\x00\x00\x00") -> bytes:
    return head + b"".join(tags)


def record(caption: int, body: bytes, first: int = 0x0400, second: int = 0, group: int = 1,
           style: int = 0, option: int = 0, term: int = 0) -> bytes:
    return struct.pack("<BBBHHHB", style, option, group, first, second, caption, len(body)) + body + bytes([term])


def onoff(caption: int, on: bool, ref: int | None = None) -> bytes:
    return record(caption, b"\xff" + struct.pack("<H", ref if ref is not None else (2008 if on else 2007)))


def page(records: bytes, cursor: int = 1) -> bytes:
    env = struct.pack("<H", cursor) + (b"" if cursor & 0x7FFF else bytes(5))
    return PREFIX + env + records


def display_cycle(outdoor: str, boiler: str, pump_on: bool) -> list[bytes]:
    """Jeden cykl stron wyświetlacza (kilka stron po kilka linii)."""
    p1 = (record(1014, outdoor.encode()) + record(1016, b"112,0`C") + record(1091, boiler.encode())
          + record(1080, b"55,5`C") + record(1052, b"48,0`C") + onoff(1205, pump_on))
    p2 = (record(1087, b"41,5`C") + record(1321, b"41,5`C / 45,0`C") + record(1313, b"37 %")
          + record(1283, b"--- / 21,0`C") + record(1183, b"-1,0`C / 3,5`C") + onoff(1297, True)
          + onoff(1266, pump_on) + onoff(1260, not pump_on))
    return [page(p1, 1), page(p2, 0x8001)]


def build_telemetry() -> bytes:
    rng = random.Random(SEED_TELEMETRY)
    out = bytearray()
    seq = [0]
    templates: list[tuple[int, int, bytes]] = []  # (rodzaj, adres, payload) do mutacji

    def add(kind: int, addr: int, payload: bytes, mutable: bool = True) -> None:
        seq[0] = (seq[0] + 1) % 16
        out.extend(encode_frame(sequence=seq[0], kind=kind, address=addr, payload=payload))
        if mutable and payload:
            templates.append((kind, addr, payload))

    # 1. C0 do WG1000: komplet i przypadki brzegowe.
    add(1, ADDR_WG, c0(t2_outdoor(h(-12.3), h(-18.7), h(3.4)), t3_rtc()))
    add(1, ADDR_WG, c0(t2_outdoor(h(5.0), 0, 0)))                      # min/max: brak czujnika
    add(1, ADDR_WG, c0(t2_outdoor(0, h(-1.0), 0)))                     # brak temperatury bieżącej
    add(1, ADDR_WG, c0(t2_outdoor(0, 0, 0)))                           # same zera: brak obserwacji
    for sub in (1, 2, 3, 4):
        add(1, ADDR_WG, c0(t2_room(sub, h(19.5 + sub), h(40.0 + sub), h(21.0), h(17.5))))
    add(1, ADDR_WG, c0(t2_room(2, 0, h(55.5), 0, h(16.0))))            # brak temperatury i komfortu
    add(1, ADDR_WG, c0(t2_room(1, h(-3.5), h(0.5), h(-1.0), h(-0.5))))  # ujemne
    add(1, ADDR_WG, c0(t2_room(1, 0x4010, 0x0010, 0x8010, 0xFFFF)))    # połówki (zaokr. do parzystej) i skrajne
    add(1, ADDR_WG, c0(t2_room(3, 0x1010, 0x2030, 0x3050, 0x7FF0)))
    add(1, ADDR_WG, c0(t2_room(5, h(52.3), 0x0000, h(50.0), h(48.5))))  # sub 5: CWU, komfort kanał 5, kocioł
    add(1, ADDR_WG, c0(t2_room(5, 0, 0, 0, 0)))
    add(1, ADDR_WG, c0(t2_room(6, h(20), h(40), h(21), h(17))))        # nieznany sub
    add(1, ADDR_WG, c0(t2_room(2, h(20), h(40), h(21), h(17), size=20)))  # za krótki (20 B): brak obserwacji
    add(1, ADDR_WG, c0(t2_room(2, h(20), h(40), h(21), h(17), size=25)))  # dłuższy niż 21
    add(1, ADDR_WG, c0(tag(1, b"\x00" * 4), tag(7, b"abc"), t3_rtc(flags=0, year=2027, weekday=1),
                       t2_outdoor(h(8.5), h(7.0), h(9.5))))              # nieznane tagi, kolejność tagów
    add(1, ADDR_WG, c0(t3_rtc(size=12)))                               # rtc o rozmiarze 12: pomijany
    add(1, ADDR_WG, c0(t3_rtc(size=10)))
    add(1, ADDR_WG, c0(t2_outdoor(h(1.0), h(0.5), h(2.0))[:-3]))       # ucięty tag na końcu
    add(1, ADDR_WG, c0(t2_outdoor(h(1.5), h(0.5), h(2.0)), b"\x02\x01"))  # rozmiar < 2: koniec
    add(1, ADDR_WG, c0(t2_outdoor(h(2.5), h(0.5), h(2.0)), b"\x02"))   # pojedynczy bajt na końcu
    add(1, ADDR_WG, b"\xc0\x00\x00\x00\x00")                           # za krótki
    add(1, ADDR_WG, b"\xc0\x01\x00\x00\x00\x00" + t2_outdoor(h(1.0), 0, 0))  # zły prefiks
    add(2, ADDR_WG, c0(t2_outdoor(h(1.0), 0, 0)), mutable=False)       # zły rodzaj
    add(1, 0x0308C2, c0(t2_outdoor(h(1.0), 0, 0)), mutable=False)      # zły adres
    add(4, ADDR_WG, b"", mutable=False)

    # 2. Odpowiedzi na FFC0FF.
    add(2, ADDR_REPLY, b"\x00\x0b\x00\x00" + struct.pack(">HH", h(20.5), h(45.5)))
    add(2, ADDR_REPLY, b"\x00\x0b\x00\x00" + struct.pack(">HH", h(-2.5), 0))
    add(2, ADDR_REPLY, b"\x00\x0b\x01\x02" + struct.pack(">HH", 0, h(33.0)) + b"\x99")
    add(2, ADDR_REPLY, b"\x00\x0b\x00\x00" + struct.pack(">HH", 0, 0))          # same zera
    add(2, ADDR_REPLY, b"\x00\x0b\x00\x00\x12")                                 # za krótki
    add(2, ADDR_REPLY, b"\x02\x03" + struct.pack("<HH", h(22.0), h(51.0)))
    add(2, ADDR_REPLY, b"\x02\x03" + struct.pack("<HH", 0x4010, 0) + b"\x01\x02")
    add(2, ADDR_REPLY, b"\x02\x03\x00\x00\x00")
    add(2, ADDR_REPLY, b"\x00")                                                 # samo potwierdzenie
    add(2, ADDR_REPLY, b"\x03\x03" + struct.pack("<HH", h(22.0), h(51.0)))      # inny prefiks
    add(1, ADDR_REPLY, b"\x02\x03" + struct.pack("<HH", h(22.0), h(51.0)), mutable=False)  # zły rodzaj

    # 3. Wyświetlacz: cykle, zmiana wartości w oknie, powtórzenia.
    for outdoor, boiler, pump in (("-4,5`C", "63,5`C", True), ("-4,5`C", "63,5`C", True),
                                  ("-4,0`C", "64,0`C", False), ("---", "64,0`C", False)):
        for pg in display_cycle(outdoor, boiler, pump):
            add(1, ADDR_DISPLAY, pg)
    # Strony pozbawione linii (tylko koperta), potem znów ta sama wartość: nic nowego w oknie.
    add(1, ADDR_DISPLAY, page(b"", 1))
    add(1, ADDR_DISPLAY, page(b"", 0))
    add(1, ADDR_DISPLAY, PREFIX)                               # sama koperta (4 B)
    add(1, ADDR_DISPLAY, PREFIX + b"\x01")                     # 5 B
    add(1, ADDR_DISPLAY, PREFIX + b"\x01\x00")                 # 6 B, kursor 1
    add(1, ADDR_DISPLAY, PREFIX + b"\x00\x00" + bytes(3))      # 9 B, kursor 0: za krótko na 11
    add(1, ADDR_DISPLAY, PREFIX + b"\x00\x00" + bytes(5))      # dokładnie 11 B
    # Rekordy strukturalne bez zakresu skanera (first = 0): tylko z samej strony.
    add(1, ADDR_DISPLAY, page(record(1014, b"7,5`C", first=0) + record(1016, b"95,0\xb0C", first=0), 3))
    # Zapasowe kody kanałów AF..VI5 (skaner znajdzie tylko te z first w zakresie).
    names = ["21,5`C", "-3,2`C", "+4,0`C", "5`C", "6.5 `C", "7,25\xb0C", " 8,0 `C ", "9,0", "10,0`C/11,0`C",
             "x12,0`C", "13,`C", "14,5 `C"]
    fall = b""
    for i, txt in enumerate(names):
        fall += record(900 + i, txt.encode("latin-1"), first=0x0627 + i)
    add(1, ADDR_DISPLAY, page(fall, 1))
    sec = b"".join(record(950 + i, f"{20 + i},5`C".encode(), first=0x0100, second=0x0627 + i) for i in range(12))
    add(1, ADDR_DISPLAY, page(sec, 1))                          # second poza zakresem skanera? first=0x100: poza
    add(1, ADDR_DISPLAY, page(record(1614 + 0, b"15,0`C", first=1614) + record(960, b"16,0`C", first=1614, second=0x062C), 1))
    # Wartości on/off: zła referencja, nieznany opis, sąsiednie liczby w tekście.
    add(1, ADDR_DISPLAY, page(onoff(1205, True, ref=0x1234) + onoff(5555 % 2000 + 1000, True) + onoff(1346, True)
                              + onoff(1266, False) + onoff(1260, True), 1))
    add(1, ADDR_DISPLAY, page(record(1014, b"T: 21,5 `C") + record(1016, b"-0,0`C") + record(1035, b"1,234`C")
                              + record(1041, b"0,125") + record(1042, b"--5") + record(1043, b"abc 12.5.7")
                              + record(1270, b"1234 h") + record(1092, b"9,99999999999`C"), 1))
    # Zepsuty terminator: strona strukturalnie odpada, skaner nadal widzi linie.
    bad = record(1014, b"11,0`C") + record(1016, b"22,0`C", term=7) + record(1091, b"33,0`C")
    add(1, ADDR_DISPLAY, page(bad, 1))
    # Linia przecięta między stronami (po jednej, w środku nagłówka rekordu i w środku tekstu).
    region = (record(1014, b"-7,5`C") + record(1091, b"71,5`C") + record(1080, b"58,0`C")
              + record(1313, b"61 %") + onoff(1205, True))
    for cut in (len(record(1014, b"-7,5`C")) + 5, len(record(1014, b"-7,5`C")) + 12,
                len(record(1014, b"-7,5`C")) + len(record(1091, b"71,5`C")) + 3):
        add(1, ADDR_DISPLAY, page(region[:cut], 1))
        add(1, ADDR_DISPLAY, page(region[cut:], 1))
        add(1, ADDR_DISPLAY, page(b"", 1))
    # Wyjście poza okno 12 stron: stara linia wypada, a nowa ma inną wartość.
    add(1, ADDR_DISPLAY, page(record(1014, b"1,0`C"), 1))
    for _ in range(13):
        add(1, ADDR_DISPLAY, page(record(1091, b"50,0`C"), 1))
    add(1, ADDR_DISPLAY, page(record(1014, b"2,0`C"), 1))
    for pg in display_cycle("0,5`C", "60,0`C", True):
        add(1, ADDR_DISPLAY, pg)
    # Nie-wyświetlacz: inny prefiks, inny rodzaj, inny adres.
    add(1, ADDR_DISPLAY, b"\x08\x05\x06\x11" + b"\x01\x00" + record(1014, b"5,0`C"), mutable=False)
    add(2, ADDR_DISPLAY, page(record(1014, b"5,0`C")), mutable=False)
    add(1, 0x000011, page(record(1014, b"5,0`C")), mutable=False)

    # 4. Uszkodzenia warstwy ramek między ramkami (dekoder widzi tylko poprawne).
    out.extend(b"\x13\x37")
    bad_frame = bytearray(encode_frame(sequence=2, kind=1, address=ADDR_DISPLAY,
                                       payload=page(record(1014, b"99,0`C"), 1)))
    bad_frame[-1] ^= 0x55
    out.extend(bytes(bad_frame))

    # 5. Mutacje: losowe zmiany prawdziwych payloadów (wyrocznia rozstrzyga, co jest poprawne).
    pages = [t[2] for t in templates if t[1] == ADDR_DISPLAY]
    for _ in range(500):
        kind, addr, payload = rng.choice(templates)
        b = bytearray(payload)
        op = rng.randrange(7)
        if op == 0 and len(b) > 1:
            b[rng.randrange(len(b))] ^= 1 << rng.randrange(8)
        elif op == 1 and len(b) > 1:
            del b[rng.randrange(1, len(b)):]
        elif op == 2:
            b[rng.randrange(len(b) + 1):rng.randrange(len(b) + 1)] = bytes(rng.randrange(256) for _ in range(rng.randrange(1, 5)))
        elif op == 3 and addr == ADDR_DISPLAY:
            other = rng.choice(pages)
            b = bytearray(payload[:rng.randrange(6, len(payload) + 1)]) + other[6:]
        elif op == 4 and len(b) > 8:
            b[rng.randrange(6, len(b))] = rng.choice([0, 0xFF, 0x7F, 0x80])
        elif op == 5 and addr == ADDR_DISPLAY and len(b) > 12:
            b[4 + rng.randrange(2)] = rng.randrange(256)
        elif op == 6:
            b = bytearray(rng.randrange(256) for _ in range(rng.randrange(1, 40)))
            b[:2] = payload[:2]
        add(kind, addr, bytes(b[:256]), mutable=False)
    # 6. Ucięty ogon.
    out.extend(encode_frame(sequence=5, kind=1, address=ADDR_WG, payload=c0(t2_outdoor(h(1), 0, 0)))[:11])
    return bytes(out)


def main_check() -> int:
    """Dla wyroczni: 0, gdy plik fixture zgadza się z generatorem."""
    bad = 0
    for path, build_fn in ((OUT, build), (OUT_TELEMETRY, build_telemetry)):
        if not path.exists() or path.read_bytes() != build_fn():
            print(f"NIEAKTUALNY {path.name}; uruchom atmosframe_fixture_gen.py", file=sys.stderr)
            bad = 1
    return bad


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--check", action="store_true", help="porównaj plik z wynikiem generatora")
    a = ap.parse_args()
    if a.check:
        if main_check() != 0:
            return 1
        print(f"{OUT.name}, {OUT_TELEMETRY.name} aktualne")
        return 0
    OUT.parent.mkdir(parents=True, exist_ok=True)
    for path, build_fn in ((OUT, build), (OUT_TELEMETRY, build_telemetry)):
        data = build_fn()
        path.write_bytes(data)
        print(f"zapisano {path} ({len(data)} B)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
