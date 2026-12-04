"""Inverter status and gateway listener readiness."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor
from esphome.const import DEVICE_CLASS_CONNECTIVITY, DEVICE_CLASS_PROBLEM, DEVICE_CLASS_RUNNING, ENTITY_CATEGORY_DIAGNOSTIC
from . import CONF_GATEWAY_ID, FoxessGateway

DEPENDENCIES = ["foxess_gateway"]
CONF_SERIAL = "serial"
BINARY_SENSOR_FIELDS = {
    "connected": binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_CONNECTIVITY),
    "telemetry_fresh": binary_sensor.binary_sensor_schema(),
    "running": binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_RUNNING),
    "fault_active": binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_PROBLEM),
}
DIAGNOSTIC_FIELDS = {
    key: binary_sensor.binary_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC).extend({
        cv.Optional("disabled_by_default", default=True): cv.boolean,
    }) for key in ("tls_ready", "dns_ready")
}


def _validate(config):
    if any(key in config for key in BINARY_SENSOR_FIELDS) and CONF_SERIAL not in config:
        raise cv.Invalid("serial is required for inverter status")
    if not any(key in config for key in (*BINARY_SENSOR_FIELDS, *DIAGNOSTIC_FIELDS)):
        raise cv.Invalid("configure at least one inverter status or readiness sensor")
    return config


CONFIG_SCHEMA = cv.All(cv.Schema({
    cv.GenerateID(CONF_GATEWAY_ID): cv.use_id(FoxessGateway),
    cv.Optional(CONF_SERIAL): cv.All(cv.string_strict, cv.Length(min=1, max=32)),
    **{cv.Optional(key): schema for key, schema in BINARY_SENSOR_FIELDS.items()},
    **{cv.Optional(key): schema for key, schema in DIAGNOSTIC_FIELDS.items()},
}), _validate)


async def to_code(config):
    gateway = await cg.get_variable(config[CONF_GATEWAY_ID])
    manager = gateway.get_entity_manager()
    for key in BINARY_SENSOR_FIELDS:
        if key in config:
            target = await binary_sensor.new_binary_sensor(config[key])
            cg.add(manager.set_binary_sensor_field(config[CONF_SERIAL], key, target))
    for key in DIAGNOSTIC_FIELDS:
        if key in config:
            target = await binary_sensor.new_binary_sensor(config[key])
            cg.add(manager.add_diagnostic_binary_sensor(key, target))
