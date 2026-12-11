# plumframe

Dekoder ramek magistrali Plum ecoMAX (RS-485, 115200 8N1) w C++17. Biblioteka nie zależy od ESPHome, Arduino ani STL, nie używa sterty ani wyjątków. Tylko odczytuje dane.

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

## Format zrzutu

Jedna linia na zdarzenie: czas w milisekundach, status i bajty w zapisie szesnastkowym.

    12034 ok 68110045560530...16
    12290 crc 6811004556...
    12291 junk 0a0b0c

Linie zaczynające się od `#` są komentarzami. Linia `#TRUNCATED` oznacza zrzut obcięty limitem rozmiaru. Funkcje: `dump_format_line` (zapis) i `dump_parse_line` (odczyt). Program `plumframe_dump totext PLIK` zamienia surowy strumień bajtów na zrzut, a `plumframe_dump stream --text PLIK` dekoduje zrzut do JSON.

## Ustawienia kompilacji

| Makro | Domyślnie | Znaczenie |
|---|---|---|
| `PLUMFRAME_MAX_FRAME_SIZE` | 1000 | największa ramka w bajtach |
| `PLUMFRAME_JUNK_CHUNK` | 64 | długość jednego zdarzenia `junk` |
| `PLUMFRAME_MAX_SCHEMA_ENTRIES` | 329 | największa liczba wpisów schematu RegulatorData |

Przy ustawieniach domyślnych `Parser` zajmuje ok. 1,1 kB RAM, a schemat z wartościami RegulatorData ok. 7 kB.

## Licencja

MIT (plik `LICENSE`). Dane w `tests/fixtures/pyplumio/` pochodzą z PyPlumIO (MIT), szczegóły w `NOTICE`.
