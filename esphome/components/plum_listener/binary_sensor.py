"""Czujniki binarne plum_listener: wyjścia kotła, flagi pomp, świeżość danych."""

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_CONNECTIVITY, ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_PLUM_LISTENER_ID, PlumListener, plum_listener_ns

DEPENDENCIES = ["plum_listener"]

BinKind = plum_listener_ns.enum("BinKind", is_class=True)

# Kolejność = indeks w kOutputNames z lib/plumframe.
OUTPUTS = [
    "fan", "feeder", "heating_pump", "water_heater_pump", "circulation_pump", "lighter",
    "alarm", "outer_boiler", "fan2_exhaust", "feeder2", "outer_feeder", "solar_pump",
    "fireplace_pump", "gcz_contact", "blow_fan1", "blow_fan2",
]  # fmt: skip
# Kolejność = indeks w Core::get_pump_flag.
PUMP_FLAGS = ["heating_pump_flag", "water_heater_pump_flag", "circulation_pump_flag", "solar_pump_flag"]

_schema = {
    cv.GenerateID(CONF_PLUM_LISTENER_ID): cv.use_id(PlumListener),
    # true, gdy ostatnia poprawna ramka jest nie starsza niż data_timeout
    cv.Optional("data_fresh"): binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_CONNECTIVITY, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    ),
}
for _n in OUTPUTS + PUMP_FLAGS:
    _schema[cv.Optional(_n)] = binary_sensor.binary_sensor_schema()

CONFIG_SCHEMA = cv.Schema(_schema)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_PLUM_LISTENER_ID])
    if "data_fresh" in config:
        s = await binary_sensor.new_binary_sensor(config["data_fresh"])
        cg.add(hub.add_binary(BinKind.DataFresh, 0, s))
    for i, n in enumerate(OUTPUTS):
        if n in config:
            s = await binary_sensor.new_binary_sensor(config[n])
            cg.add(hub.add_binary(BinKind.Output, i, s))
    for i, n in enumerate(PUMP_FLAGS):
        if n in config:
            s = await binary_sensor.new_binary_sensor(config[n])
            cg.add(hub.add_binary(BinKind.Pump, i, s))
