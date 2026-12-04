"""Inverter telemetry and gateway diagnostics (platform: foxess_gateway)."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import (
    DEVICE_CLASS_CURRENT, DEVICE_CLASS_DATA_SIZE, DEVICE_CLASS_ENERGY,
    DEVICE_CLASS_FREQUENCY, DEVICE_CLASS_POWER, DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_VOLTAGE, ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT, STATE_CLASS_TOTAL_INCREASING,
    UNIT_AMPERE, UNIT_BYTES, UNIT_CELSIUS, UNIT_HERTZ, UNIT_KILOWATT_HOURS,
    UNIT_VOLT, UNIT_WATT,
)
from . import CONF_GATEWAY_ID, FoxessGateway

DEPENDENCIES = ["foxess_gateway"]
CONF_SERIAL = "serial"

# YAML key -> C++ field, unit, precision, device class, state class.
SENSOR_FIELDS = {
    "ac_power": ("ac_power", UNIT_WATT, 0, DEVICE_CLASS_POWER, STATE_CLASS_MEASUREMENT),
    "export_power": ("export_power", UNIT_WATT, 0, DEVICE_CLASS_POWER, STATE_CLASS_MEASUREMENT),
    "ac_voltage": ("ac_voltage_v", UNIT_VOLT, 3, DEVICE_CLASS_VOLTAGE, STATE_CLASS_MEASUREMENT),
    "ac_current": ("ac_current_a", UNIT_AMPERE, 3, DEVICE_CLASS_CURRENT, STATE_CLASS_MEASUREMENT),
    "ac_frequency": ("ac_frequency_hz", UNIT_HERTZ, 3, DEVICE_CLASS_FREQUENCY, STATE_CLASS_MEASUREMENT),
    "pv_power": ("pv_power", UNIT_WATT, 0, DEVICE_CLASS_POWER, STATE_CLASS_MEASUREMENT),
    "temperature": ("temperature_c", UNIT_CELSIUS, 2, DEVICE_CLASS_TEMPERATURE, STATE_CLASS_MEASUREMENT),
    "generation": ("generation_kwh", UNIT_KILOWATT_HOURS, 3, DEVICE_CLASS_ENERGY, STATE_CLASS_TOTAL_INCREASING),
    "export_total": ("export_total_kwh", UNIT_KILOWATT_HOURS, 3, DEVICE_CLASS_ENERGY, STATE_CLASS_TOTAL_INCREASING),
}
for channel in range(1, 5):
    for suffix, unit, precision, device_class in (
        ("power", UNIT_WATT, 0, DEVICE_CLASS_POWER),
        ("voltage", UNIT_VOLT, 3, DEVICE_CLASS_VOLTAGE),
        ("current", UNIT_AMPERE, 3, DEVICE_CLASS_CURRENT),
    ):
        key = f"pv{channel}_{suffix}"
        SENSOR_FIELDS[key] = (key, unit, precision, device_class, STATE_CLASS_MEASUREMENT)

DIAGNOSTIC_FIELDS = {
    "active_connections": sensor.sensor_schema(accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
    **{key: sensor.sensor_schema(accuracy_decimals=0, state_class=STATE_CLASS_TOTAL_INCREASING,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC).extend({cv.Optional("disabled_by_default", default=True): cv.boolean})
       for key in ("total_registrations", "decoded_frames", "crc_failures", "dropped_events")},
    "free_heap": sensor.sensor_schema(unit_of_measurement=UNIT_BYTES, accuracy_decimals=0,
        device_class=DEVICE_CLASS_DATA_SIZE, state_class=STATE_CLASS_MEASUREMENT,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
}


def _validate(config):
    if any(key in config for key in SENSOR_FIELDS) and CONF_SERIAL not in config:
        raise cv.Invalid("serial is required for inverter telemetry")
    if not any(key in config for key in (*SENSOR_FIELDS, *DIAGNOSTIC_FIELDS)):
        raise cv.Invalid("configure at least one telemetry or diagnostic sensor")
    return config


CONFIG_SCHEMA = cv.All(cv.Schema({
    cv.GenerateID(CONF_GATEWAY_ID): cv.use_id(FoxessGateway),
    cv.Optional(CONF_SERIAL): cv.All(cv.string_strict, cv.Length(min=1, max=32)),
    **{cv.Optional(key): sensor.sensor_schema(unit_of_measurement=unit, accuracy_decimals=precision,
        device_class=dc, state_class=sc) for key, (_, unit, precision, dc, sc) in SENSOR_FIELDS.items()},
    **{cv.Optional(key): schema for key, schema in DIAGNOSTIC_FIELDS.items()},
}), _validate)


async def to_code(config):
    gateway = await cg.get_variable(config[CONF_GATEWAY_ID])
    manager = gateway.get_entity_manager()
    for key, (field, *_) in SENSOR_FIELDS.items():
        if key in config:
            target = await sensor.new_sensor(config[key])
            cg.add(manager.set_sensor_field(config[CONF_SERIAL], field, target))
    for key in DIAGNOSTIC_FIELDS:
        if key in config:
            target = await sensor.new_sensor(config[key])
            cg.add(manager.add_diagnostic_sensor(key, target))
