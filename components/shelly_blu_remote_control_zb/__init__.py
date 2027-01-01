import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import sensor
from esphome.components.shelly_blu_bridge import common, shared
from esphome.const import CONF_ID, CONF_TRIGGER_ID

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["sensor", "button", "switch", "text_sensor"]
MULTI_CONF = True

shelly_blu_remote_control_zb_ns = cg.esphome_ns.namespace("shelly_blu_remote_control_zb")

ShellyBluRemoteControlZb = shelly_blu_remote_control_zb_ns.class_(
    "ShellyBluRemoteControlZb", cg.Component
)
ShellyBluRemoteControlZbEventTrigger = shelly_blu_remote_control_zb_ns.class_(
    "ShellyBluRemoteControlZbEventTrigger", automation.Trigger.template()
)
ShellyBluRemoteControlZbWheelTrigger = shelly_blu_remote_control_zb_ns.class_(
    "ShellyBluRemoteControlZbWheelTrigger", automation.Trigger.template(cg.int_)
)

# The PIN this model expects for bonding while it is still unencrypted. Taken from
# shared.py so the schema default and the collision check cannot drift apart.
DEFAULT_BLE_PASSKEY = shared.FACTORY_BLE_PASSKEY["SBRC-005B"]

CONF_ACTIVE_CHANNEL = "active_channel"
CONF_ROTATION_X = "rotation_x"
CONF_ROTATION_Y = "rotation_y"
CONF_ROTATION_Z = "rotation_z"
CONF_ON_WHEEL = "on_wheel"

# This device emits only press (0x01) and hold (0x80) per button (verified from capture).
EVENT_CODE_BY_NAME = {
    "press": 0x01,
    "hold": 0x80,
}

ROTATION_KEYS = [CONF_ROTATION_X, CONF_ROTATION_Y, CONF_ROTATION_Z]

BUTTON_EVENT_KEYS = common.event_keys_per_button(EVENT_CODE_BY_NAME, 2)


def _rotation_sensor_schema():
    return sensor.sensor_schema(
        unit_of_measurement="°",
        accuracy_decimals=1,
        state_class="measurement",
        entity_category="diagnostic",
        icon="mdi:rotate-3d-variant",
    )


schema = {
    **common.device_schema(ShellyBluRemoteControlZb),
    # No bindkey_log_button: this model never advertises encrypted BTHome, so there is no key to log.
    **common.standard_entities_schema(locate=True, bindkey_log=False),
    cv.Optional(common.CONF_BATTERY): common.battery_schema(),
    cv.Optional(CONF_ACTIVE_CHANNEL): sensor.sensor_schema(
        accuracy_decimals=0,
        entity_category="diagnostic",
        icon="mdi:numeric",
    ),
    cv.Optional(CONF_ROTATION_X): _rotation_sensor_schema(),
    cv.Optional(CONF_ROTATION_Y): _rotation_sensor_schema(),
    cv.Optional(CONF_ROTATION_Z): _rotation_sensor_schema(),
    cv.Optional(CONF_ON_WHEEL): automation.validate_automation(
        {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluRemoteControlZbWheelTrigger)}
    ),
}
common.add_event_schema(schema, BUTTON_EVENT_KEYS, ShellyBluRemoteControlZbEventTrigger)

CONFIG_SCHEMA = common.finish_schema(schema)


FINAL_VALIDATE_SCHEMA = common.final_validate_passkeys


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await common.configure_device(config, var, DEFAULT_BLE_PASSKEY)
    await common.register_standard_entities(config, var)

    await common.register_sensors(
        config,
        (
            (common.CONF_BATTERY, var.set_battery_sensor),
            (CONF_ACTIVE_CHANNEL, var.set_active_channel_sensor),
        ),
    )
    for axis, key in enumerate(ROTATION_KEYS):
        if key in config:
            rot = await sensor.new_sensor(config[key])
            cg.add(var.set_rotation_sensor(axis, rot))

    for conf in config.get(CONF_ON_WHEEL, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [(cg.int_, "steps")], conf)

    await common.register_event_triggers(config, var, BUTTON_EVENT_KEYS)
