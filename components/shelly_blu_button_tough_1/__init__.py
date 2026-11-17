import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import sensor, text_sensor, button, switch, select
from esphome.components.shelly_blu_bridge import shared
from esphome.components.shelly_blu_bridge import get_global_passkey
from esphome.components.shelly_blu_bridge.shared import (
    validate_encryption_key,
    ShellyBluButtonMulticlickButton,
    ShellyBluButtonMulticlickSelect,
    ShellyBluButtonBuzzerSwitch,
    ShellyBluButtonBeaconSwitch,
    ShellyBluButtonLocateButton,
    ShellyBluButtonTimeSyncButton,
)
from esphome.const import CONF_ID, CONF_TRIGGER_ID, ICON_BLUETOOTH

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["sensor", "text_sensor", "button", "switch", "select"]
MULTI_CONF = True

shelly_blu_ns = cg.esphome_ns.namespace("shelly_blu_bridge")
shelly_blu_button_tough_ns = cg.esphome_ns.namespace("shelly_blu_button_tough")

ShellyBluBridge = shelly_blu_ns.class_("ShellyBluBridge", cg.Component)
ShellyBluButtonTough = shelly_blu_button_tough_ns.class_("ShellyBluButtonTough", cg.Component)
ShellyBluButtonToughProvisioningButton = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughProvisioningButton", button.Button, cg.Component
)
ShellyBluButtonToughFactoryResetButton = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughFactoryResetButton", button.Button, cg.Component
)
ShellyBluButtonToughBTHomeSampleButton = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughBTHomeSampleButton", button.Button, cg.Component
)
ShellyBluButtonToughBuzzerLevelButton = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughBuzzerLevelButton", button.Button, cg.Component
)
ShellyBluButtonToughReadButton = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughReadButton", button.Button, cg.Component
)

ShellyBluButtonToughPressTrigger = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughPressTrigger", automation.Trigger.template()
)
ShellyBluButtonToughDoublePressTrigger = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughDoublePressTrigger", automation.Trigger.template()
)
ShellyBluButtonToughTriplePressTrigger = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughTriplePressTrigger", automation.Trigger.template()
)
ShellyBluButtonToughLongPressTrigger = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughLongPressTrigger", automation.Trigger.template()
)
ShellyBluButtonToughHoldTrigger = shelly_blu_button_tough_ns.class_(
    "ShellyBluButtonToughHoldTrigger", automation.Trigger.template()
)


# Used when neither this device nor the bridge sets a passkey. It has to differ
# from the PIN the device already uses, or the write is a silent no-op.
DEFAULT_PASSKEY = 123456

CONF_PROVISIONING_STATUS = "provisioning_status"
CONF_BRIDGE_ID = "bridge_id"
CONF_MAC_ADDRESS = "mac_address"
CONF_ENCRYPTION_KEY = "encryption_key"
CONF_PASSKEY = "passkey"
CONF_PROVISIONING_BUTTON = "provisioning_button"
CONF_BATTERY = "battery"
CONF_BTHOME_SAMPLE = "bthome_sample"
CONF_FIRMWARE_VERSION = "firmware_version"
CONF_MODEL_NUMBER = "model_number"
CONF_BOOTLOADER_MAC = "bootloader_mac"
CONF_MULTICLICK_SPEED = "multiclick_speed"
CONF_MULTICLICK_SPEED_SENSOR = "multiclick_speed_sensor"
CONF_MAX_CLICKS = "max_clicks"
CONF_STATUS = "status"
CONF_FACTORY_RESET_BUTTON = "factory_reset_button"
CONF_BTHOME_SAMPLE_BUTTON = "bthome_sample_button"
CONF_BUZZER_LEVEL_BUTTON = "buzzer_level_button"
CONF_READ_BUTTON = "read_button"
CONF_DEVICE_INFO_BUTTON = "device_info_button"
CONF_DYNAMIC_KEY_ROTATION = "dynamic_key_rotation"
CONF_MULTICLICK_BUTTON = "multiclick_button"
CONF_MULTICLICK_SELECT = "multiclick_select"
CONF_BUZZER_SWITCH = "buzzer_switch"
CONF_BEACON_SWITCH = "beacon_switch"
CONF_LOCATE_BUTTON = "locate_button"
CONF_TIME_SYNC_BUTTON = "time_sync_button"
CONF_TIME_ID = "time_id"
CONF_ON_PRESS = "on_press"
CONF_ON_DOUBLE_PRESS = "on_double_press"
CONF_ON_TRIPLE_PRESS = "on_triple_press"
CONF_ON_LONG_PRESS = "on_long_press"
CONF_ON_HOLD = "on_hold"


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ShellyBluButtonTough),
        cv.Required(CONF_BRIDGE_ID): cv.use_id(ShellyBluBridge),
        cv.Required(CONF_MAC_ADDRESS): cv.mac_address,
        cv.Optional(CONF_ENCRYPTION_KEY): validate_encryption_key,
        cv.Optional(CONF_PASSKEY): cv.int_range(min=0, max=999999),
        cv.Optional(CONF_DYNAMIC_KEY_ROTATION, default=False): cv.boolean,
        cv.Optional(CONF_MULTICLICK_BUTTON): button.button_schema(
            ShellyBluButtonMulticlickButton,
            icon="mdi:gesture-tap-button",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_MULTICLICK_SELECT): select.select_schema(
            ShellyBluButtonMulticlickSelect,
            icon="mdi:tune-variant",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_BUZZER_SWITCH): switch.switch_schema(
            ShellyBluButtonBuzzerSwitch,
            icon="mdi:volume-high",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_BEACON_SWITCH): switch.switch_schema(
            ShellyBluButtonBeaconSwitch,
            icon="mdi:broadcast",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_LOCATE_BUTTON): button.button_schema(
            ShellyBluButtonLocateButton,
            icon="mdi:map-marker-question",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_TIME_SYNC_BUTTON): button.button_schema(
            ShellyBluButtonTimeSyncButton,
            icon="mdi:clock-sync",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_TIME_ID): cv.use_id(cg.PollingComponent),
        cv.Optional(CONF_PROVISIONING_BUTTON): button.button_schema(
            ShellyBluButtonToughProvisioningButton,
            icon=ICON_BLUETOOTH,
        ).extend(cv.COMPONENT_SCHEMA),
        # Writes the stored bindkey to the log on request, without connecting to the device.
        cv.Optional(shared.CONF_BINDKEY_LOG_BUTTON): shared.bindkey_log_button_schema(),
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
        cv.Optional(CONF_BTHOME_SAMPLE): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
        ),
        cv.Optional(CONF_FIRMWARE_VERSION): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:chip",
        ),
        cv.Optional(CONF_MODEL_NUMBER): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:label-outline",
        ),
        cv.Optional(CONF_BOOTLOADER_MAC): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:network-outline",
        ),
        cv.Optional(CONF_MULTICLICK_SPEED): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:timer-outline",
        ),
        cv.Optional(CONF_MULTICLICK_SPEED_SENSOR): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:timer-outline",
        ),
        cv.Optional(CONF_MAX_CLICKS): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:gesture-tap",
        ),
        cv.Optional(CONF_STATUS): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:information-outline",
        ),
        cv.Optional(CONF_FACTORY_RESET_BUTTON): button.button_schema(
            ShellyBluButtonToughFactoryResetButton,
            icon="mdi:restore-alert",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_BTHOME_SAMPLE_BUTTON): button.button_schema(
            ShellyBluButtonToughBTHomeSampleButton,
            icon="mdi:database-search",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_BUZZER_LEVEL_BUTTON): button.button_schema(
            ShellyBluButtonToughBuzzerLevelButton,
            icon="mdi:volume-medium",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_READ_BUTTON): button.button_schema(
            ShellyBluButtonToughReadButton,
            icon="mdi:information-outline",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_DEVICE_INFO_BUTTON): button.button_schema(
            ShellyBluButtonToughReadButton,
            icon="mdi:information-outline",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_ON_PRESS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonToughPressTrigger)}
        ),
        cv.Optional(CONF_ON_DOUBLE_PRESS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonToughDoublePressTrigger)}
        ),
        cv.Optional(CONF_ON_TRIPLE_PRESS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonToughTriplePressTrigger)}
        ),
        cv.Optional(CONF_ON_LONG_PRESS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonToughLongPressTrigger)}
        ),
        cv.Optional(CONF_ON_HOLD): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonToughHoldTrigger)}
        ),
    }
).extend(cv.COMPONENT_SCHEMA)
CONFIG_SCHEMA = CONFIG_SCHEMA.extend(shared.PAIRING_TRIGGER_SCHEMA)
# read_button/device_info_button and multiclick_speed/multiclick_speed_sensor are aliases of each other; to_code
# took one and silently dropped the other when both were set.
CONFIG_SCHEMA = cv.All(
    CONFIG_SCHEMA,
    cv.has_at_most_one_key(CONF_READ_BUTTON, CONF_DEVICE_INFO_BUTTON),
    cv.has_at_most_one_key(CONF_MULTICLICK_SPEED, CONF_MULTICLICK_SPEED_SENSOR),
    shared.validate_distinct_passkeys,
)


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
    cg.add(var.set_dynamic_key_rotation(config[CONF_DYNAMIC_KEY_ROTATION]))

    await shared.register_optional_button(config, CONF_MULTICLICK_BUTTON, var)
    await shared.register_optional_multiclick_select(config, CONF_MULTICLICK_SELECT, var)
    await shared.register_optional_switch(
        config, CONF_BUZZER_SWITCH, var, var.set_buzzer_switch_entity
    )
    await shared.register_optional_switch(
        config, CONF_BEACON_SWITCH, var, var.set_beacon_switch_entity
    )
    await shared.register_optional_button(config, CONF_LOCATE_BUTTON, var)
    await shared.register_optional_button(config, CONF_TIME_SYNC_BUTTON, var)

    if CONF_TIME_ID in config:
        time_comp = await cg.get_variable(config[CONF_TIME_ID])
        cg.add(var.set_time_component(time_comp))

    await shared.register_optional_button(config, CONF_PROVISIONING_BUTTON, var)
    await shared.register_optional_button(config, shared.CONF_BINDKEY_LOG_BUTTON, var)

    if CONF_BATTERY in config:
        bat = await sensor.new_sensor(config[CONF_BATTERY])
        cg.add(var.set_battery_sensor(bat))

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
    await shared.register_optional_text_sensor(
        config, CONF_MODEL_NUMBER, var.set_model_number_sensor
    )
    await shared.register_optional_text_sensor(
        config, CONF_BOOTLOADER_MAC, var.set_bootloader_mac_sensor
    )

    if CONF_MULTICLICK_SPEED in config:
        s = await text_sensor.new_text_sensor(config[CONF_MULTICLICK_SPEED])
        cg.add(var.set_multiclick_speed_sensor(s))
    elif CONF_MULTICLICK_SPEED_SENSOR in config:
        s = await text_sensor.new_text_sensor(config[CONF_MULTICLICK_SPEED_SENSOR])
        cg.add(var.set_multiclick_speed_sensor(s))

    await shared.register_optional_text_sensor(
        config, CONF_MAX_CLICKS, var.set_max_clicks_sensor
    )
    await shared.register_optional_text_sensor(
        config, CONF_STATUS, var.set_status_sensor
    )

    await shared.register_optional_button(config, CONF_FACTORY_RESET_BUTTON, var)
    await shared.register_optional_button(config, CONF_BTHOME_SAMPLE_BUTTON, var)
    await shared.register_optional_button(config, CONF_BUZZER_LEVEL_BUTTON, var)

    read_cfg_key = CONF_READ_BUTTON if CONF_READ_BUTTON in config else CONF_DEVICE_INFO_BUTTON
    await shared.register_optional_button(config, read_cfg_key, var)

    for conf_key, trigger_class in [
        (CONF_ON_PRESS, ShellyBluButtonToughPressTrigger),
        (CONF_ON_DOUBLE_PRESS, ShellyBluButtonToughDoublePressTrigger),
        (CONF_ON_TRIPLE_PRESS, ShellyBluButtonToughTriplePressTrigger),
        (CONF_ON_LONG_PRESS, ShellyBluButtonToughLongPressTrigger),
        (CONF_ON_HOLD, ShellyBluButtonToughHoldTrigger),
    ]:
        for conf in config.get(conf_key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
            await automation.build_automation(trigger, [], conf)
