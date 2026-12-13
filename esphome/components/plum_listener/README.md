# plum_listener

Komponent zewnętrzny ESPHome dla regulatorów Plum ecoMAX. Odbiera ramki z magistrali RS-485, dekoduje je biblioteką `lib/plumframe` i tworzy encje. Domyślnie nic nie wysyła na magistralę (z opcją `polling: true` nadaje tylko cztery typy ramek do odczytu, patrz niżej). W trybie pasywnym odczytuje dane, które regulator wysyła do modułu ecoNET300, więc ten moduł musi pracować na tej samej magistrali. Bez ecoNET300 potrzebny jest tryb odpytywania.

Podłączenie i wgranie wsadu opisuje [README w katalogu głównym](../../../README.md). Gotowe konfiguracje dla XIAO ESP32-S3 (także Plus) z nakładką RS485 Breakout V1.2: [`esphome/gotowe/plum-ecomax-xiao-s3.yaml`](../../gotowe/plum-ecomax-xiao-s3.yaml) do ESPHome Builder w Home Assistant i [`esphome/examples/xiao-s3-plus-pasywny.yaml`](../../examples/xiao-s3-plus-pasywny.yaml) do budowania z klonu repo. Obie składają się z pakietów [`esphome/packages/`](../../packages/): płytka i `devices/plum-ecomax.yaml` (UART, komponent, encje).

## Jak dołączyć komponent

Komponent przy budowaniu kopiuje pliki z `lib/plumframe`, dlatego potrzebuje całego repozytorium. Ze źródeł lokalnych:

    external_components:
      - source:
          type: local
          path: ../components
        components: [plum_listener]

Prosto z GitHuba, np. w Home Assistant:

    external_components:
      - source:
          type: git
          url: https://github.com/jchrzaniuk/MRB-Heat
          ref: main
          path: esphome/components
        components: [plum_listener]

## Opcje

    uart:
      id: bus
      tx_pin: GPIO5
      rx_pin: GPIO6
      baud_rate: 115200
      rx_buffer_size: 4096

    plum_listener:
      id: ecomax
      uart_id: bus
      de_pin: GPIO3
      dump_buffer_size: 1MB
      dump_fallback_size: 16kB
      dump_port: 8080
      data_timeout: 60s
      publish_min_interval: 5s
      publish_max_interval: 60s

| Opcja | Domyślnie | Znaczenie |
|---|---|---|
| `uart_id` | — | UART magistrali, 115200 8N1, `rx_buffer_size` co najmniej 2048 |
| `de_pin` | brak | pin kierunku transmisji; komponent ustawia go na odbiór zaraz po starcie. Nakładka V1.2 przełącza kierunek sama, więc pin jest zabezpieczeniem dla innych nakładek |
| `polling` | `false` | odpytywanie tylko do odczytu: po oknie nasłuchu wsad nadaje jako ecoNET (0x56) wyłącznie ramki 25, 85, 176, 192. Wymaga `de_pin` i `tx_pin` w UART. Niesprawdzone na prawdziwym kotle |
| `listen_before_polling` | `60s` | okno nasłuchu po starcie, w którym wsad nic nie nadaje; ramka od innego ecoNET w trakcie pracy blokuje nadawanie do restartu |
| `dump_buffer_size` | `1MB` | bufor podglądu ramek w PSRAM |
| `dump_fallback_size` | `16kB` | bufor w RAM, gdy PSRAM jest niedostępny |
| `dump_port` | `8080` | port strony podglądu ramek; `0` wyłącza stronę |
| `data_timeout` | `60s` | po tym czasie bez nowych danych encje przechodzą w stan nieznany |
| `publish_min_interval` | `5s` | zmieniona wartość trafia do Home Assistant najwyżej raz na ten czas |
| `publish_max_interval` | `60s` | niezmieniona wartość jest odświeżana co ten czas |

## Tryb odpytywania

Domyślnie komponent niczego nie nadaje. Z `polling: true` nadaje tylko: 25 (StartMaster), 85 (prośba o schemat RegulatorData, gdy nie ma schematu z magistrali), 176 i 192 (odpowiedzi na CheckDevice i ProgramVersion od regulatora). Typ jest sprawdzany w jednym miejscu (`lib/plumframe/src/read_only_client.cpp`), a test fuzz pilnuje, że nic innego nie wyjdzie. Nadaje tylko w ciszy na magistrali, a po wykryciu cudzego ecoNET (np. ecoNET300) przestaje nadawać do restartu (`polling_state` = `blocked_econet`). Nadane ramki są w podglądzie jako linie `#TX <czas> <hex>`. Niesprawdzone na prawdziwym kotle: DE przy nadawaniu, echo nakładki, zachowanie regulatora (sprawdzone tylko z emulatorem `tools/plum_sim.py`, także z `--require-start-master`).

## Encje

Każdą encję włączasz osobno, podając jej klucz i nazwę, np. `heating_temp: {name: "Kocioł temperatura"}`.

### sensor

- Temperatury: `heating_temp`, `feeder_temp`, `water_heater_temp`, `outside_temp`, `return_temp`, `exhaust_temp`, `optical_temp`, `upper_buffer_temp`, `lower_buffer_temp`, `upper_solar_temp`, `lower_solar_temp`, `fireplace_temp`, `total_gain`, `hydraulic_coupler_temp`, `exchanger_temp`, `air_in_temp`, `air_out_temp`.
- Kocioł i paliwo: `fan_power`, `fuel_level`, `boiler_load`, `boiler_power`, `fuel_consumption`, `heating_target`, `heating_status`, `water_heater_target`, `water_heater_status`, `pending_alerts`.
- Sonda lambda: `lambda_level`, `lambda_target`, `lambda_state`.
- Diagnostyka: `frames_ok`, `errors_crc`, `errors_end`, `errors_len`, `errors_junk`, `bytes_in`, `bytes_junk`, `frame_age`, `sensor_age`, `dump_used`, `schema_entries`, `regdata_undecoded`.
- `regdata`: lista wartości z ramki RegulatorData. Każdą wskazujesz numerem parametru (`param_id`), opcjonalnie z mnożnikiem (`scale`). Numery parametrów zależą od modelu regulatora.

### text_sensor

- `state`: stan kotła (`off`, `stabilization`, `kindling`, `working`, `supervision`, `paused`, `standby`, `burning_off`, `alert`, `manual`, `unsealing`, `other`).
- Wersje: `program_version`, `module_a_version`, `module_b_version`, `module_c_version`, `ecolambda_version`, `ecoster_version`, `panel_version`.
- `schema_status`: stan schematu RegulatorData.
- `polling_state`: stan trybu odpytywania (`passive`, `listening`, `active`, `blocked_econet`).

### binary_sensor

- `data_fresh`: czy dane z magistrali są aktualne.
- Wyjścia: `fan`, `feeder`, `heating_pump`, `water_heater_pump`, `circulation_pump`, `lighter`, `alarm`, `outer_boiler`, `fan2_exhaust`, `feeder2`, `outer_feeder`, `solar_pump`, `fireplace_pump`, `gcz_contact`, `blow_fan1`, `blow_fan2`.
- Flagi pomp: `heating_pump_flag`, `water_heater_pump_flag`, `circulation_pump_flag`, `solar_pump_flag`.

Gdy danych brakuje albo są starsze niż `data_timeout`, czujniki liczbowe mają stan nieznany, a tekstowe wartość `unknown`. Czujniki binarne nie są wtedy aktualizowane, oprócz `data_fresh`.

Komponent zapisuje ostatni poprawny schemat ramki RegulatorData w pamięci flash i wczytuje go po restarcie.

## Podgląd ramek

| Adres | Działanie |
|---|---|
| `http://<adres>:8080/plum/` | strona podglądu |
| `GET /plum/dump.txt` | pobranie zapisanych ramek |
| `GET /plum/dump.txt?clear=1` | pobranie i usunięcie pobranych ramek z bufora |
| `GET /plum/dump.txt?limit=N` | pobranie najwyżej N bajtów |
| `POST /plum/clear` | wyczyszczenie bufora |

Każda linia pliku to jedno zdarzenie: czas w milisekundach, status (`ok`, `crc`, `end`, `len`, `junk`) i bajty w zapisie szesnastkowym. Format opisuje `lib/plumframe/README.md`.

Strona podglądu nie ma hasła. Używaj jej tylko w sieci lokalnej.

## Licencja

Komponent jest na licencji MIT. Wsad zbudowany przez ESPHome zawiera kod ESPHome na licencji GPLv3, więc gotowy plik `.bin` podlega GPLv3.
