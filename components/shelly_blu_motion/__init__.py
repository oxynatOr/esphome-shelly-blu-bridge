import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import binary_sensor, number, select, switch, text_sensor
from esphome.components.shelly_blu_bridge import common, shared
from esphome.const import CONF_ID

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["binary_sensor", "sensor", "button", "number", "select", "switch", "text_sensor"]
MULTI_CONF = True

shelly_blu_motion_ns = cg.esphome_ns.namespace("shelly_blu_motion")

ShellyBluMotion = shelly_blu_motion_ns.class_("ShellyBluMotion", cg.Component)
ShellyBluMotionNumber = shelly_blu_motion_ns.class_("ShellyBluMotionNumber", number.Number)
ShellyBluMotionSelect = shelly_blu_motion_ns.class_("ShellyBluMotionSelect", select.Select)
ShellyBluMotionSwitch = shelly_blu_motion_ns.class_("ShellyBluMotionSwitch", switch.Switch)
ShellyBluMotionPressTrigger = shelly_blu_motion_ns.class_(
    "ShellyBluMotionPressTrigger", automation.Trigger.template()
)

CONF_MOTION = "motion"
CONF_LIGHT_LEVEL = "light_level"
CONF_CONNECTIVITY = "connectivity"
CONF_TIMEOUT = "timeout"
CONF_ON_PRESS = "on_press"

# The settings the device stores. The keys are the ones of the table in motion_settings.h.
# (key, icon, unit, min, max, step). The documentation names no limits: they are our choice.
SETTING_NUMBERS = {
    "hold_time": ("mdi:timer-outline", "s", 1, 3600, 1),
    "dark_threshold": ("mdi:weather-night", "lx", 0, 10000, 1),
    "bright_threshold": ("mdi:weather-sunny", "lx", 0, 10000, 1),
}
# The place in the list is the value on the device.
SETTING_SELECTS = {
    "motion_sensitivity": ("mdi:motion-sensor", ["low", "medium", "high"]),
    "led_level": ("mdi:led-on", ["off", "low", "high"]),
}
SETTING_SWITCHES = {
    "zigbee_switch": "mdi:zigbee",
}

# The PIN this model expects for bonding while it is still unencrypted. Taken from
# shared.py so the schema default and the collision check cannot drift apart.
DEFAULT_BLE_PASSKEY = shared.FACTORY_BLE_PASSKEY["SBMO-103Z"]

schema = {
    **common.device_schema(ShellyBluMotion),
    cv.Optional(CONF_MOTION): binary_sensor.binary_sensor_schema(device_class="motion"),
    cv.Optional(CONF_LIGHT_LEVEL): text_sensor.text_sensor_schema(icon="mdi:brightness-6"),
    **{
        cv.Optional(key): number.number_schema(
            ShellyBluMotionNumber,
            icon=icon,
            unit_of_measurement=unit,
            entity_category="config",
        )
        for key, (icon, unit, _lo, _hi, _step) in SETTING_NUMBERS.items()
    },
    **{
        cv.Optional(key): select.select_schema(
            ShellyBluMotionSelect, icon=icon, entity_category="config"
        )
        for key, (icon, _options) in SETTING_SELECTS.items()
    },
    **{
        cv.Optional(key): switch.switch_schema(
            ShellyBluMotionSwitch, icon=icon, entity_category="config"
        )
        for key, icon in SETTING_SWITCHES.items()
    },
    # Without beacon mode the device sends only every 15 minutes when nothing happens: two of those plus a margin.
    cv.Optional(CONF_TIMEOUT, default="35min"): cv.positive_time_period_milliseconds,
    cv.Optional(CONF_CONNECTIVITY): binary_sensor.binary_sensor_schema(
        device_class="connectivity",
        entity_category="diagnostic",
    ),
    cv.Optional(common.CONF_BATTERY): common.battery_schema(),
    cv.Optional(common.CONF_FIRMWARE_VERSION): common.firmware_version_schema(),
    cv.Optional(common.CONF_MIC_FAILURES): common.mic_failures_schema(),
    cv.Optional(common.CONF_COUNTER): common.counter_schema(),
    **common.standard_entities_schema(),
}
# The API page lists the short press as the only button event.
common.add_event_schema(schema, (CONF_ON_PRESS,), ShellyBluMotionPressTrigger)

CONFIG_SCHEMA = common.finish_schema(schema)


FINAL_VALIDATE_SCHEMA = common.final_validate_passkeys


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await common.configure_device(config, var, DEFAULT_BLE_PASSKEY)
    await common.register_standard_entities(config, var)
    await shared.register_optional_text_sensor(
        config, common.CONF_FIRMWARE_VERSION, var.set_firmware_version_sensor
    )
    await shared.register_optional_text_sensor(config, CONF_LIGHT_LEVEL, var.set_light_level_sensor)

    if CONF_MOTION in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_MOTION])
        cg.add(var.set_motion_sensor(sens))
    cg.add(var.set_stale_timeout(config[CONF_TIMEOUT]))
    if CONF_CONNECTIVITY in config:
        conn = await binary_sensor.new_binary_sensor(config[CONF_CONNECTIVITY])
        cg.add(var.set_connectivity_sensor(conn))

    for key, (_icon, _unit, lo, hi, step) in SETTING_NUMBERS.items():
        if key in config:
            await number.new_number(config[key], var, key, min_value=lo, max_value=hi, step=step)
    for key, (_icon, options) in SETTING_SELECTS.items():
        if key in config:
            await select.new_select(config[key], var, key, options=options)
    for key in SETTING_SWITCHES:
        if key in config:
            await switch.new_switch(config[key], var, key)

    await common.register_sensors(
        config,
        (
            (common.CONF_BATTERY, var.set_battery_sensor),
            (common.CONF_MIC_FAILURES, var.set_mic_failures_sensor),
            (common.CONF_COUNTER, var.set_counter_sensor),
        ),
    )
    await common.register_event_triggers(config, var, {CONF_ON_PRESS: ()})
