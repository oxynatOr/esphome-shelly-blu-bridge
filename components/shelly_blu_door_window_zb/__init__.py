import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import binary_sensor, number, sensor, switch, text_sensor
from esphome.components.shelly_blu_bridge import common, shared
from esphome.const import CONF_ID, CONF_MODEL

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["binary_sensor", "sensor", "button", "number", "switch", "text_sensor"]
MULTI_CONF = True

shelly_blu_door_window_zb_ns = cg.esphome_ns.namespace("shelly_blu_door_window_zb")

ShellyBluDoorWindowZb = shelly_blu_door_window_zb_ns.class_("ShellyBluDoorWindowZb", cg.Component)
ShellyBluDoorWindowZbNumber = shelly_blu_door_window_zb_ns.class_("ShellyBluDoorWindowZbNumber", number.Number)
ShellyBluDoorWindowZbSwitch = shelly_blu_door_window_zb_ns.class_("ShellyBluDoorWindowZbSwitch", switch.Switch)
ShellyBluDoorWindowZbPressTrigger = shelly_blu_door_window_zb_ns.class_(
    "ShellyBluDoorWindowZbPressTrigger", automation.Trigger.template()
)

CONF_WINDOW = "window"
CONF_ROTATION = "rotation"
CONF_LIGHT_LEVEL = "light_level"
CONF_CONNECTIVITY = "connectivity"
CONF_TIMEOUT = "timeout"
CONF_ON_PRESS = "on_press"

# SKU: (device type id, has a light sensor). The factory PIN of each is in shared.py.
MODELS = {
    "SBDW-302C": (0x0021, False),  # Door/Window Outdoor ZB
    "SBDW-203C": (0x0020, True),  # Door/Window Mini ZB
}
DEFAULT_MODEL = "SBDW-302C"

# The settings the device stores. The keys are the ones of the table in door_window_zb_settings.h.
# (key, icon, unit, min, max, step). 0 to 90 is the documented range.
SETTING_NUMBERS = {
    "angle_threshold": ("mdi:angle-acute", "°", 0, 90, 1),
    "dark_threshold": ("mdi:weather-night", "lx", 0, 10000, 1),
    "bright_threshold": ("mdi:weather-sunny", "lx", 0, 10000, 1),
}
SETTING_SWITCHES = {
    "zigbee_switch": "mdi:zigbee",
}

# Only on the models with a light sensor.
LIGHT_OPTIONS = (CONF_LIGHT_LEVEL, "dark_threshold", "bright_threshold")

schema = {
    **common.device_schema(ShellyBluDoorWindowZb),
    cv.Optional(CONF_MODEL, default=DEFAULT_MODEL): cv.one_of(*MODELS, upper=True),
    cv.Optional(CONF_WINDOW): binary_sensor.binary_sensor_schema(device_class="window"),
    cv.Optional(CONF_ROTATION): sensor.sensor_schema(
        unit_of_measurement="°",
        accuracy_decimals=1,
        state_class="measurement",
        icon="mdi:angle-acute",
    ),
    # Text and not lux: the device only sends dark, twilight or bright.
    cv.Optional(CONF_LIGHT_LEVEL): text_sensor.text_sensor_schema(icon="mdi:brightness-6"),
    **{
        cv.Optional(key): number.number_schema(
            ShellyBluDoorWindowZbNumber,
            icon=icon,
            unit_of_measurement=unit,
            entity_category="config",
        )
        for key, (icon, unit, _lo, _hi, _step) in SETTING_NUMBERS.items()
    },
    **{
        cv.Optional(key): switch.switch_schema(
            ShellyBluDoorWindowZbSwitch, icon=icon, entity_category="config"
        )
        for key, icon in SETTING_SWITCHES.items()
    },
    # Shelly documents a frame every 60 minutes for the indoor model when nothing happens: two of those plus a margin.
    cv.Optional(CONF_TIMEOUT, default="130min"): cv.positive_time_period_milliseconds,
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
# The short press is the only button event in the capture and in the API page of the indoor model.
common.add_event_schema(schema, (CONF_ON_PRESS,), ShellyBluDoorWindowZbPressTrigger)


def validate_model(config):
    """The light options need a model with a light sensor."""
    if MODELS[config[CONF_MODEL]][1]:
        return config
    for key in LIGHT_OPTIONS:
        if key in config:
            raise cv.Invalid(
                f"'{key}' needs a light sensor, which the {config[CONF_MODEL]} does not have. "
                f"For the Door/Window Mini ZB set 'model: SBDW-203C'.",
                path=[key],
            )
    return config


CONFIG_SCHEMA = cv.All(common.finish_schema(schema), validate_model)


FINAL_VALIDATE_SCHEMA = common.final_validate_passkeys


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    model = config[CONF_MODEL]
    device_type_id, has_light = MODELS[model]
    cg.add(var.set_model(device_type_id, has_light))
    # The PIN the model expects for bonding while it is still unencrypted.
    await common.configure_device(config, var, shared.FACTORY_BLE_PASSKEY[model])
    await common.register_standard_entities(config, var)
    await shared.register_optional_text_sensor(
        config, common.CONF_FIRMWARE_VERSION, var.set_firmware_version_sensor
    )

    await shared.register_optional_text_sensor(config, CONF_LIGHT_LEVEL, var.set_light_level_sensor)

    if CONF_WINDOW in config:
        win = await binary_sensor.new_binary_sensor(config[CONF_WINDOW])
        cg.add(var.set_window_sensor(win))
    cg.add(var.set_stale_timeout(config[CONF_TIMEOUT]))
    if CONF_CONNECTIVITY in config:
        conn = await binary_sensor.new_binary_sensor(config[CONF_CONNECTIVITY])
        cg.add(var.set_connectivity_sensor(conn))

    for key, (_icon, _unit, lo, hi, step) in SETTING_NUMBERS.items():
        if key in config:
            await number.new_number(config[key], var, key, min_value=lo, max_value=hi, step=step)
    for key in SETTING_SWITCHES:
        if key in config:
            await switch.new_switch(config[key], var, key)

    await common.register_sensors(
        config,
        (
            (CONF_ROTATION, var.set_rotation_sensor),
            (common.CONF_BATTERY, var.set_battery_sensor),
            (common.CONF_MIC_FAILURES, var.set_mic_failures_sensor),
            (common.CONF_COUNTER, var.set_counter_sensor),
        ),
    )
    await common.register_event_triggers(config, var, {CONF_ON_PRESS: ()})
