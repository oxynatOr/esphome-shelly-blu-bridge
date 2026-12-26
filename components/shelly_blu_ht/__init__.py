import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import binary_sensor, button, number, sensor
from esphome.components.shelly_blu_bridge import common, shared
from esphome.const import CONF_ID

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["binary_sensor", "sensor", "button", "number", "switch", "text_sensor"]
MULTI_CONF = True

shelly_blu_ht_ns = cg.esphome_ns.namespace("shelly_blu_ht")

ShellyBluHt = shelly_blu_ht_ns.class_(
    "ShellyBluHt", cg.Component
)
ShellyBluHtOffsetNumber = shelly_blu_ht_ns.class_("ShellyBluHtOffsetNumber", number.Number)
ShellyBluHtReadInfoButton = shelly_blu_ht_ns.class_("ShellyBluHtReadInfoButton", button.Button)
ShellyBluHtReadOffsetsButton = shelly_blu_ht_ns.class_(
    "ShellyBluHtReadOffsetsButton", button.Button
)
ShellyBluHtEventTrigger = shelly_blu_ht_ns.class_(
    "ShellyBluHtEventTrigger", automation.Trigger.template()
)

CONF_TEMPERATURE = "temperature"
CONF_HUMIDITY = "humidity"
CONF_TEMPERATURE_OFFSET = "temperature_offset"
CONF_HUMIDITY_OFFSET = "humidity_offset"
CONF_READ_OFFSETS_BUTTON = "read_offsets_button"
CONF_CONNECTIVITY = "connectivity"
CONF_TIMEOUT = "timeout"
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
DEFAULT_BLE_PASSKEY = shared.FACTORY_BLE_PASSKEY["SBHT-203C"]

schema = {
    **common.device_schema(ShellyBluHt),
    cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
        unit_of_measurement="°C",
        accuracy_decimals=1,
        device_class="temperature",
        state_class="measurement",
    ),
    cv.Optional(CONF_HUMIDITY): sensor.sensor_schema(
        unit_of_measurement="%",
        accuracy_decimals=0,
        device_class="humidity",
        state_class="measurement",
    ),
    cv.Optional(CONF_TEMPERATURE_OFFSET): number.number_schema(
        ShellyBluHtOffsetNumber,
        unit_of_measurement="°C",
        icon="mdi:thermometer-plus",
        entity_category="config",
    ),
    cv.Optional(CONF_HUMIDITY_OFFSET): number.number_schema(
        ShellyBluHtOffsetNumber,
        unit_of_measurement="%",
        icon="mdi:water-percent",
        entity_category="config",
    ),
    # The H&T reads its info by UUID, so it has its own device info button instead of the shared one.
    cv.Optional(common.CONF_DEVICE_INFO_BUTTON): button.button_schema(
        ShellyBluHtReadInfoButton,
        icon="mdi:information-outline",
        entity_category="diagnostic",
    ),
    cv.Optional(CONF_READ_OFFSETS_BUTTON): button.button_schema(
        ShellyBluHtReadOffsetsButton,
        icon="mdi:download",
        entity_category="diagnostic",
    ),
    cv.Optional(CONF_TIMEOUT, default="5min"): cv.positive_time_period_milliseconds,
    cv.Optional(CONF_CONNECTIVITY): binary_sensor.binary_sensor_schema(
        device_class="connectivity",
        entity_category="diagnostic",
    ),
    cv.Optional(common.CONF_BATTERY): common.battery_schema(),
    cv.Optional(common.CONF_FIRMWARE_VERSION): common.firmware_version_schema(),
    cv.Optional(common.CONF_MIC_FAILURES): common.mic_failures_schema(),
    cv.Optional(common.CONF_COUNTER): common.counter_schema(),
    **common.standard_entities_schema(device_info_button=False, beacon=False),
}
common.add_event_schema(schema, EVENT_CODE_BY_KEY, ShellyBluHtEventTrigger)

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
    await common.register_standard_entities(config, var, device_info_button=False)
    await shared.register_optional_text_sensor(
        config, common.CONF_FIRMWARE_VERSION, var.set_firmware_version_sensor
    )

    if CONF_TEMPERATURE_OFFSET in config:
        num = await number.new_number(
            config[CONF_TEMPERATURE_OFFSET], var, False, min_value=-10.0, max_value=10.0, step=0.1
        )
        cg.add(var.set_temperature_offset_entity(num))
    if CONF_HUMIDITY_OFFSET in config:
        num = await number.new_number(
            config[CONF_HUMIDITY_OFFSET], var, True, min_value=-20.0, max_value=20.0, step=1.0
        )
        cg.add(var.set_humidity_offset_entity(num))
    cg.add(var.set_stale_timeout(config[CONF_TIMEOUT]))
    if CONF_CONNECTIVITY in config:
        conn = await binary_sensor.new_binary_sensor(config[CONF_CONNECTIVITY])
        cg.add(var.set_connectivity_sensor(conn))

    if common.CONF_DEVICE_INFO_BUTTON in config:
        await button.new_button(config[common.CONF_DEVICE_INFO_BUTTON], var)
    if CONF_READ_OFFSETS_BUTTON in config:
        await button.new_button(config[CONF_READ_OFFSETS_BUTTON], var)

    await common.register_sensors(
        config,
        (
            (CONF_TEMPERATURE, var.set_temperature_sensor),
            (CONF_HUMIDITY, var.set_humidity_sensor),
            (common.CONF_BATTERY, var.set_battery_sensor),
            (common.CONF_MIC_FAILURES, var.set_mic_failures_sensor),
            (common.CONF_COUNTER, var.set_counter_sensor),
        ),
    )
    await common.register_event_triggers(config, var, EVENT_CODE_BY_KEY)
