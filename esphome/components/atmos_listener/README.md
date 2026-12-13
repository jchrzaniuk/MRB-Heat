# atmos_listener

Komponent zewnętrzny ESPHome dla sterowników ATMOS ACD 03/04 (kotły ATMOS). Odbiera ramki magistrali ATMOSNET (RS-485, 57600 8E1), dekoduje je bibliotekami `lib/atmosframe` (ramkowanie i telemetria) i tworzy encje. **Tylko nasłuch: komponent niczego nie wysyła na magistralę** i nie ma trybu odpytywania.

**Status: sprawdzone na zrzucie** zapisu ramek z magistrali (dekodery zgodne co do sha256 z py-atmos-serial). Niesprawdzone na prawdziwym sterowniku ani na płytce (UART RX, pin DE przy zimnym starcie, poziomy na zaciskach).

Gotowe konfiguracje dla XIAO ESP32-S3 (także Plus) z nakładką RS485 Breakout V1.2: [`esphome/gotowe/atmos-acd-xiao-s3.yaml`](../../gotowe/atmos-acd-xiao-s3.yaml) do ESPHome Builder w Home Assistant i [`esphome/examples/xiao-s3-atmos.yaml`](../../examples/xiao-s3-atmos.yaml) do budowania z klonu repo. Obie składają się z pakietów [`esphome/packages/`](../../packages/): płytka i `devices/atmos-acd.yaml` (UART, komponent, encje).

## Podłączenie (niezweryfikowane na sprzęcie)

- Magistrala: zaciski A i B sterownika ACD, 28/29 albo 32/33 (wg instrukcji ACD), plus masa (GND). Linia A do A nakładki, B do B.
- **Nie zasilaj płytki 12 V z ACD** (instrukcja ACD PL, PDF str. 18). Płytka ma własne zasilanie USB.
- Ten sam wsad nic nie nadaje, ale nakładka RS485 jest pasywnym odbiornikiem tylko wtedy, gdy DE pozostaje w stanie odbioru: komponent wymusza LOW na `de_pin` na początku `setup()`.

## Jak dołączyć komponent

Komponent przy budowaniu kopiuje pliki z `lib/atmosframe`, dlatego potrzebuje całego repozytorium. Ze źródeł lokalnych:

    external_components:
      - source:
          type: local
          path: ../components
        components: [atmos_listener]

Prosto z GitHuba, np. w Home Assistant:

    external_components:
      - source:
          type: git
          url: https://github.com/jchrzaniuk/MRB-Heat
          ref: main
          path: esphome/components
        components: [atmos_listener]

## Opcje

    uart:
      id: bus
      tx_pin: GPIO5
      rx_pin: GPIO6
      baud_rate: 57600
      parity: EVEN
      data_bits: 8
      stop_bits: 1
      rx_buffer_size: 4096

    atmos_listener:
      id: atmos
      uart_id: bus
      de_pin: GPIO3
      data_timeout: 60s
      publish_min_interval: 5s
      publish_max_interval: 60s

| Opcja | Domyślnie | Znaczenie |
|---|---|---|
| `uart_id` | — | UART magistrali, 57600 8E1 (sprawdza to walidacja konfiguracji), `rx_buffer_size` co najmniej 1024 |
| `de_pin` | brak | pin kierunku transmisji; komponent ustawia go na odbiór (LOW) zaraz po starcie. Nakładka V1.2 przełącza kierunek sama, więc pin jest zabezpieczeniem dla innych nakładek |
| `data_timeout` | `60s` | po tym czasie bez nowej wartości danego klucza (a dla `data_fresh` bez żadnej poprawnej ramki) encja przechodzi w stan nieznany |
| `publish_min_interval` | `5s` | zmieniona wartość trafia do Home Assistant najwyżej raz na ten czas |
| `publish_max_interval` | `60s` | niezmieniona wartość jest odświeżana co ten czas (`0` = nigdy) |

## Encje

Wszystkie klucze są opcjonalne. Pełny przykład z polskimi nazwami: [`packages/devices/atmos-acd.yaml`](../../packages/devices/atmos-acd.yaml).

**`sensor`**: `boiler_temp`, `buffer_temp`, `dhw_temp`, `flue_temp`, `outdoor_temp`, `outdoor_temp_avg`, `outdoor_temp_min`, `outdoor_temp_max`, `aux_temp_1` … `aux_temp_5` (°C). Lista `circuits` (kanał `channel: 1..5`, każdy raz): `flow_temp`, `flow_setpoint`, `mixer_position` (%), `room_temp`, `room_humidity` (%), `room_setpoint`, `comfort_setpoint`, `reduced_setpoint`. Diagnostyka: `frames_ok`, `errors_header_crc`, `errors_payload_crc`, `errors_kind`, `errors_junk`, `frame_age` (s).

**`binary_sensor`**: `boiler_pump`, `flue_fan`, `data_fresh`, lista `circuits` z `channel` i `circuit_pump`.

Brak wartości (np. brak czujnika, kod 0 w ramce) to stan nieznany, nie zero.

## Skąd są dane (adresy źródeł)

| Adres | Ramki | Co z nich pochodzi |
|---|---|---|
| `0x0B0001` | C0 do WG1000 | temperatura zewnętrzna i jej min/max, obiegi (pomieszczenie, wilgotność, komfort, obniżenie), zegar kotła |
| `0xFFC0FF` | krótkie odpowiedzi ARU | temperatura i wilgotność pomieszczenia; numer obiegu to heurystyka z py-atmos-serial |
| `0x000010` | strony wyświetlacza | temperatury kotła, bufora, CWU, spalin, zewnętrzna (także średnia), zasilanie i wartość zadana obiegu, mieszacz, pompy, wentylator spalin, czujniki dodatkowe |

Część wartości pochodzi z ramek do i od WG1000 oraz ARU, więc **bez tych urządzeń na magistrali mogą nie wystąpić** (encje zostaną niedostępne). Czy sam ACD nadaje ramki wyświetlacza `0x000010` bez WG1000, jest **niezweryfikowane**: zrzut, na którym oparto dekodery, pochodzi z instalacji z WG1000 i ARU.

Zegar kotła (`rtc`) dekoder wystawia, ale komponent nie tworzy dla niego encji.

## Pamięć i testy

Obiekt logiki ma stałe tablice i nie używa sterty (ok. 8 kB). Testy logiki, bez ESPHome:

    cmake -S esphome/components/atmos_listener/tests -B <katalog-builda>
    cmake --build <katalog-builda> && ctest --test-dir <katalog-builda>
    # z sanitizerami: dodaj -DATMOSFRAME_SANITIZE=ON

Testy przepuszczają fixture `lib/atmosframe/tests/fixtures/telemetry.bin` i `synthetic.bin` przez rdzeń (UART zastępuje karmienie w kawałkach) i porównują wynik z niezależnym parserem i dekoderem. Warstwa encji (`atmos_listener.cpp`) jest sprawdzana kompilacją wsadu.

Licencja: MIT. Dekodery pochodzą z opisu py-atmos-serial (MIT), patrz `lib/atmosframe/NOTICE`.
