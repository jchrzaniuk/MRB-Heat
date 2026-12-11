"""Czujniki liczbowe plum_listener (SensorData, diagnostyka, RegulatorData).

Każdy klucz jest opcjonalny. `regdata` to lista czujników wybierających wartość
z RegulatorData po param_id (opcjonalnie z mnożnikiem `scale`).
"""

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_CELSIUS,
    UNIT_PERCENT,
)

from . import CONF_PLUM_LISTENER_ID, PlumListener

DEPENDENCIES = ["plum_listener"]

CONF_REGDATA = "regdata"
CONF_PARAM_ID = "param_id"
CONF_SCALE = "scale"

# Nazwy jak kTemperatureNames w lib/plumframe (= ATTR_* w PyPlumIO), kolejność = indeks.
TEMPERATURES = [
    "heating_temp",
    "feeder_temp",
    "water_heater_temp",
    "outside_temp",
    "return_temp",
    "exhaust_temp",
    "optical_temp",
    "upper_buffer_temp",
    "lower_buffer_temp",
    "upper_solar_temp",
    "lower_solar_temp",
    "fireplace_temp",
    "total_gain",
    "hydraulic_coupler_temp",
    "exchanger_temp",
    "air_in_temp",
    "air_out_temp",
]

UNIT_KW = "kW"
UNIT_KG_H = "kg/h"

# klucz -> (człon enum Metric, schemat czujnika)
OTHER = {
    "fan_power": ("FanPower", dict(unit_of_measurement=UNIT_PERCENT, accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT)),
    "fuel_level": ("FuelLevel", dict(unit_of_measurement=UNIT_PERCENT, accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT)),
    "boiler_load": ("BoilerLoad", dict(unit_of_measurement=UNIT_PERCENT, accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT)),
    "boiler_power": ("BoilerPower", dict(unit_of_measurement=UNIT_KW, accuracy_decimals=1, state_class=STATE_CLASS_MEASUREMENT)),
    "fuel_consumption": ("FuelConsumption", dict(unit_of_measurement=UNIT_KG_H, accuracy_decimals=2, state_class=STATE_CLASS_MEASUREMENT)),
    "heating_target": ("HeatingTarget", dict(unit_of_measurement=UNIT_CELSIUS, accuracy_decimals=0, device_class=DEVICE_CLASS_TEMPERATURE, state_class=STATE_CLASS_MEASUREMENT)),
    "heating_status": ("HeatingStatus", dict(accuracy_decimals=0)),
    "water_heater_target": ("WaterHeaterTarget", dict(unit_of_measurement=UNIT_CELSIUS, accuracy_decimals=0, device_class=DEVICE_CLASS_TEMPERATURE, state_class=STATE_CLASS_MEASUREMENT)),
    "water_heater_status": ("WaterHeaterStatus", dict(accuracy_decimals=0)),
    "pending_alerts": ("PendingAlerts", dict(accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT)),
    "lambda_level": ("LambdaLevel", dict(unit_of_measurement=UNIT_PERCENT, accuracy_decimals=1, state_class=STATE_CLASS_MEASUREMENT)),
    "lambda_target": ("LambdaTarget", dict(accuracy_decimals=0)),
    "lambda_state": ("LambdaState", dict(accuracy_decimals=0)),
}

DIAG = dict(entity_category=ENTITY_CATEGORY_DIAGNOSTIC, accuracy_decimals=0)
COUNTER = dict(DIAG, state_class=STATE_CLASS_TOTAL_INCREASING)
DIAGNOSTICS = {
    "frames_ok": ("FramesOk", COUNTER),
    "errors_crc": ("ErrCrc", COUNTER),
    "errors_end": ("ErrEnd", COUNTER),
    "errors_len": ("ErrLen", COUNTER),
    "errors_junk": ("ErrJunk", COUNTER),
    "bytes_in": ("BytesIn", COUNTER),
    "bytes_junk": ("BytesJunk", COUNTER),
    "frame_age": ("FrameAgeS", dict(DIAG, unit_of_measurement="s", accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT)),
    "sensor_age": ("SensorAgeS", dict(DIAG, unit_of_measurement="s", accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT)),
    "dump_used": ("DumpUsedPct", dict(DIAG, unit_of_measurement=UNIT_PERCENT, accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT)),
    "schema_entries": ("SchemaEntries", DIAG),
    "regdata_undecoded": ("RegdataBad", COUNTER),
}

REGDATA_SCHEMA = sensor.sensor_schema(accuracy_decimals=1, state_class=STATE_CLASS_MEASUREMENT).extend(
    {
        cv.Required(CONF_PARAM_ID): cv.int_range(min=0, max=65535),
        cv.Optional(CONF_SCALE, default=1.0): cv.float_,
    }
)

_schema = {cv.GenerateID(CONF_PLUM_LISTENER_ID): cv.use_id(PlumListener)}
for _name in TEMPERATURES:
    _schema[cv.Optional(_name)] = sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    )
for _name, (_member, _kw) in {**OTHER, **DIAGNOSTICS}.items():
    _schema[cv.Optional(_name)] = sensor.sensor_schema(**_kw)
_schema[cv.Optional(CONF_REGDATA)] = cv.ensure_list(REGDATA_SCHEMA)

CONFIG_SCHEMA = cv.Schema(_schema)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_PLUM_LISTENER_ID])

    for index, name in enumerate(TEMPERATURES):
        if name in config:
            s = await sensor.new_sensor(config[name])
            cg.add(hub.add_metric(cg.RawExpression(f"::plum_listener::metric_temperature({index})"), s))

    for name, (member, _kw) in {**OTHER, **DIAGNOSTICS}.items():
        if name in config:
            s = await sensor.new_sensor(config[name])
            cg.add(hub.add_metric(cg.RawExpression(f"::plum_listener::Metric::{member}"), s))

    for conf in config.get(CONF_REGDATA, []):
        s = await sensor.new_sensor(conf)
        cg.add(hub.add_regdata(conf[CONF_PARAM_ID], conf[CONF_SCALE], s))
