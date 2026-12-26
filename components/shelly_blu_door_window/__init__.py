import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import binary_sensor, sensor
from esphome.components.shelly_blu_bridge import common, shared
from esphome.const import CONF_ID

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["binary_sensor", "sensor", "button", "switch", "text_sensor"]
MULTI_CONF = True

shelly_blu_door_window_ns = cg.esphome_ns.namespace("shelly_blu_door_window")

ShellyBluDoorWindow = shelly_blu_door_window_ns.class_(
    "ShellyBluDoorWindow", cg.Component
)
ShellyBluDoorWindowEventTrigger = shelly_blu_door_window_ns.class_(
    "ShellyBluDoorWindowEventTrigger", automation.Trigger.template()
)

CONF_WINDOW = "window"
CONF_ILLUMINANCE = "illuminance"
CONF_ROTATION = "rotation"
CONF_ON_PRESS = "on_press"
CONF_ON_HOLD = "on_hold"

# BTHome 0x3A event codes. Hold is 0x80 from FW 1.0.20 on and 0xFE before that; the
# component maps both onto the hold trigger (SPEC section 4).
EVENT_CODE_BY_KEY = {
    CONF_ON_PRESS: 0x01,
    CONF_ON_HOLD: 0x80,
}

# The PIN this model expects for bonding while it is still unencrypted. Taken from
# shared.py so the schema default and the collision check cannot drift apart.
DEFAULT_BLE_PASSKEY = shared.FACTORY_BLE_PASSKEY["SBDW-002C"]

schema = {
    **common.device_schema(ShellyBluDoorWindow),
    cv.Optional(CONF_WINDOW): binary_sensor.binary_sensor_schema(
        device_class="window",
    ),
    cv.Optional(CONF_ILLUMINANCE): sensor.sensor_schema(
        unit_of_measurement="lx",
        accuracy_decimals=1,
        device_class="illuminance",
        state_class="measurement",
    ),
    cv.Optional(CONF_ROTATION): sensor.sensor_schema(
        unit_of_measurement="°",
        accuracy_decimals=1,
        state_class="measurement",
        icon="mdi:angle-acute",
    ),
    cv.Optional(common.CONF_BATTERY): common.battery_schema(),
    cv.Optional(common.CONF_FIRMWARE_VERSION): common.firmware_version_schema(),
    cv.Optional(common.CONF_MIC_FAILURES): common.mic_failures_schema(),
    cv.Optional(common.CONF_COUNTER): common.counter_schema(),
    **common.standard_entities_schema(),
}
common.add_event_schema(schema, EVENT_CODE_BY_KEY, ShellyBluDoorWindowEventTrigger)

# The single-button models name their events like the Button1 (on_press, on_hold); the multi-button ones keep
# on_button_<n>_<event>.
CONFIG_SCHEMA = common.finish_schema(
    schema, renames={"on_button_press": CONF_ON_PRESS, "on_button_hold": CONF_ON_HOLD}
)


FINAL_VALIDATE_SCHEMA = common.final_validate_passkeys


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await common.configure_device(config, var, DEFAULT_BLE_PASSKEY)
    await common.register_standard_entities(config, var)
    await shared.register_optional_text_sensor(
        config, common.CONF_FIRMWARE_VERSION, var.set_firmware_version_sensor
    )

    if CONF_WINDOW in config:
        win = await binary_sensor.new_binary_sensor(config[CONF_WINDOW])
        cg.add(var.set_window_sensor(win))

    await common.register_sensors(
        config,
        (
            (CONF_ILLUMINANCE, var.set_illuminance_sensor),
            (CONF_ROTATION, var.set_rotation_sensor),
            (common.CONF_BATTERY, var.set_battery_sensor),
            (common.CONF_MIC_FAILURES, var.set_mic_failures_sensor),
            (common.CONF_COUNTER, var.set_counter_sensor),
        ),
    )
    await common.register_event_triggers(config, var, EVENT_CODE_BY_KEY)
