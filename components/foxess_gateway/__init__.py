"""FoxESS gateway with local bootstrap and optional FoxCloud relay."""

import ipaddress
import re

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components import light, socket, switch, text_sensor, time
from esphome.components.esp32 import (
    add_idf_sdkconfig_option,
    get_user_lwip_max_sockets,
    set_idf_sdkconfig_default,
    request_tls,
    require_mbedtls_tls_server,
    require_mbedtls_peer_cert,
    require_mbedtls_sha512,
)
from esphome.const import CONF_ID, CONF_PORT, ENTITY_CATEGORY_DIAGNOSTIC
from esphome.core import CORE
from esphome.coroutine import CoroPriority, coroutine_with_priority

DEPENDENCIES = ["wifi"]
# The manager's production translation unit supports all three entity types,
# even when a YAML configuration enables only one platform.
def AUTO_LOAD(config):
    components = ["sensor", "binary_sensor", "text_sensor"]
    if config["cloud_relay"][CONF_ENABLED]:
        components.append("switch")
    return components

CONF_LISTEN_ADDRESS = "listen_address"
CONF_MAX_CONNECTIONS = "max_connections"
CONF_LISTEN_BACKLOG = "listen_backlog"
CONF_DNS = "dns"
CONF_ENABLED = "enabled"
CONF_DOMAINS = "domains"

MQTT_SCHEMA = cv.Schema(
    {
        cv.Optional("topic_prefix", default="foxess_m1"): cv.publish_topic,
        cv.Optional("discovery_prefix", default="homeassistant"): cv.publish_topic,
        cv.Optional("retain", default=True): cv.boolean,
        cv.Optional("expire_after", default=300): cv.int_range(min=0, max=86400),
        cv.Optional("device_names", default={}): cv.Schema({cv.string_strict: cv.string_strict}),
    }
)

ACTIVITY_LED_SCHEMA = cv.Schema(
    {
        cv.Required("light_id"): cv.use_id(light.LightState),
        cv.Optional("flash_time", default="250ms"): cv.All(
            cv.positive_time_period_milliseconds, cv.Range(min=cv.TimePeriod(milliseconds=1))
        ),
    }
)

foxess_ns = cg.esphome_ns.namespace("foxess_gateway")
FoxessGateway = foxess_ns.class_("FoxessGateway", cg.Component)
FoxessRelaySwitch = foxess_ns.class_("FoxessRelaySwitch", switch.Switch)
DEFAULT_CLOUD_PIN = "0ff6d2d0b548f0a03dced31ce7621a8c9497bdc074d723bc152094e4d299c1b7"


def _cloud_pin(value):
    value = cv.string_strict(value)
    if not re.fullmatch(r"[0-9a-fA-F]{64}", value):
        raise cv.Invalid("must be a 64-character hexadecimal SHA-256 certificate pin")
    return value.lower()


def _cloud_relay_entities(config):
    if config[CONF_ENABLED]:
        config["relay_control"] = switch.switch_schema(
            FoxessRelaySwitch, default_restore_mode="ALWAYS_ON"
        )({"name": "FoxESS Cloud Relay"})
        config["relay_status"] = text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        )({"name": "FoxESS Cloud Relay Status"})
    return config


CLOUD_RELAY_SCHEMA = cv.All(cv.Schema({
    cv.Optional(CONF_ENABLED, default=False): cv.boolean,
    cv.Optional("certificate_sha256"): _cloud_pin,
    cv.Optional("next_certificate_sha256"): _cloud_pin,
}), _cloud_relay_entities)

# Platform references resolve to the gateway; it owns its entity manager.
CONF_GATEWAY_ID = "gateway_id"


def _ipv4(value):
    try:
        return str(ipaddress.IPv4Address(str(value)))
    except ipaddress.AddressValueError as exc:
        raise cv.Invalid("must be a valid IPv4 address") from exc


def _domain(value):
    value = cv.string_strict(value).lower().rstrip(".")
    bare = value[2:] if value.startswith("*.") else value
    if not bare or len(bare) > 253 or any(
        not label or len(label) > 63 or label[0] == "-" or label[-1] == "-" or
        any(not (ch.isascii() and (ch.isalnum() or ch == "-")) for ch in label)
        for label in bare.split(".")
    ):
        raise cv.Invalid("invalid DNS name (only a leading '*.' wildcard is allowed)")
    if "*" in bare:
        raise cv.Invalid("wildcards are only allowed as leading '*.'")
    return value


DNS_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_ENABLED, default=True): cv.boolean,
        cv.Optional(CONF_DOMAINS, default=["foxesscloud.com", "*.foxesscloud.com"]):
            cv.All(cv.ensure_list(_domain), cv.Length(min=1, max=12)),
    }
)

def _consume_gateway_sockets(config):
    if not config["cloud_relay"][CONF_ENABLED]:
        return config
    connections = config[CONF_MAX_CONNECTIONS]
    socket.consume_sockets(connections, "foxess_cloud_relay")(config)
    socket.consume_sockets(connections, "foxess_gateway")(config)
    socket.consume_sockets(1, "foxess_gateway", socket.SocketType.TCP_LISTEN)(config)
    if config[CONF_DNS][CONF_ENABLED]:
        socket.consume_sockets(1, "foxess_dns", socket.SocketType.UDP)(config)
    return config


@coroutine_with_priority(CoroPriority.FINAL)
async def _reserve_relay_socket_capacity():
    # Keep ESPHome's component estimates and explicit user overrides. Start
    # relay builds at the diagnostic capacity that accommodated the STA probe.
    if get_user_lwip_max_sockets() is None:
        counts = socket.get_socket_counts()
        capacity = max(16, counts.tcp + counts.tcp_listen + counts.udp)
        add_idf_sdkconfig_option("CONFIG_LWIP_MAX_SOCKETS", capacity)


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(FoxessGateway),
            cv.Optional("activity_led"): ACTIVITY_LED_SCHEMA,
            cv.Optional("mqtt_discovery"): cv.All(MQTT_SCHEMA, cv.requires_component("mqtt")),
            cv.Optional("time_id"): cv.use_id(time.RealTimeClock),
            cv.Optional(CONF_LISTEN_ADDRESS, default="8.209.116.72"): _ipv4,
            cv.Optional(CONF_PORT, default=14431): cv.port,
            cv.Optional(CONF_MAX_CONNECTIONS, default=2): cv.int_range(min=1, max=4),
            cv.Optional(CONF_LISTEN_BACKLOG, default=2): cv.int_range(min=1, max=16),
            cv.Optional(CONF_DNS, default={}): DNS_SCHEMA,
            cv.Optional("telemetry_timeout", default=300): cv.int_range(min=1, max=86400),
            cv.Optional("cloud_relay", default={}): CLOUD_RELAY_SCHEMA,
            cv.Optional("idle_timeout", default=0): cv.int_range(min=0, max=86400),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    _consume_gateway_sockets,
)


def validate_mqtt_status(config):
    if "mqtt_discovery" not in config:
        return config

    mqtt = fv.full_config.get()["mqtt"]
    topic = config["mqtt_discovery"]["topic_prefix"] + "/status"
    for key, payload in (("birth_message", "online"), ("will_message", "offline"),
                         ("shutdown_message", "offline")):
        message = mqtt.get(key) or {}
        if message.get("topic") != topic or message.get("payload") != payload or not message.get("retain"):
            raise cv.Invalid(f"mqtt.{key} must retain {payload!r} on {topic!r} for FoxESS MQTT discovery")
    return config


FINAL_VALIDATE_SCHEMA = validate_mqtt_status


async def to_code(config):
    # ESPHome 2026.11 otherwise strips unused TLS-server code from mbedTLS.
    request_tls()
    require_mbedtls_tls_server()
    require_mbedtls_sha512()

    # Dynamic TLS buffers: release communication buffers during idle periods,
    # reallocating on demand. Reduces per-session idle memory significantly.
    set_idf_sdkconfig_default("CONFIG_MBEDTLS_DYNAMIC_BUFFER", True)

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    cg.add(var.set_listen_address(config[CONF_LISTEN_ADDRESS]))
    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_max_connections(config[CONF_MAX_CONNECTIONS]))
    cg.add(var.set_listen_backlog(config[CONF_LISTEN_BACKLOG]))
    cg.add(var.set_telemetry_timeout(config["telemetry_timeout"]))
    cg.add(var.set_idle_timeout(config["idle_timeout"]))

    relay = config["cloud_relay"]
    if relay[CONF_ENABLED]:
        cg.add_define("USE_FOXESS_CLOUD_RELAY")
        require_mbedtls_peer_cert()
        CORE.add_job(_reserve_relay_socket_capacity)
        cg.add(var.configure_relay(relay.get("certificate_sha256", DEFAULT_CLOUD_PIN),
                                   relay.get("next_certificate_sha256", "")))
        control = await switch.new_switch(relay["relay_control"])
        cg.add(control.set_gateway(var))
        cg.add(var.set_relay_switch(control))
        status = await text_sensor.new_text_sensor(relay["relay_status"])
        cg.add(var.set_relay_status(status))

    dns = config[CONF_DNS]
    cg.add(var.set_dns_enabled(dns[CONF_ENABLED]))
    for domain in dns[CONF_DOMAINS]:
        cg.add(var.add_dns_domain(domain))

    if "activity_led" in config:
        led = config["activity_led"]
        state = await cg.get_variable(led["light_id"])
        cg.add_define("USE_FOXESS_ACTIVITY_LED")
        cg.add(var.set_activity_led(state, led["flash_time"]))

    if "mqtt_discovery" in config:
        mqtt = config["mqtt_discovery"]
        cg.add_define("USE_FOXESS_MQTT_DISCOVERY")
        cg.add(var.mqtt_discovery().configure(mqtt["topic_prefix"], mqtt["discovery_prefix"],
                                             mqtt["retain"], mqtt["expire_after"]))
        for serial, name in mqtt["device_names"].items():
            cg.add(var.mqtt_discovery().set_device_name(serial, name))

    if "time_id" in config:
        clock = await cg.get_variable(config["time_id"])
        cg.add(var.get_entity_manager().set_time_source(clock))
        if "mqtt_discovery" in config:
            cg.add(var.mqtt_discovery().set_time_source(clock))
