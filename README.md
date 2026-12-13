# MRB-Heat

Wsad ESPHome, który przez RS-485 odczytuje dane ze sterowników kotłów i pomp ciepła i przekazuje je do Home Assistant. Działa w sieci lokalnej, nie wymaga chmury i niczego w sterowniku nie zmienia.

Opis urządzenia, podłączenie i zdjęcia: [meterradiobridge.pl/heat](https://meterradiobridge.pl/heat).

## Obsługiwane urządzenia

| Urządzenie | Jak | Stan |
|---|---|---|
| Plum ecoMAX | nasłuch magistrali ecoNET, bez ecoNET300 odpytywanie tylko do odczytu | sprawdzone na emulatorze regulatora |
| ATMOS z regulatorem ACD 03/04 | nasłuch magistrali ATMOSNET | sprawdzone na zapisie ramek z prawdziwej instalacji |
| Gree Versati III (R32) | Modbus RTU przez złącze BMS, tylko odczyt | konfiguracja z dokumentacji producenta |

Płytka MRB-Heat nie była jeszcze podłączona do prawdziwego kotła ani pompy. Gotowe pliki są w [`esphome/gotowe/`](esphome/gotowe/), szczegóły, zaciski i linki do projektów innych autorów (Midea, Compit) w [katalogu urządzeń](esphome/README.md). Dalsza część tego pliku opisuje regulatory Plum, najlepiej sprawdzony wariant.

## Co robi (Plum)

Płytka podłącza się do magistrali RS-485 regulatora, tej samej, z której korzystają panel ecoSTER i moduł ecoNET300. Odbiera ramki, które regulator wysyła do modułu ecoNET300, i zamienia je na encje w Home Assistant. Jeśli ecoNET300 nie masz, wsad może sam poprosić regulator o te dane (tryb odpytywania, tylko do odczytu):

- temperatury: kocioł, podajnik, spaliny, CWU, powrót, temperatura zewnętrzna i pozostałe czujniki regulatora;
- stan kotła: rozpalanie, praca, nadzór, wygaszanie, alarm;
- moc wentylatora, moc i obciążenie kotła, zużycie i poziom paliwa;
- stan pomp, podajnika, wentylatora i pozostałych wyjść;
- temperatury zadane kotła i CWU;
- wersje oprogramowania regulatora i modułów.

Domyślnie wsad tylko słucha. Nic nie wysyła na magistralę, więc nie zmienia ustawień regulatora i nie przeszkadza modułowi ecoNET300. Jedyny wyjątek to opcjonalny tryb odpytywania, opisany niżej.

## MRB-Heat czy integracja Plum ecoMAX

Jeśli chcesz zmieniać ustawienia kotła z Home Assistant, użyj integracji [Plum ecoMAX](https://github.com/denpamusic/homeassistant-plum-ecomax). Integracja sama odpytuje regulator i obsługuje więcej modeli. Potrzebuje adaptera RS-485 (USB albo sieciowego) i nie jest przewidziana do pracy razem z modułem ecoNET300.

MRB-Heat tylko odczytuje dane. Z modułem ecoNET300 słucha i nie przeszkadza mu, ecoNET300 działa tak jak wcześniej. Bez modułu włączasz tryb odpytywania, który wysyła wyłącznie ramki potrzebne do odczytu.

## Co jest potrzebne

- Regulator Plum ecoMAX. Z modułem ecoNET300 wystarczy sam nasłuch, bez modułu potrzebny jest tryb odpytywania (`polling: true`).
- Seeed Studio [XIAO ESP32-S3](https://www.seeedstudio.com/XIAO-ESP32S3-p-5627.html) albo [XIAO ESP32-S3 Plus](https://www.seeedstudio.com/Seeed-Studio-XIAO-ESP32S3-Plus-p-6361.html). Obie mają 8 MB PSRAM i te same piny.
- [RS485 Breakout Board for XIAO](https://www.seeedstudio.com/RS485-Breakout-Board-for-XIAO-p-6306.html) w wersji V1.2. Nakładka sama przełącza kierunek transmisji i zasila płytkę z 12 V.
- Przewód czterożyłowy do gniazda panelu ecoSTER albo do listwy D+/D− regulatora.
- Kabel USB-C do pierwszego wgrania wsadu.
- Obudowa z drukarki 3D (opcjonalnie): pliki `hardware/obudowa/mrb-heat-pokrywa.stl` i `mrb-heat-spod.stl`. Dwie części na zatrzask, płytka przykręca się do wieka czterema wkrętami M2×6, obudowa do ściany dwoma wkrętami przez uszy. Pliki są już ustawione do druku (spód dnem, wieko stropem do stołu). PETG albo PLA, warstwa 0,2 mm, 3 obrysy, wypełnienie 20 %, bez podpór.
- Komputer z Linuksem, macOS albo Windows albo Home Assistant z dodatkiem ESPHome Device Builder.
- Wi-Fi w kotłowni.

## Jak podłączyć płytkę

Podłączenie do instalacji kotła wykonujesz na własną odpowiedzialność. Jeśli nie wiesz, gdzie w regulatorze jest gniazdo RS-485, sprawdź instrukcję regulatora albo zapytaj instalatora.

1. Wyłącz zasilanie regulatora.
2. Ustaw przełącznik terminatora 120 Ω na nakładce w pozycji OFF. Płytka jest odgałęzieniem magistrali, a nie jej końcem.
3. Połącz D+ regulatora z zaciskiem A nakładki, a D− z zaciskiem B.
4. Połącz GND regulatora z zaciskiem GND nakładki.
5. Połącz +12 V z gniazda panelu z wejściem 12 V nakładki.
6. Włącz zasilanie regulatora.

Nakładka nie ma izolacji galwanicznej. Nie podłączaj płytki przez USB do komputera, gdy jest połączona z regulatorem. Przed wgrywaniem wsadu odłącz przewody.

Wsad używa pinów D5 (odbiór), D4 (nadawanie, nieużywane) i D2 (kierunek transmisji, ustawiony na odbiór). Transmisja: 115200 bit/s, 8N1.

## Jak wgrać wsad

Wsad budujesz z tego repozytorium w ESPHome 2026.11 lub nowszym. Pierwsze wgranie idzie przez USB, kolejne przez Wi-Fi.

### Przygotuj konfigurację

1. Pobierz repozytorium: `git clone https://github.com/jchrzaniuk/MRB-Heat.git` albo plik ZIP z GitHuba.
2. Skopiuj `esphome/examples/secrets.example.yaml` do `esphome/examples/secrets.yaml`.
3. Wpisz w `secrets.yaml` nazwę i hasło sieci Wi-Fi oraz własne hasła.
4. Wygeneruj klucz szyfrowania i wpisz go jako `api_key`:

       python3 -c "import base64,secrets;print(base64.b64encode(secrets.token_bytes(32)).decode())"

   W Windows zamiast `python3` wpisz `py`.

Pierwsza kompilacja pobiera narzędzia (ok. 1–2 GB) i trwa kilkanaście minut. Następne są szybsze.

Jeśli komputer nie widzi płytki, przytrzymaj przycisk BOOT na XIAO, podłącz kabel USB i dopiero wtedy puść przycisk.

### Linux

1. Zainstaluj Pythona 3.12 lub nowszego, np. `sudo apt install python3 python3-venv`.
2. W katalogu repozytorium utwórz środowisko: `python3 -m venv .venv-esphome`.
3. Zainstaluj ESPHome: `.venv-esphome/bin/pip install esphome`.
4. Dodaj swoje konto do grupy z dostępem do portów szeregowych: `sudo usermod -aG dialout $USER` (w Arch Linux grupa `uucp`). Wyloguj się i zaloguj ponownie.
5. Podłącz XIAO przez USB.
6. Wgraj wsad: `.venv-esphome/bin/esphome run esphome/examples/xiao-s3-plus-pasywny.yaml`.

Zamiast Pythona możesz użyć obrazu Dockera ESPHome. W katalogu repozytorium:

    docker run --rm -it -v "$PWD":/config --device=/dev/ttyACM0 \
      ghcr.io/esphome/esphome run esphome/examples/xiao-s3-plus-pasywny.yaml

### macOS

1. Zainstaluj Pythona, np. przez Homebrew: `brew install python@3.13`.
2. W katalogu repozytorium utwórz środowisko: `python3.13 -m venv .venv-esphome`.
3. Zainstaluj ESPHome: `.venv-esphome/bin/pip install esphome`.
4. Podłącz XIAO przez USB. Płytka pojawi się jako port `/dev/cu.usbmodem…`. Sterownik nie jest potrzebny.
5. Wgraj wsad: `.venv-esphome/bin/esphome run esphome/examples/xiao-s3-plus-pasywny.yaml` i wybierz port z listy.

Docker na macOS nie ma dostępu do portów USB, dlatego wgrywaj przez Pythona.

### Windows

1. Zainstaluj Pythona 3.13 z [python.org](https://www.python.org/downloads/windows/). W instalatorze zaznacz „Add python.exe to PATH”.
2. Otwórz PowerShell w katalogu repozytorium.
3. Utwórz środowisko: `py -3.13 -m venv .venv-esphome`.
4. Zainstaluj ESPHome: `.venv-esphome\Scripts\pip install esphome`.
5. Podłącz XIAO przez USB. Windows 10 i 11 rozpoznają płytkę bez dodatkowego sterownika jako port `COM…`. Numer portu sprawdzisz w Menedżerze urządzeń.
6. Wgraj wsad: `.venv-esphome\Scripts\esphome run esphome\examples\xiao-s3-plus-pasywny.yaml` i wybierz port z listy.

Wsad wgrasz też przez przeglądarkę:

1. Zbuduj wsad: `.venv-esphome\Scripts\esphome compile esphome\examples\xiao-s3-plus-pasywny.yaml`.
2. Otwórz [web.esphome.io](https://web.esphome.io) w Chrome albo Edge.
3. Kliknij „Connect” i wybierz port płytki.
4. Kliknij „Install” i wskaż plik `esphome\examples\.esphome\build\mrb-heat\build\firmware.factory.bin`.

### Home Assistant (ESPHome Device Builder)

1. W dodatku ESPHome Device Builder utwórz nowe urządzenie. Kreator wygeneruje plik z Wi-Fi, API i OTA.
2. Usuń z tego pliku blok `esp32:`. Płytkę ustawia pakiet MRB-Heat.
3. Dopisz na końcu część „MRB-Heat” z pliku [`esphome/gotowe/plum-ecomax-xiao-s3.yaml`](esphome/gotowe/plum-ecomax-xiao-s3.yaml) (inne urządzenia: pliki w [`esphome/gotowe/`](esphome/gotowe/)). Komponent i pakiety (płytka, urządzenie) dodatek pobierze z GitHuba.
4. Zainstaluj wsad. Pierwsze wgranie przez USB wykonaj tak, jak podpowie dodatek.

### Po wgraniu

Płytka łączy się z siecią Wi-Fi z pliku `secrets.yaml`. Jeśli połączenie się nie uda, po minucie uruchamia własną sieć `mrb-heat`, przez którą podasz dane Wi-Fi.

Home Assistant sam wykryje nowe urządzenie ESPHome. Przy dodawaniu wpisz klucz `api_key` z pliku `secrets.yaml`.

### MQTT zamiast API ESPHome

Jeśli wolisz MQTT, wgraj `esphome/examples/xiao-s3-mqtt.yaml` zamiast `xiao-s3-plus-pasywny.yaml`. To ten sam wsad, ale dane idą do brokera MQTT, a Home Assistant sam wykrywa encje (MQTT Discovery). Natywne API jest w tym wariancie wyłączone, żeby encje nie pojawiły się dwa razy.

1. Wpisz w `secrets.yaml` adres brokera (`mqtt_broker`) oraz, jeśli broker tego wymaga, użytkownika i hasło (`mqtt_user`, `mqtt_password`).
2. Wgraj wsad: `esphome run esphome/examples/xiao-s3-mqtt.yaml`.
3. W Home Assistant musi działać integracja MQTT połączona z tym samym brokerem.

Stany trafiają do tematów `mrb-heat/…`, a opisy encji do `homeassistant/…`.

## Tryb odpytywania (opcjonalny, tylko do odczytu)

Bez modułu ecoNET300 regulator nie wysyła na magistralę pełnych danych (temperatur, stanu, wyjść), tylko wartości z własnego schematu. Wtedy możesz włączyć opcję `polling: true` (w pliku YAML jest zakomentowana). Wsad zgłasza się wtedy regulatorowi jak moduł ecoNET i prosi o dane.

- Nadaje wyłącznie cztery typy ramek: 25 (start), 85 (prośba o schemat), 176 i 192 (odpowiedzi na pytania regulatora o urządzenie i wersję programu). Żadnych ustawień, żadnego sterowania kotłem. Zapisu parametrów kodem nie da się wywołać.
- Po starcie przez 60 s (`listen_before_polling`) tylko słucha. Jeśli zobaczy na magistrali ramki prawdziwego ecoNET300, nie nadaje nic aż do restartu. Stan widać w encji `polling_state` (`listening`, `active`, `blocked_econet`) i na stronie `/plum/`.
- Odpowiada tylko na pytania regulatora skierowane do ecoNET, a własne ramki (25, 85) wysyła w ciszy na magistrali, rzadko i z limitem powtórzeń. Własne ramki trafiają do pliku podglądu jako linie `#TX`.
- Wymaga pinu `de_pin` i `tx_pin` w UART.
- **Niesprawdzone na prawdziwym kotle ani na płytce:** przełączanie kierunku DE przy nadawaniu, echo nakładki Seeed i zachowanie prawdziwego regulatora ecoMAX zbadano tylko na emulatorze. Nie włączaj, gdy działa ecoNET300.

## Co zobaczysz w Home Assistant

Przykładowa konfiguracja tworzy najczęściej używane encje. Każdą encję włączasz osobno w pliku YAML. Pełna lista encji i opcji jest w [esphome/components/plum_listener/README.md](esphome/components/plum_listener/README.md). Katalog obsługiwanych urządzeń i gotowe konfiguracje do ESPHome Builder: [esphome/README.md](esphome/README.md).

Gdy przez minutę z magistrali nie przyjdą nowe dane, czujniki liczbowe przechodzą w stan nieznany, a encja „Dane aktualne” w stan wyłączony.

## Podgląd ramek

Płytka zapisuje odebrane ramki w pamięci. Podgląd jest pod adresem `http://<adres-płytki>:8080/plum/`, a plik do pobrania pod `/plum/dump.txt`. Plik zawiera ramki z magistrali w zapisie szesnastkowym, bez haseł i bez danych z Home Assistant.

Jeśli twój regulator wysyła dane, których wsad nie rozpoznaje, załóż [zgłoszenie](https://github.com/jchrzaniuk/MRB-Heat/issues). Dołącz plik `dump.txt` i podaj model regulatora oraz wersję jego programu.

Strona podglądu nie ma hasła. Nie udostępniaj portu 8080 w internecie.

## Zawartość repozytorium

| Katalog | Zawartość |
|---|---|
| `esphome/` | komponenty ESPHome (`plum_listener`, `atmos_listener`), pakiety płytek i urządzeń, gotowe i przykładowe konfiguracje, [katalog urządzeń](esphome/README.md) |
| `lib/plumframe/` | dekoder ramek magistrali Plum w C++17 |
| `lib/atmosframe/` | dekoder ramek i telemetrii magistrali ATMOSNET w C++17 |
| `tools/` | emulator regulatora ecoMAX, emulator Modbus RTU z mapy rejestrów, mapy rejestrów (`tools/maps/`) |

## Licencja

Kod jest na licencji MIT (plik `LICENSE`). Część danych testowych pochodzi z projektu [PyPlumIO](https://github.com/denpamusic/PyPlumIO) (MIT), a dekoder ATMOSNET powstał na podstawie [py-atmos-serial](https://github.com/marpi82/py-atmos-serial) (MIT). Szczegóły są w plikach `NOTICE`, `lib/plumframe/NOTICE` i `lib/atmosframe/NOTICE`.

Wsad zbudowany przez ESPHome zawiera kod ESPHome na licencji GPLv3, więc gotowy plik `.bin` podlega GPLv3.

## Zastrzeżenia

Oprogramowanie jest udostępniane bez gwarancji. Plum i ecoMAX to znaki towarowe Plum sp. z o.o. ATMOS, Gree, Versati i pozostałe nazwy producentów należą do ich właścicieli i służą tylko do opisu zgodności. Projekt nie jest związany z tymi firmami ani przez nie wspierany.
