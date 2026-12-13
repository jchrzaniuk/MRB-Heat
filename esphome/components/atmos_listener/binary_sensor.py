"""Czujniki binarne atmos_listener: pompa kotła, wentylator spalin, pompy obiegów, świeżość danych."""

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_CONNECTIVITY, ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_ATMOS_LISTENER_ID, AtmosListener

DEPENDENCIES = ["atmos_listener"]

CONF_CHANNEL = "channel"
CONF_CIRCUITS = "circuits"

GLOBAL_FLAGS = {"boiler_pump": "BoilerPump", "flue_fan": "FlueFan"}

_circuit = cv.Schema(
    {
        cv.Required(CONF_CHANNEL): cv.int_range(min=1, max=5),
        cv.Optional("circuit_pump"): binary_sensor.binary_sensor_schema(),
    }
)


def _unique_channels(circuits):
    seen = set()
    for c in circuits:
        if c[CONF_CHANNEL] in seen:
            raise cv.Invalid(f"obieg {c[CONF_CHANNEL]} jest zdefiniowany dwa razy")
        seen.add(c[CONF_CHANNEL])
    return circuits


_schema = {
    cv.GenerateID(CONF_ATMOS_LISTENER_ID): cv.use_id(AtmosListener),
    # true, gdy ostatnia poprawna ramka jest nie starsza niż data_timeout
    cv.Optional("data_fresh"): binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_CONNECTIVITY, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    ),
    cv.Optional(CONF_CIRCUITS): cv.All(cv.ensure_list(_circuit), _unique_channels),
}
for _n in GLOBAL_FLAGS:
    _schema[cv.Optional(_n)] = binary_sensor.binary_sensor_schema()

CONFIG_SCHEMA = cv.Schema(_schema)


def _key(member):
    return cg.RawExpression(f"::atmosframe::Key::{member}")


async def to_code(config):
    hub = await cg.get_variable(config[CONF_ATMOS_LISTENER_ID])
    if "data_fresh" in config:
        s = await binary_sensor.new_binary_sensor(config["data_fresh"])
        cg.add(hub.add_data_fresh(s))
    for name, member in GLOBAL_FLAGS.items():
        if name in config:
            s = await binary_sensor.new_binary_sensor(config[name])
            cg.add(hub.add_flag(_key(member), 0, s))
    for circuit in config.get(CONF_CIRCUITS, []):
        if "circuit_pump" in circuit:
            s = await binary_sensor.new_binary_sensor(circuit["circuit_pump"])
            cg.add(hub.add_flag(_key("CircuitPump"), circuit[CONF_CHANNEL], s))
