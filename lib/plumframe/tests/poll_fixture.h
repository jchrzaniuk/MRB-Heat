// GENEROWANY plik: lib/plumframe/tools/poll_fixture_gen.py (nie edytuj ręcznie).
// Źródło bajtów: PyPlumIO (https://github.com/denpamusic/PyPlumIO, MIT):
//  - ładunek 176 (DeviceAvailable): NetworkInfoStructure.encode({}) z domyślnym NetworkInfo
//    (pyplumio/structures/network_info.py; EncryptionType.NONE = 1),
//  - ładunek 192 (ProgramVersion): ProgramVersionStructure.encode(VersionInfo(software="0.6.0"))
//    z nadawcą 0x56 (pyplumio/structures/program_version.py).
// Bajty są zapisane na stałe, żeby testy nie wymagały PyPlumIO. Test porównuje z nimi
// to, co nadaje wsad (bajt w bajt).
#ifndef PLUMFRAME_TESTS_POLL_FIXTURE_H
#define PLUMFRAME_TESTS_POLL_FIXTURE_H

#include <cstdint>

namespace plumframe_fixture {

constexpr uint8_t kPyPlumIoDeviceAvailablePayload[] = {
    0x01, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x01, 0x64, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
};

constexpr uint8_t kPyPlumIoProgramVersionPayload[] = {
    0xFF, 0xFF, 0x05, 0x7A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x00,
    0x00, 0x00, 0x56,
};

}  // namespace plumframe_fixture

#endif
