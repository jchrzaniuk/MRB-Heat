#!/usr/bin/env python3
"""Generuje tests/poll_fixture.h: bajty ładunków 176 i 192 z PyPlumIO (wyrocznia).

  /opt/homebrew/bin/python3 -I lib/plumframe/tools/poll_fixture_gen.py \
      KATALOG_PYPLUMIO > lib/plumframe/tests/poll_fixture.h

KATALOG_PYPLUMIO: klon https://github.com/denpamusic/PyPlumIO. Wynik jest zapisany w repo,
żeby testy nie wymagały PyPlumIO.
Wymaga Pythona >= 3.10 (dataclass slots). Pakiet pyplumio ładujemy bez __init__
(ten ciągnie transport szeregowy, zbędny do samych struktur).
Wersja programu we wsadzie to 0.6.0 (kPollProgramVersion w read_only_client.cpp).
"""
import sys
import types
from pathlib import Path

if len(sys.argv) != 2:
    sys.exit("użycie: poll_fixture_gen.py KATALOG_PYPLUMIO")
root = Path(sys.argv[1]).resolve()
pkg = types.ModuleType("pyplumio")
pkg.__path__ = [str(root / "pyplumio")]
sys.modules["pyplumio"] = pkg

from pyplumio.structures.network_info import NetworkInfoStructure  # noqa: E402
from pyplumio.structures.program_version import ProgramVersionStructure, VersionInfo  # noqa: E402


class _Frame:  # struktury czytają tylko frame.sender
    sender = 0x56


def arr(name: str, data: bytes) -> str:
    rows = []
    for i in range(0, len(data), 12):
        rows.append("    " + ", ".join(f"0x{b:02X}" for b in data[i:i + 12]) + ",")
    return f"constexpr uint8_t {name}[] = {{\n" + "\n".join(rows) + "\n};"


net = NetworkInfoStructure(_Frame()).encode({})
ver = ProgramVersionStructure(_Frame()).encode({"version": VersionInfo(software="0.6.0")})

print(f"""// GENEROWANY plik: lib/plumframe/tools/poll_fixture_gen.py (nie edytuj ręcznie).
// Źródło bajtów: PyPlumIO (https://github.com/denpamusic/PyPlumIO, MIT):
//  - ładunek 176 (DeviceAvailable): NetworkInfoStructure.encode({{}}) z domyślnym NetworkInfo
//    (pyplumio/structures/network_info.py; EncryptionType.NONE = 1),
//  - ładunek 192 (ProgramVersion): ProgramVersionStructure.encode(VersionInfo(software="0.6.0"))
//    z nadawcą 0x56 (pyplumio/structures/program_version.py).
// Bajty są zapisane na stałe, żeby testy nie wymagały PyPlumIO. Test porównuje z nimi
// to, co nadaje wsad (bajt w bajt).
#ifndef PLUMFRAME_TESTS_POLL_FIXTURE_H
#define PLUMFRAME_TESTS_POLL_FIXTURE_H

#include <cstdint>

namespace plumframe_fixture {{

{arr("kPyPlumIoDeviceAvailablePayload", net)}

{arr("kPyPlumIoProgramVersionPayload", ver)}

}}  // namespace plumframe_fixture

#endif""")
