"""Inverter identity, mesh topology and validated M1 fault history."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import text_sensor
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC
from . import CONF_GATEWAY_ID, FoxessGateway

DEPENDENCIES = ["foxess_gateway"]
CONF_SERIAL = "serial"
TEXT_SENSOR_FIELDS = (
    "model", "firmware", "module", "family", "operating_state", "mesh_role",
    "mesh_peer_serial", "last_fault_code", "last_fault_message", "last_fault_timestamp", "relay_mode",
)
CONFIG_SCHEMA = cv.All(cv.Schema({
    cv.GenerateID(CONF_GATEWAY_ID): cv.use_id(FoxessGateway),
    cv.Required(CONF_SERIAL): cv.All(cv.string_strict, cv.Length(min=1, max=32)),
    **{cv.Optional(key): text_sensor.text_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC)
       for key in TEXT_SENSOR_FIELDS},
}), cv.has_at_least_one_key(*TEXT_SENSOR_FIELDS))


async def to_code(config):
    gateway = await cg.get_variable(config[CONF_GATEWAY_ID])
    for key in TEXT_SENSOR_FIELDS:
        if key in config:
            target = await text_sensor.new_text_sensor(config[key])
            cg.add(gateway.get_entity_manager().set_text_sensor_field(config[CONF_SERIAL], key, target))
