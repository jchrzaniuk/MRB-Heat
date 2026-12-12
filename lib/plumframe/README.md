# plumframe

Dekoder ramek magistrali Plum ecoMAX (RS-485, 115200 8N1) w C++17. Biblioteka nie zależy od ESPHome, Arduino ani STL, nie używa sterty ani wyjątków. Dekoder tylko odczytuje dane. Osobny moduł `read_only_client` (opcjonalny) decyduje, co wolno nadać w trybie odpytywania: tylko ramki 25, 85, 176, 192 (patrz niżej).

Rozpoznaje ramki i dekoduje:

- ProgramVersion (typ 192): wersja programu regulatora;
- SensorData (typ 53): temperatury, stan kotła, wyjścia, paliwo, moduły, sonda lambda, termostaty, mieszacze;
- RegulatorDataSchema (typ 213) i RegulatorData (typ 8): wartości opisane schematem regulatora.

Format ramek i nazwy pól odpowiadają projektowi PyPlumIO 0.7.11 (patrz `NOTICE`).

## Jak dołączyć

W CMake:

    add_subdirectory(lib/plumframe)
    target_link_libraries(moj_program PRIVATE plumframe)

Możesz też skopiować katalogi `include/` i `src/` do własnego projektu.

Budowanie z testami:

    cmake -S lib/plumframe -B build -DPLUMFRAME_BUILD_TESTS=ON
    cmake --build build
    ctest --test-dir build

## Przykład

    #include "plumframe/frame.h"
    #include "plumframe/sensor_data.h"

    static void on_event(void*, const plumframe::Event& ev) {
      if (ev.status != plumframe::Status::Ok) return;
      if (ev.frame.frame_type == plumframe::kFrameTypeSensorData) {
        plumframe::SensorData d;
        plumframe::decode_sensor_data(ev.frame.payload, ev.frame.payload_len, &d);
        if (d.has_temperature(0)) { /* d.temperatures[0]: temperatura kotła */ }
      }
    }

    plumframe::Parser parser(on_event, nullptr);
    parser.feed(bytes, n, millis());   // bajty z UART, w dowolnych kawałkach

`Parser::feed` wywołuje funkcję zwrotną dla każdej kompletnej ramki i każdego błędu. Wskaźniki w `Event` są ważne tylko wewnątrz funkcji zwrotnej. `stats()` zwraca liczniki ramek, błędów i bajtów.

Statusy zdarzeń:

| Status | Znaczenie |
|---|---|
| `ok` | poprawna ramka |
| `len` | rozmiar z nagłówka poza zakresem |
| `end` | brak bajtu końca ramki `0x16` |
| `crc` | zła suma kontrolna |
| `junk` | bajty między ramkami |

Po błędzie parser szuka początku następnej ramki, więc pojedyncze uszkodzenie nie gubi kolejnych ramek.

Gdy ramka jest urwana, dekodery zwracają odczytane pola i ustawiają `complete = false`. Za krótkie dane nie powodują błędu.

## Klient odpytywania (tylko do odczytu)

`read_only_client.h` to czysta logika (bez sterty i wyjątków): dostaje zdarzenia parsera i czas, a oddaje najwyżej jedną ramkę do nadania. Wszystkie ramki powstają w jednej funkcji, która odrzuca typy spoza listy `kPollAllowedTypes` = {25 StartMaster, 85 prośba o schemat, 176 DeviceAvailable, 192 ProgramVersion}; nadawca zawsze 0x56, odbiorca 0x45. Nie ma funkcji nadającej dowolny typ. Stany: `passive` (domyślny), `listening` (okno nasłuchu), `active`, `blocked_econet` (obca ramka od 0x56 albo obca 176/192 wyłącza nadawanie). Ładunki 176 i 192 porównuje test z bajtami z PyPlumIO (`tests/poll_fixture.h`, generator `tools/poll_fixture_gen.py`). Niesprawdzone na prawdziwym kotle.

## Format zrzutu

Jedna linia na zdarzenie: czas w milisekundach, status i bajty w zapisie szesnastkowym.

    12034 ok 68110045560530...16
    12290 crc 6811004556...
    12291 junk 0a0b0c

Linie zaczynające się od `#` są komentarzami (np. `#TX <czas> <hex>` to ramka nadana przez wsad w trybie odpytywania). Linia `#TRUNCATED` oznacza zrzut obcięty limitem rozmiaru. Funkcje: `dump_format_line` (zapis) i `dump_parse_line` (odczyt). Program `plumframe_dump totext PLIK` zamienia surowy strumień bajtów na zrzut, a `plumframe_dump stream --text PLIK` dekoduje zrzut do JSON.

## Ustawienia kompilacji

| Makro | Domyślnie | Znaczenie |
|---|---|---|
| `PLUMFRAME_MAX_FRAME_SIZE` | 1000 | największa ramka w bajtach |
| `PLUMFRAME_JUNK_CHUNK` | 64 | długość jednego zdarzenia `junk` |
| `PLUMFRAME_MAX_SCHEMA_ENTRIES` | 329 | największa liczba wpisów schematu RegulatorData |

Przy ustawieniach domyślnych `Parser` zajmuje ok. 1,1 kB RAM, a schemat z wartościami RegulatorData ok. 7 kB.

## Licencja

MIT (plik `LICENSE`). Dane w `tests/fixtures/pyplumio/` pochodzą z PyPlumIO (MIT), szczegóły w `NOTICE`.
