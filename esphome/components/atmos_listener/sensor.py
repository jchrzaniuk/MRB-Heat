"""Czujniki liczbowe atmos_listener: temperatury kotła, obiegi 1..5, diagnostyka.

Każdy klucz jest opcjonalny. `circuits` to lista obiegów (kanał 1..5) z czujnikami
przepływu, mieszacza i pomieszczenia.
"""

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_HUMIDITY,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_CELSIUS,
    UNIT_PERCENT,
)

from . import CONF_ATMOS_LISTENER_ID, AtmosListener

DEPENDENCIES = ["atmos_listener"]

CONF_CHANNEL = "channel"
CONF_CIRCUITS = "circuits"

# Nazwy jak w py-atmos-serial (Key w lib/atmosframe/telemetry.h = ten sam klucz w CamelCase).
GLOBAL_TEMPS = {
    "boiler_temp": "BoilerTemp",
    "buffer_temp": "BufferTemp",
    "dhw_temp": "DhwTemp",
    "flue_temp": "FlueTemp",
    "outdoor_temp": "OutdoorTemp",
    "outdoor_temp_avg": "OutdoorTempAvg",
    "outdoor_temp_min": "OutdoorTempMin",
    "outdoor_temp_max": "OutdoorTempMax",
    "aux_temp_1": "AuxTemp1",
    "aux_temp_2": "AuxTemp2",
    "aux_temp_3": "AuxTemp3",
    "aux_temp_4": "AuxTemp4",
    "aux_temp_5": "AuxTemp5",
}

TEMP = dict(
    unit_of_measurement=UNIT_CELSIUS,
    accuracy_decimals=1,
    device_class=DEVICE_CLASS_TEMPERATURE,
    state_class=STATE_CLASS_MEASUREMENT,
)

CIRCUIT_SENSORS = {
    "flow_temp": ("FlowTemp", TEMP),
    "flow_setpoint": ("FlowSetpoint", TEMP),
    "mixer_position": ("MixerPosition", dict(unit_of_measurement=UNIT_PERCENT, accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT)),
    "room_temp": ("RoomTemp", TEMP),
    "room_humidity": ("RoomHumidity", dict(unit_of_measurement=UNIT_PERCENT, accuracy_decimals=1, device_class=DEVICE_CLASS_HUMIDITY, state_class=STATE_CLASS_MEASUREMENT)),
    "room_setpoint": ("RoomSetpoint", TEMP),
    "comfort_setpoint": ("ComfortSetpoint", TEMP),
    "reduced_setpoint": ("ReducedSetpoint", TEMP),
}

DIAG = dict(entity_category=ENTITY_CATEGORY_DIAGNOSTIC, accuracy_decimals=0)
COUNTER = dict(DIAG, state_class=STATE_CLASS_TOTAL_INCREASING)
DIAGNOSTICS = {
    "frames_ok": "FramesOk",
    "errors_header_crc": "ErrHeaderCrc",
    "errors_payload_crc": "ErrPayloadCrc",
    "errors_kind": "ErrKind",
    "errors_junk": "ErrJunk",
}



def _circuit_schema():
    schema = {cv.Required(CONF_CHANNEL): cv.int_range(min=1, max=5)}
    for name, (_member, kw) in CIRCUIT_SENSORS.items():
        schema[cv.Optional(name)] = sensor.sensor_schema(**kw)
    return cv.Schema(schema)


def _unique_channels(circuits):
    seen = set()
    for c in circuits:
        if c[CONF_CHANNEL] in seen:
            raise cv.Invalid(f"obieg {c[CONF_CHANNEL]} jest zdefiniowany dwa razy")
        seen.add(c[CONF_CHANNEL])
    return circuits


_schema = {cv.GenerateID(CONF_ATMOS_LISTENER_ID): cv.use_id(AtmosListener)}
for _name in GLOBAL_TEMPS:
    _schema[cv.Optional(_name)] = sensor.sensor_schema(**TEMP)
for _name, _member in DIAGNOSTICS.items():
    _schema[cv.Optional(_name)] = sensor.sensor_schema(**COUNTER)
_schema[cv.Optional("frame_age")] = sensor.sensor_schema(
    **dict(DIAG, unit_of_measurement="s", state_class=STATE_CLASS_MEASUREMENT)
)
_schema[cv.Optional(CONF_CIRCUITS)] = cv.All(cv.ensure_list(_circuit_schema()), _unique_channels)

CONFIG_SCHEMA = cv.Schema(_schema)


def _key(member):
    return cg.RawExpression(f"::atmosframe::Key::{member}")


async def to_code(config):
    hub = await cg.get_variable(config[CONF_ATMOS_LISTENER_ID])

    for name, member in GLOBAL_TEMPS.items():
        if name in config:
            s = await sensor.new_sensor(config[name])
            cg.add(hub.add_value(_key(member), 0, s))

    for name, member in DIAGNOSTICS.items():
        if name in config:
            s = await sensor.new_sensor(config[name])
            cg.add(hub.add_diag(cg.RawExpression(f"::atmos_listener::Diag::{member}"), s))
    if "frame_age" in config:
        s = await sensor.new_sensor(config["frame_age"])
        cg.add(hub.add_frame_age(s))

    for circuit in config.get(CONF_CIRCUITS, []):
        ch = circuit[CONF_CHANNEL]
        for name, (member, _kw) in CIRCUIT_SENSORS.items():
            if name in circuit:
                s = await sensor.new_sensor(circuit[name])
                cg.add(hub.add_value(_key(member), ch, s))
