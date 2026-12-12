"""plum_listener: odbiornik ramek Plum ecoMAX (tylko odczyt) dla ESPHome.

Hub zbiera bajty z UART-a (RS485, 115200 8N1), dekoduje ramki biblioteką
lib/plumframe i wystawia encje (sensor / text_sensor / binary_sensor) oraz lokalny
zrzut ramek do pobrania po HTTP.

Domyślnie jest pasywny: nic nie nadaje na magistralę. Opcja `polling: true` włącza
odpytywanie tylko do odczytu: po oknie nasłuchu wsad nadaje jako ecoNET (0x56) wyłącznie
4 typy ramek (25 StartMaster, 85 prośba o schemat, 176 i 192 odpowiedzi na zapytania
regulatora). Żadnego sterowania kotłem. Lista typów jest wymuszona w jednym miejscu
(lib/plumframe/src/read_only_client.cpp), a tryb blokuje się, gdy na magistrali jest
prawdziwy ecoNET300.

Licencja: MIT (c) Jakub Chrzaniuk.
"""

from pathlib import Path

import esphome.codegen as cg
from esphome.components import esp32, uart
import esphome.config_validation as cv
from esphome import pins
from esphome.const import CONF_ID
import esphome.final_validate as fv
from esphome.core import CORE
from esphome.helpers import copy_file_if_changed

CODEOWNERS = ["@jchrzaniuk"]
DEPENDENCIES = ["uart"]
AUTO_LOAD = ["network"]
MULTI_CONF = False

CONF_PLUM_LISTENER_ID = "plum_listener_id"
CONF_DE_PIN = "de_pin"
CONF_POLLING = "polling"
CONF_LISTEN_BEFORE_POLLING = "listen_before_polling"
CONF_TX_PIN = "tx_pin"
CONF_DUMP_BUFFER_SIZE = "dump_buffer_size"
CONF_DUMP_FALLBACK_SIZE = "dump_fallback_size"
CONF_DUMP_PORT = "dump_port"
CONF_DATA_TIMEOUT = "data_timeout"
CONF_PUBLISH_MIN_INTERVAL = "publish_min_interval"
CONF_PUBLISH_MAX_INTERVAL = "publish_max_interval"
CONF_UART_ID = "uart_id"
CONF_RX_BUFFER_SIZE = "rx_buffer_size"

MIN_RX_BUFFER = 2048

plum_listener_ns = cg.esphome_ns.namespace("plum_listener_hub")
PlumListener = plum_listener_ns.class_("PlumListener", cg.Component)

# Repo: <repo>/esphome/components/plum_listener/__init__.py -> <repo>/lib/plumframe
PLUMFRAME_DIR = Path(__file__).resolve().parents[3] / "lib" / "plumframe"


def _dump_size(value):
    value = cv.validate_bytes(value)
    if value < 2048 or value > 8 * 1024 * 1024:
        raise cv.Invalid("dump_buffer_size musi mieścić się w 2kB..8MB")
    return value


def _fallback_size(value):
    value = cv.validate_bytes(value)
    if value != 0 and value < 2048:
        raise cv.Invalid("dump_fallback_size: 0 (brak zrzutu bez PSRAM) albo co najmniej 2kB")
    if value > 256 * 1024:
        raise cv.Invalid("dump_fallback_size: najwyżej 256kB (to jest pamięć wewnętrzna)")
    return value


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PlumListener),
            # Pin DE nakładki RS485: wymuszany jako wyjście LOW (odbiór) możliwie najwcześniej.
            cv.Optional(CONF_DE_PIN): cv.All(cv.only_on_esp32, pins.gpio_output_pin_schema),
            # Odpytywanie tylko do odczytu (domyślnie wyłączone = zero nadawania). Wymaga de_pin
            # i tx_pin w uart. Nadaje tylko ramki 25, 85, 176, 192 jako ecoNET (0x56).
            cv.Optional(CONF_POLLING, default=False): cv.boolean,
            # Po starcie wsad tyle tylko słucha (nic nie nadaje), by wykryć ecoNET300.
            cv.Optional(CONF_LISTEN_BEFORE_POLLING, default="60s"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_DUMP_BUFFER_SIZE, default="1MB"): _dump_size,
            cv.Optional(CONF_DUMP_FALLBACK_SIZE, default="16kB"): _fallback_size,
            # 0 wyłącza serwer zrzutu.
            cv.Optional(CONF_DUMP_PORT, default=8080): cv.Any(
                cv.one_of(0, int=True), cv.port
            ),
            # Brak ramek SensorData/RegulatorData dłużej niż to = dane niedostępne (0 = bez limitu).
            cv.Optional(CONF_DATA_TIMEOUT, default="60s"): cv.positive_time_period_milliseconds,
            # Zmiana wartości jest publikowana najwcześniej po tym czasie od poprzedniej publikacji.
            cv.Optional(CONF_PUBLISH_MIN_INTERVAL, default="5s"): cv.positive_time_period_milliseconds,
            # Bez zmiany wartość i tak jest odświeżana co ten czas (0 = nigdy).
            cv.Optional(CONF_PUBLISH_MAX_INTERVAL, default="60s"): cv.positive_time_period_milliseconds,
        }
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)


def _final_validate(config):
    full = fv.full_config.get()
    uart_path = full.get_path_for_id(config[CONF_UART_ID])[:-1]
    uart_conf = full.get_config_for_path(uart_path)
    if uart_conf.get(CONF_RX_BUFFER_SIZE, 256) < MIN_RX_BUFFER:
        raise cv.Invalid(
            f"plum_listener wymaga rx_buffer_size >= {MIN_RX_BUFFER} w uart "
            "(ecoMAX nadaje ramki do ~1 kB)"
        )
    if config[CONF_POLLING]:
        if CONF_DE_PIN not in config:
            raise cv.Invalid("polling: true wymaga de_pin (sterowanie kierunkiem nakładki RS485)")
        if CONF_TX_PIN not in uart_conf:
            raise cv.Invalid("polling: true wymaga tx_pin w uart")
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    _final_validate,
    uart.final_validate_device_schema(
        "plum_listener",
        baud_rate=115200,
        require_rx=True,
        data_bits=8,
        parity="NONE",
        stop_bits=1,
    ),
)


def _vendor_plumframe():
    """Kopiuje dekoder z lib/plumframe do katalogu źródeł builda ESPHome.

    lib/plumframe jest jedynym źródłem kodu dekodera. Kopia powstaje przy każdej
    generacji w katalogu builda (.esphome/build/<nazwa>/src/plumframe), który nie
    jest śledzony w gicie. Nagłówki są potem widoczne jako "plumframe/frame.h",
    bo src/ jest na ścieżce include.
    """
    src_root = PLUMFRAME_DIR
    if not (src_root / "src" / "frame.cpp").is_file():
        raise cv.Invalid(
            f"Nie znaleziono lib/plumframe pod {src_root}. Komponent plum_listener "
            "trzeba używać z repozytorium (external_components: type: local)."
        )
    dst = Path(CORE.relative_src_path("plumframe"))
    want = {}
    for p in sorted((src_root / "src").glob("*.cpp")):
        want[dst / p.name] = p
    for p in sorted((src_root / "include" / "plumframe").glob("*.h")):
        want[dst / p.name] = p
    dst.mkdir(parents=True, exist_ok=True)
    for target, source in want.items():
        copy_file_if_changed(source, target)
    # usuń pliki, których już nie ma w lib/plumframe
    for existing in list(dst.rglob("*")):
        if existing.is_file() and existing not in want:
            existing.unlink()


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    uart_var = await cg.get_variable(config[CONF_UART_ID])
    cg.add(var.set_uart(uart_var))

    if CONF_DE_PIN in config:
        pin = await cg.gpio_pin_expression(config[CONF_DE_PIN])
        cg.add(var.set_de_pin(pin))

    cg.add(var.set_polling(config[CONF_POLLING], config[CONF_LISTEN_BEFORE_POLLING]))
    cg.add(var.set_dump_buffer_size(config[CONF_DUMP_BUFFER_SIZE]))
    cg.add(var.set_dump_fallback_size(config[CONF_DUMP_FALLBACK_SIZE]))
    cg.add(var.set_dump_port(config[CONF_DUMP_PORT]))
    cg.add(var.set_data_timeout(config[CONF_DATA_TIMEOUT]))
    cg.add(var.set_publish_intervals(config[CONF_PUBLISH_MIN_INTERVAL], config[CONF_PUBLISH_MAX_INTERVAL]))

    if config[CONF_DUMP_PORT] != 0:
        esp32.include_builtin_idf_component("esp_http_server")

    _vendor_plumframe()
