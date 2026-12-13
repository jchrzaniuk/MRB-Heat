"""atmos_listener: pasywny odbiornik magistrali ATMOSNET (sterownik ATMOS ACD) dla ESPHome.

Hub zbiera bajty z UART-a (RS485, 57600 8E1), dekoduje ramki biblioteką lib/atmosframe
(ramkowanie + dekodery telemetrii) i wystawia encje (sensor / binary_sensor).

Tylko nasłuch: komponent niczego nie nadaje na magistralę (nie ma tu ścieżki zapisu ani
odpytywania). Pin DE jest wymuszany jako wyjście LOW (odbiór).

Licencja: MIT (c) Jakub Chrzaniuk.
"""

from pathlib import Path

import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome import pins
from esphome.const import CONF_ID
import esphome.final_validate as fv
from esphome.core import CORE
from esphome.helpers import copy_file_if_changed

CODEOWNERS = ["@jchrzaniuk"]
DEPENDENCIES = ["uart"]
MULTI_CONF = False

CONF_ATMOS_LISTENER_ID = "atmos_listener_id"
CONF_DE_PIN = "de_pin"
CONF_DATA_TIMEOUT = "data_timeout"
CONF_PUBLISH_MIN_INTERVAL = "publish_min_interval"
CONF_PUBLISH_MAX_INTERVAL = "publish_max_interval"
CONF_UART_ID = "uart_id"
CONF_RX_BUFFER_SIZE = "rx_buffer_size"

MIN_RX_BUFFER = 1024

atmos_ns = cg.esphome_ns.namespace("atmos_listener_hub")
AtmosListener = atmos_ns.class_("AtmosListener", cg.Component)

# Repo: <repo>/esphome/components/atmos_listener/__init__.py -> <repo>/lib/atmosframe
ATMOSFRAME_DIR = Path(__file__).resolve().parents[3] / "lib" / "atmosframe"

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(AtmosListener),
            # Pin DE nakładki RS485: wymuszany jako wyjście LOW (odbiór) możliwie najwcześniej.
            cv.Optional(CONF_DE_PIN): cv.All(cv.only_on_esp32, pins.gpio_output_pin_schema),
            # Brak nowych ramek dłużej niż to = dane niedostępne (0 = bez limitu).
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
        raise cv.Invalid(f"atmos_listener wymaga rx_buffer_size >= {MIN_RX_BUFFER} w uart")
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    _final_validate,
    uart.final_validate_device_schema(
        "atmos_listener",
        baud_rate=57600,
        require_rx=True,
        data_bits=8,
        parity="EVEN",
        stop_bits=1,
    ),
)


def _vendor_atmosframe():
    """Kopiuje bibliotekę z lib/atmosframe do katalogu źródeł builda ESPHome.

    lib/atmosframe jest jedynym źródłem kodu ramek i telemetrii. Kopia powstaje przy każdej
    generacji w .esphome/build/<nazwa>/src/atmosframe (nieśledzony w gicie); nagłówki są
    widoczne jako "atmosframe/frame.h", bo src/ jest na ścieżce include.
    """
    src_root = ATMOSFRAME_DIR
    if not (src_root / "src" / "frame.cpp").is_file():
        raise cv.Invalid(
            f"Nie znaleziono lib/atmosframe pod {src_root}. Komponent atmos_listener "
            "trzeba używać z repozytorium (external_components: local albo git)."
        )
    dst = Path(CORE.relative_src_path("atmosframe"))
    want = {}
    for p in sorted((src_root / "src").glob("*.cpp")):
        want[dst / p.name] = p
    for p in sorted((src_root / "include" / "atmosframe").glob("*.h")):
        want[dst / p.name] = p
    dst.mkdir(parents=True, exist_ok=True)
    for target, source in want.items():
        copy_file_if_changed(source, target)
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

    cg.add(var.set_data_timeout(config[CONF_DATA_TIMEOUT]))
    cg.add(var.set_publish_intervals(config[CONF_PUBLISH_MIN_INTERVAL], config[CONF_PUBLISH_MAX_INTERVAL]))

    _vendor_atmosframe()
