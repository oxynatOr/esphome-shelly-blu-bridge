import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import binary_sensor, button, number, sensor, text_sensor
from esphome.components.shelly_blu_bridge import shared
from esphome.components.shelly_blu_bridge import get_global_passkey
from esphome.components.shelly_blu_bridge.shared import (
    validate_encryption_key,
    ShellyBluButtonProvisioningButton,
    ShellyBluButtonFactoryResetButton,
    ShellyBluButtonBTHomeSampleButton,
)
from esphome.const import CONF_ID, CONF_NAME, CONF_TRIGGER_ID, ICON_BLUETOOTH

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["binary_sensor", "sensor", "button", "number", "switch", "text_sensor"]
MULTI_CONF = True

shelly_blu_ns = cg.esphome_ns.namespace("shelly_blu_bridge")
shelly_blu_ht_ns = cg.esphome_ns.namespace("shelly_blu_ht")

ShellyBluBridge = shelly_blu_ns.class_("ShellyBluBridge", cg.Component)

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

CONF_PROVISIONING_STATUS = "provisioning_status"
CONF_BRIDGE_ID = "bridge_id"
CONF_MAC_ADDRESS = "mac_address"
CONF_ENCRYPTION_KEY = "encryption_key"
CONF_PASSKEY = "passkey"
CONF_BLE_PASSKEY = "ble_passkey"
CONF_TEMPERATURE = "temperature"
CONF_TEMPERATURE_OFFSET = "temperature_offset"
CONF_HUMIDITY_OFFSET = "humidity_offset"
CONF_READ_OFFSETS_BUTTON = "read_offsets_button"
CONF_CONNECTIVITY = "connectivity"
CONF_TIMEOUT = "timeout"
CONF_READ_BUTTON = "read_button"
CONF_HUMIDITY = "humidity"
CONF_BATTERY = "battery"
CONF_FIRMWARE_VERSION = "firmware_version"
CONF_MIC_FAILURES = "mic_failures"
CONF_COUNTER = "counter"
CONF_PROVISIONING_BUTTON = "provisioning_button"
CONF_FACTORY_RESET_BUTTON = "factory_reset_button"
CONF_BTHOME_SAMPLE_BUTTON = "bthome_sample_button"
CONF_BTHOME_SAMPLE = "bthome_sample"
CONF_ON_BUTTON_PRESS = "on_button_press"
CONF_ON_BUTTON_HOLD = "on_button_hold"

# BTHome 0x3A event codes. Hold is 0x80 from FW 1.0.20 on and 0xFE before that; the
# component maps both onto the hold trigger (SPEC section 4).
EVENT_CODE_BY_KEY = {
    CONF_ON_BUTTON_PRESS: 0x01,
    CONF_ON_BUTTON_HOLD: 0x80,
}

# The PIN this model expects for bonding while it is still unencrypted. Taken from
# shared.py so the schema default and the collision check cannot drift apart.
DEFAULT_BLE_PASSKEY = shared.FACTORY_BLE_PASSKEY["SBHT-203C"]

# The NEW BTHome passkey provisioning writes. It has to differ from the one the device
# currently uses — writing the value it already has is accepted (status=0) but changes
# nothing, so the device never switches to encrypted advertising and the key stays zero.
# Checked against every model's factory PIN by shared.validate_distinct_passkeys.
DEFAULT_PASSKEY = 123456



CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ShellyBluHt),
        cv.Optional(CONF_NAME): cv.string,
        cv.Required(CONF_BRIDGE_ID): cv.use_id(ShellyBluBridge),
        cv.Required(CONF_MAC_ADDRESS): cv.mac_address,
        cv.Optional(CONF_ENCRYPTION_KEY): validate_encryption_key,
        cv.Optional(CONF_PASSKEY): cv.int_range(min=0, max=999999),
        cv.Optional(CONF_BLE_PASSKEY): cv.int_range(
            min=0, max=999999
        ),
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
        # Measurement offsets stored in the device. A change needs a connection, so it waits for the
        # device (a button press, or its next 60 s beacon) and then shows the value the device reports.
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
        # Reads firmware, bootloader MAC, key check, device time and both offsets in one session.
        cv.Optional(CONF_READ_BUTTON): button.button_schema(
            ShellyBluHtReadInfoButton,
            icon="mdi:information-outline",
            entity_category="diagnostic",
        ),
        # Reads both offsets from the device, so the two numbers above show real values.
        cv.Optional(CONF_READ_OFFSETS_BUTTON): button.button_schema(
            ShellyBluHtReadOffsetsButton,
            icon="mdi:download",
            entity_category="diagnostic",
        ),
        # The device sends a beacon every 60 s. After `timeout` without any frame the measurements are
        # published as unknown and `connectivity` goes off. 0s switches the check off.
        cv.Optional(CONF_TIMEOUT, default="5min"): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_CONNECTIVITY): binary_sensor.binary_sensor_schema(
            device_class="connectivity",
            entity_category="diagnostic",
        ),
        cv.Optional(CONF_BATTERY): sensor.sensor_schema(
            unit_of_measurement="%",
            accuracy_decimals=0,
            device_class="battery",
            state_class="measurement",
            entity_category="diagnostic",
        ),
        # Follows the provisioning/config flow so it can be watched in Home
        # Assistant instead of in the log. Distinct from the status sensor,
        # which carries the device's own BLE status byte.
        cv.Optional(CONF_PROVISIONING_STATUS): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:progress-wrench",
        ),

        cv.Optional(CONF_FIRMWARE_VERSION): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:chip",
        ),
        # Counts advertisements whose MIC did not verify — wrong encryption_key or a
        # foreign device advertising on the same MAC.
        cv.Optional(CONF_MIC_FAILURES): sensor.sensor_schema(
            accuracy_decimals=0,
            state_class="total_increasing",
            entity_category="diagnostic",
            icon="mdi:shield-alert",
        ),
        # Encryption counter. Only present on encrypted advertisements. Not monotonic:
        # it restarts at 0 on every reboot/battery change, which makes it a useful
        # reboot indicator (SPEC section 6). ESPHome sensors are float, so wall-clock
        # counter values (~1.79e9) lose their last digits — fine for spotting reboots,
        # not a precise clock.
        cv.Optional(CONF_COUNTER): sensor.sensor_schema(
            accuracy_decimals=0,
            entity_category="diagnostic",
            icon="mdi:counter",
        ),
        cv.Optional(CONF_PROVISIONING_BUTTON): button.button_schema(
            ShellyBluButtonProvisioningButton,
            icon=ICON_BLUETOOTH,
        ).extend(cv.COMPONENT_SCHEMA),
        # Writes the stored bindkey to the log on request, without connecting to the device.
        cv.Optional(shared.CONF_BINDKEY_LOG_BUTTON): shared.bindkey_log_button_schema(),
        cv.Optional(CONF_FACTORY_RESET_BUTTON): button.button_schema(
            ShellyBluButtonFactoryResetButton,
            icon="mdi:restore-alert",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_BTHOME_SAMPLE_BUTTON): button.button_schema(
            ShellyBluButtonBTHomeSampleButton,
            icon="mdi:database-search",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_BTHOME_SAMPLE): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
        ),
        cv.Optional(CONF_ON_BUTTON_PRESS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluHtEventTrigger)}
        ),
        cv.Optional(CONF_ON_BUTTON_HOLD): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluHtEventTrigger)}
        ),
    }
).extend(cv.COMPONENT_SCHEMA)

CONFIG_SCHEMA = CONFIG_SCHEMA.extend(shared.PAIRING_TRIGGER_SCHEMA)
CONFIG_SCHEMA = cv.All(CONFIG_SCHEMA, shared.validate_distinct_passkeys)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    bridge = await cg.get_variable(config[CONF_BRIDGE_ID])
    cg.add(bridge.register_device(var))

    mac = config[CONF_MAC_ADDRESS]
    cg.add(var.set_mac_address(
        mac.parts[0], mac.parts[1], mac.parts[2],
        mac.parts[3], mac.parts[4], mac.parts[5],
    ))

    if CONF_ENCRYPTION_KEY in config:
        cg.add(var.set_encryption_key(config[CONF_ENCRYPTION_KEY]))

    # Explicit setting wins, then the bridge-wide passkey, then this model's
    # fallback. Resolved here rather than as a schema default because the
    # bridge-wide value only exists once the bridge's to_code has run, which the
    # get_variable() above guarantees.
    passkey = config.get(CONF_PASSKEY, get_global_passkey() or DEFAULT_PASSKEY)
    cg.add(var.set_passkey(passkey))
    # Explicit beats remembered beats factory default. The flag exists because at
    # runtime an explicitly written ble_passkey and an applied schema default look
    # identical, and only the former may outrank what provisioning remembered.
    cg.add(var.set_ble_pairing_passkey(
        config.get(CONF_BLE_PASSKEY, DEFAULT_BLE_PASSKEY)
    ))
    cg.add(var.set_ble_passkey_pinned(CONF_BLE_PASSKEY in config))

    await shared.register_optional_button(config, CONF_PROVISIONING_BUTTON, var)
    await shared.register_optional_button(config, shared.CONF_BINDKEY_LOG_BUTTON, var)
    await shared.register_optional_button(config, CONF_FACTORY_RESET_BUTTON, var)
    await shared.register_optional_button(config, CONF_BTHOME_SAMPLE_BUTTON, var)
    await shared.register_optional_text_sensor(
        config, CONF_PROVISIONING_STATUS, var.set_provisioning_status_sensor
    )
    await shared.register_pairing_triggers(config, var)
    await shared.register_optional_text_sensor(
        config, CONF_BTHOME_SAMPLE, var.set_bthome_sample_sensor
    )
    await shared.register_optional_text_sensor(
        config, CONF_FIRMWARE_VERSION, var.set_firmware_version_sensor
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

    if CONF_READ_BUTTON in config:
        await button.new_button(config[CONF_READ_BUTTON], var)
    if CONF_READ_OFFSETS_BUTTON in config:
        await button.new_button(config[CONF_READ_OFFSETS_BUTTON], var)

    for key, setter in (
        (CONF_TEMPERATURE, var.set_temperature_sensor),
        (CONF_HUMIDITY, var.set_humidity_sensor),
        (CONF_BATTERY, var.set_battery_sensor),
        (CONF_MIC_FAILURES, var.set_mic_failures_sensor),
        (CONF_COUNTER, var.set_counter_sensor),
    ):
        if key in config:
            sens = await sensor.new_sensor(config[key])
            cg.add(setter(sens))

    for key, event_code in EVENT_CODE_BY_KEY.items():
        for conf in config.get(key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var, event_code)
            await automation.build_automation(trigger, [], conf)
