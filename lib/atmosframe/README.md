# atmosframe

Ramkowanie strumieniowe magistrali ATMOSNET kotłów ATMOS (RS-485, 57600 8E1) w C++17. Biblioteka nie zależy od ESPHome, Arduino ani STL, nie używa sterty ani wyjątków. Dwie warstwy: ramkowanie (`frame.h`, payload oddawany bez dekodowania) i telemetria (`telemetry.h`, payload na obserwacje: temperatury, pompy, zegar). Biblioteka tylko odbiera.

Format i zachowanie resynchronizacji odpowiadają py-atmos-serial (patrz `NOTICE`).

## Format ramki

| Bajty | Znaczenie |
|---|---|
| 0..1 | znacznik `EE BB` |
| 2 | młodszy półbajt = rodzaj (1, 2, 4, F), starszy = numer sekwencji |
| 3..5 | adres 24-bitowy, big-endian |
| 6 | długość: dla rodzajów 1 i 2 liczba bajtów payloadu minus 1 |
| 7 | CRC-8 po bajtach 2..6 (wielomian 0x2F, init 0xFF, bez odbicia) |
| 8.. | payload (rodzaje 1 i 2: 1..256 bajtów), potem CRC-16/XMODEM payloadu, big-endian |

Rodzaje 4 i F mają 8 bajtów (bez payloadu i CRC-16; bajt długości jest ignorowany). Największa ramka ma 266 bajtów i tyle ma bufor parsera. Inny rodzaj to błąd `kind` (nie jest liczony jako błąd CRC).

## Jak dołączyć

W CMake:

    add_subdirectory(lib/atmosframe)
    target_link_libraries(moj_program PRIVATE atmosframe)

Możesz też skopiować katalogi `include/` i `src/` do własnego projektu.

Budowanie z testami:

    cmake -S lib/atmosframe -B build -DATMOSFRAME_BUILD_TESTS=ON
    cmake --build build
    ctest --test-dir build

Z sanitizerami: `-DATMOSFRAME_SANITIZE=ON`.

## Przykład

    #include "atmosframe/frame.h"

    static void on_event(void*, const atmosframe::Event& ev) {
      if (ev.status != atmosframe::Status::Ok) return;
      // ev.frame.sequence, .kind, .address, .payload, .payload_len
    }

    atmosframe::Parser parser(on_event, nullptr);
    parser.feed(bytes, n, millis());   // bajty z UART, w dowolnych kawałkach

`Parser::feed` wywołuje funkcję zwrotną dla każdej kompletnej ramki i każdego błędu. Wskaźniki w `Event` są ważne tylko wewnątrz funkcji zwrotnej. Dowolne pocięcie wejścia daje te same zdarzenia. `flush()` wypycha oczekującą serię śmieci na końcu strumienia. Niedokończona ramka (`pending()`, `pending_data()`) czeka na dalsze bajty; odpowiada `truncated_tail` z Pythona.

`parse_frame` sprawdza jedną kompletną ramkę, `build_frame` ją składa (testy, emulator), `crc8_header` i `crc16_payload` liczą sumy.

## Telemetria

`atmosframe::Decoder` dostaje poprawne ramki (`Status::Ok`) z `Parser` i oddaje obserwacje przez funkcję zwrotną: klucz (`Key`, nazwy jak w py-atmos-serial: `boiler_temp`, `room_temp`...), kanał (0 = brak, 1..5), wartość (`double` albo flaga dla pomp, wentylatora spalin i palnika), adres źródła. Zegar to osobna struktura `Rtc`. Funkcje zwrotne są wołane synchronicznie, w kolejności jak w Pythonie. Obiekt ma stały bufor okna wyświetlacza (ok. 3 kB), bez sterty.

    atmosframe::Decoder decoder(on_obs, on_rtc, nullptr);
    // w on_event dla Status::Ok:  decoder.feed(ev.frame);

| Ramka (rodzaj, adres) | Co daje |
|---|---|
| 1, `0B0001` (C0 do WG1000) | temperatura zewnętrzna i jej min/max, obiegi 1..4 (temp., wilgotność, komfort, obniżenie), CWU i kocioł z bloku 5, zegar |
| 2, `FFC0FF` (krótkie odpowiedzi, np. ARU) | temperatura i wilgotność pomieszczenia, obieg 1 (kształt `00 0B`) lub 2 (`02 03`); kanał to heurystyka z py-atmos-serial, nie zweryfikowany numer obiegu |
| 1, `000010` + prefiks `08 05 06 10` (wyświetlacz) | linie z opisami: kocioł, bufor, CWU, spaliny, zewnętrzna (także średnia), przepływ i zadana, mieszacz, pokój, pompy, wentylator, palnik, solar, kody kanałów AF..VI5 |

Ramki wyświetlacza są dekodowane z oknem 12 ostatnich stron, więc linia przecięta między ramkami też się składa. Powtórki z okna nie są publikowane ponownie (reguła z `TelemetryPipeline`). Wartość 0 w słowie oznacza „brak czujnika” i nie daje obserwacji. Skala słowa: `round(raw*10/64)/10 - 64` (°C albo %RH).

Różnice względem py-atmos-serial: nie ma dekodera identyfikacji urządzeń (`device_identify`, adres `FF080C`), spisu peerów ani agregatu instalacji; wyrocznia pomija obserwacje `device_identify`. Obserwacje z wyświetlacza mają kolejność pierwszego wystąpienia pary klucz+kanał na stronie, jak słownik w Pythonie.

## Statusy zdarzeń

| Status | Znaczenie | Liczone do `crc_failures` |
|---|---|---|
| `ok` | poprawna ramka | |
| `header_crc` | zły CRC-8 nagłówka | tak |
| `kind` | dobry CRC nagłówka, nieznany rodzaj | nie |
| `payload_crc` | zły CRC-16 payloadu | tak |
| `junk` | bajty między ramkami | nie |

Każdy błąd odrzuca jeden bajt (`EE`) i szuka następnego `EE BB`, więc ramka ukryta w uszkodzonej odzyskuje się. Końcowe pojedyncze `EE` zostaje w buforze. `Stats::discarded` to suma odrzuconych bajtów (śmieci plus po jednym bajcie na błąd) = `discarded_bytes` z Pythona; `crc_failures()` = `crc_failures` z Pythona.

## Różnica względem py-atmos-serial

Python trzyma bufor do 8192 bajtów i przy większym wejściu obcina go z przodu (liczy jako odrzucone). Tutaj bufor ma 266 bajtów, a wejście jest przetwarzane na bieżąco, więc takie obcięcie nie występuje. Przy wejściu podawanym tak jak robi to `parse_buffer` wyniki są identyczne (sprawdza wyrocznia).

## Testy i wyrocznia

- `tests/test_unit.cpp`, `tests/test_fuzz.cpp`: testy jednostkowe i fuzz (losowe pocięcie, rachunek bajtów, ASan). `tests/test_telemetry.cpp`: dekodery telemetrii (każdy z osobna, okno wyświetlacza, losowe payloady pod ASan).
- `tests/fixtures/synthetic.bin`: strumień z uszkodzeniami, generuje go `tools/atmosframe_fixture_gen.py` (deterministyczny). `tests/expected/synthetic.expected.json` generuje wyrocznia z py-atmos-serial 61c5e27.
- `tests/fixtures/telemetry.bin`: poprawne ramki C0, FFC0FF i wyświetlacza z przypadkami brzegowymi (ujemne wartości, brak czujnika, linie przecięte, okno 12 stron, mutacje), generuje go ten sam `atmosframe_fixture_gen.py`. `tests/expected/telemetry.expected.json`: pełna lista obserwacji per ramka z wyroczni (`TelemetryPipeline.decode`).
- `tests/expected/drop-telemetry.expected.json`: liczby, liczniki per klucz i sha256 obserwacji ze zrzutu (ten sam warunek istnienia pliku). Wartości porównywane po zaokrągleniu do 0,01.
- `tests/expected/drop.expected.json`: podsumowanie zrzutu z prawdziwej magistrali: `stim_session_bus_raw.bin` z release `atmosnet-lab-drop-20261204` projektu [py-atmos-serial](https://github.com/marpi82/py-atmos-serial) (poza repo). Test jest rejestrowany tylko, gdy podasz ścieżkę: `cmake -DATMOSFRAME_DROP=/ścieżka/stim_session_bus_raw.bin` (wyrocznia: zmienna środowiska `ATMOSFRAME_DROP`).
- Cele CMake `oracle-check` i `oracle-update` (Python z py-atmos-serial: `ATMOSFRAME_PYTHON`, domyślnie `../../.venv/bin/python`).
- `atmosframe_dump stream|summary|events|telemetry|telemetry-summary PLIK [--chunk N] [--check EXPECTED]`.

## Ustawienia kompilacji

| Makro | Domyślnie | Znaczenie |
|---|---|---|
| `ATMOSFRAME_JUNK_CHUNK` | 64 | długość jednego zdarzenia `junk` |
