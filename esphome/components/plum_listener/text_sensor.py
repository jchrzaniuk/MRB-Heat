"""Czujniki tekstowe plum_listener: stan kotła, wersje, status schematu."""

import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_PLUM_LISTENER_ID, PlumListener, plum_listener_ns

DEPENDENCIES = ["plum_listener"]

TextKind = plum_listener_ns.enum("TextKind", is_class=True)

# Kolejność = indeks w kModuleNames z lib/plumframe.
MODULES = ["module_a", "module_b", "module_c", "ecolambda", "ecoster", "panel"]

_diag = dict(entity_category=ENTITY_CATEGORY_DIAGNOSTIC)

_schema = {
    cv.GenerateID(CONF_PLUM_LISTENER_ID): cv.use_id(PlumListener),
    # nazwy stanów jak DeviceState w PyPlumIO: off, stabilization, kindling, working, ...
    cv.Optional("state"): text_sensor.text_sensor_schema(),
    cv.Optional("program_version"): text_sensor.text_sensor_schema(**_diag),
    # Tryb odpytywania: passive | listening | active | blocked_econet.
    cv.Optional("polling_state"): text_sensor.text_sensor_schema(**_diag),
    cv.Optional("schema_status"): text_sensor.text_sensor_schema(**_diag),
}
for _m in MODULES:
    _schema[cv.Optional(f"{_m}_version")] = text_sensor.text_sensor_schema(**_diag)

CONFIG_SCHEMA = cv.Schema(_schema)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_PLUM_LISTENER_ID])

    async def add(key, kind, index=0):
        if key in config:
            s = await text_sensor.new_text_sensor(config[key])
            cg.add(hub.add_text(getattr(TextKind, kind), index, s))

    await add("state", "State")
    await add("program_version", "ProgramVersion")
    await add("schema_status", "SchemaStatus")
    await add("polling_state", "PollingState")
    for i, m in enumerate(MODULES):
        await add(f"{m}_version", "Module", i)
