import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import select, text_sensor
from esphome.components.shelly_blu_bridge import common, shared
from esphome.const import CONF_ID

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["sensor", "button", "switch", "text_sensor", "select"]
MULTI_CONF = True

shelly_blu_rc_button_4_ns = cg.esphome_ns.namespace("shelly_blu_rc_button_4")

ShellyBluRcButton4 = shelly_blu_rc_button_4_ns.class_("ShellyBluRcButton4", cg.Component)
ShellyBluRcButton4EventTrigger = shelly_blu_rc_button_4_ns.class_(
    "ShellyBluRcButton4EventTrigger", automation.Trigger.template()
)

# The PIN this model expects for bonding while it is still unencrypted. Taken from
# shared.py so the schema default and the collision check cannot drift apart.
DEFAULT_BLE_PASSKEY = shared.FACTORY_BLE_PASSKEY["SBBT-004CUS"]

CONF_MULTICLICK_SELECT = "multiclick_select"
CONF_MULTICLICK_SPEED = "multiclick_speed"

EVENT_CODE_BY_NAME = {
    "press": 0x01,
    "double_press": 0x02,
    "triple_press": 0x03,
    "long_press": 0x04,
    "hold": 0x80,
    "release": 0xFE,
    "long_double_press": 0x05,
    "long_triple_press": 0x06,
}

BUTTON_EVENT_KEYS = common.event_keys_per_button(EVENT_CODE_BY_NAME, 4)

schema = {
    **common.device_schema(ShellyBluRcButton4),
    **common.standard_entities_schema(locate=True),
    cv.Optional(CONF_MULTICLICK_SELECT): select.select_schema(
        shared.ShellyBluButtonMulticlickSelect,
        icon="mdi:tune-variant",
    ).extend(cv.COMPONENT_SCHEMA),
    cv.Optional(CONF_MULTICLICK_SPEED): text_sensor.text_sensor_schema(
        entity_category="diagnostic",
        icon="mdi:timer-outline",
    ),
    cv.Optional(common.CONF_BATTERY): common.battery_schema(),
}
common.add_event_schema(schema, BUTTON_EVENT_KEYS, ShellyBluRcButton4EventTrigger)

CONFIG_SCHEMA = common.finish_schema(schema)


async def _register_multiclick_select(config, var):
    await shared.register_optional_multiclick_select(config, CONF_MULTICLICK_SELECT, var)


FINAL_VALIDATE_SCHEMA = common.final_validate_passkeys


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await common.configure_device(config, var, DEFAULT_BLE_PASSKEY)
    await common.register_standard_entities(config, var, before_status=_register_multiclick_select)
    await shared.register_optional_text_sensor(
        config, CONF_MULTICLICK_SPEED, var.set_multiclick_speed_sensor
    )
    await common.register_sensors(config, ((common.CONF_BATTERY, var.set_battery_sensor),))
    await common.register_event_triggers(config, var, BUTTON_EVENT_KEYS)
