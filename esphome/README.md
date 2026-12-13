# MRB-Heat dla ESPHome

Gotowe konfiguracje i komponenty ESPHome do lokalnego odczytu urządzeń grzewczych i wentylacyjnych na RS-485, bez chmury. Nasze komponenty domyślnie tylko czytają.

## Urządzenia

| Urządzenie | Magistrala | Sposób | Gotowa konfiguracja | Status |
|---|---|---|---|---|
| Plum ecoMAX (kotły m.in. Kostrzewa, Lazar, Zębiec, Kipi) | ecoNET, RS-485 115200 8N1 | nasłuch; opcjonalnie odpytywanie tylko do odczytu | [`gotowe/plum-ecomax-xiao-s3.yaml`](gotowe/plum-ecomax-xiao-s3.yaml) | sprawdzone na emulatorze, czeka na test na kotle |
| ATMOS ACD 03/04 (kotły ATMOS) | ATMOSNET, RS-485 57600 8E1 | nasłuch | [`gotowe/atmos-acd-xiao-s3.yaml`](gotowe/atmos-acd-xiao-s3.yaml) | sprawdzone na zrzucie |
| Pompy ciepła Gree Versati III (R32) | Modbus RTU, RS-485 9600 8N1 (złącze BMS panelu) | odpytywanie, tylko odczyt | [`gotowe/gree-versati-xiao-s3.yaml`](gotowe/gree-versati-xiao-s3.yaml) | z dokumentacji producenta |

Status mówi, czym konfiguracja jest sprawdzona:

- **działa u użytkowników**: zgłoszenia z prawdziwych urządzeń,
- **sprawdzone na kotle**: test na prawdziwym urządzeniu,
- **sprawdzone na emulatorze / na zrzucie**: dekoder przechodzi testy na emulatorze albo na zapisie ramek z prawdziwej magistrali,
- **z dokumentacji producenta**: mapa rejestrów od producenta, bez testu na urządzeniu.

**Wpisy Modbus** (Gree Versati) to czysty YAML na `modbus_controller`, bez własnego komponentu i bez `external_components`: tylko sensory, odczyty FC01 i FC03, żadnych encji zapisu. Mapa rejestrów z dokumentacji producenta leży w [`tools/maps/gree-versati3.json`](../tools/maps/gree-versati3.json) (adres, typ, skala, jednostka, strona PDF), emulator slave'a z tej mapy w [`tools/modbus_sim.py`](../tools/modbus_sim.py), a `tools/test_modbus_sim.py` sprawdza, że pakiet zgadza się z mapą i że niczego nie zapisuje. Adres slave ustawia się w menu panelu i podaje podstawieniem `gree_adres` (domyślnie 1). Ostrzeżenia dotyczące okablowania (żyła +12 V, brak izolacji Breakoutu, drugi master na magistrali BMS) są w nagłówku [`packages/devices/gree-versati.yaml`](packages/devices/gree-versati.yaml). Dokumentacja producenta dotyczy „Versati heat pump water heater” bez numeru generacji, więc zgodność Versati II i IV jest niesprawdzona.

### Projekty innych autorów

Te urządzenia mają już działające projekty ESPHome. Nie są częścią MRB-Heat i działają na własnych zasadach (licencja, zakres, zapis nastaw). Pomoc z płytką z tego repo: patrz „Jak wgrać” niżej.

| Urządzenie | Projekt | Port | Uwagi |
|---|---|---|---|
| Pompy ciepła Midea M-thermal i klony (Kaisai, Ferroli, York, Kaysun…) | [Mosibi/Midea-heat-pump-ESPHome](https://github.com/Mosibi/Midea-heat-pump-ESPHome) | Modbus RTU, zaciski H1/H2 panelu | odczyt i sterowanie |
| Rekuperatory ze sterownikiem Compit C14 (Awenta Pro Auros i inne) | [d-lebed/esphome-awenta-auros](https://github.com/d-lebed/esphome-awenta-auros) | RS-485 panel↔sterownik | komponent ESPHome |
| Rekuperatory Compit AERO z panelem NANO XS | [pawelcel/esphome-compit-c14-rekuperacja](https://github.com/pawelcel/esphome-compit-c14-rekuperacja) | RS-485, ESP między panelem a sterownikiem | odczyt i sterowanie, wymaga rozcięcia magistrali |
| Timel SKZP-02 | [McMabb/timel-skzp-esphome](https://github.com/McMabb/timel-skzp-esphome) | RS-232 (DB9) | tylko odczyt; RS-232, nie RS-485 |

## Jak wgrać

**ESPHome Builder w Home Assistant.** Dodaj nowe urządzenie, usuń z wygenerowanego pliku blok `esp32:` i dopisz część „MRB-Heat” z pliku w [`gotowe/`](gotowe/). Pakiety i komponent ESPHome pobierze z GitHuba.

**Z klonu repo.** Skopiuj `examples/secrets.example.yaml` do `examples/secrets.yaml`, uzupełnij i uruchom `esphome run esphome/examples/xiao-s3-plus-pasywny.yaml` (wariant MQTT: `xiao-s3-mqtt.yaml`). Podłączenie opisuje [README w katalogu głównym](../README.md).

## Budowa

```
esphome/
  components/       komponenty (plum_listener, atmos_listener); każdy ma własne README z opcjami i encjami
  packages/
    boards/         płytka: układ, pamięć, piny RS-485 jako ${rs485_tx} ${rs485_rx} ${rs485_de}
    devices/        urządzenie: UART (prędkość, parzystość), komponent (albo modbus_controller), encje
    common/         Wi-Fi, API, OTA, panel WWW (base.yaml), wariant MQTT (mqtt.yaml)
  gotowe/           konfiguracje do ESPHome Builder: płytka + urządzenie z GitHuba
  examples/         konfiguracje do budowania z klonu repo: te same pakiety, komponent lokalnie
```

Konfiguracja = pakiet płytki + pakiet urządzenia (+ `common/` w wersji z klonu). Nowa płytka to nowy plik w `boards/` z tymi samymi trzema podstawieniami. Nowe urządzenie to nowy plik w `devices/`.

## Licencja

Komponenty i pakiety są na licencji MIT. Wsad zbudowany przez ESPHome zawiera kod ESPHome na licencji GPLv3, więc gotowy plik `.bin` podlega GPLv3. Nazwy producentów służą tylko do opisu zgodności.
