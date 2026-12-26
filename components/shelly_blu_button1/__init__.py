import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import sensor, button, switch, text_sensor, select
from esphome.components.shelly_blu_bridge import shared
from esphome.components.shelly_blu_bridge import common
from esphome.components.shelly_blu_bridge.shared import (
    validate_encryption_key,
    ShellyBluButtonProvisioningButton,
    ShellyBluButtonMulticlickButton,
    ShellyBluButtonMulticlickSelect,
    ShellyBluButtonBuzzerSwitch,
    ShellyBluButtonBeaconSwitch,
    ShellyBluButtonLocateButton,
    ShellyBluButtonTimeSyncButton,
    ShellyBluButtonDeviceInfoButton,
)
from esphome.const import CONF_ID, CONF_TRIGGER_ID, ICON_BLUETOOTH, ENTITY_CATEGORY_DIAGNOSTIC

# ---------------------------------------------------------------------------
# Shelly BLU Button1 (SBBT-002C) — ESPHome component
#
# Pairing: NO pairing required. The button broadcasts BTHome advertisements.
# Unencrypted (default): only mac_address needed.
# Encrypted: additionally provide encryption_key (from Shelly app, encryptionKey field).
#
# YAML example (unencrypted):
#
#   shelly_blu_button1:
#     - id: my_button
#       bridge_id: ble_bridge
#       mac_address: "AA:BB:CC:00:00:05"
#       battery:
#         name: "Button Battery"
#       on_press:
#         then:
#           - switch.toggle: my_switch
#
# YAML example (encrypted):
#
#   shelly_blu_button1:
#     - id: my_button
#       bridge_id: ble_bridge
#       mac_address: "AA:BB:CC:00:00:05"
#       encryption_key: "0123456789ABCDEF0123456789ABCDEF"
#       battery:
#         name: "Button Battery"
# ---------------------------------------------------------------------------

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["sensor", "button", "switch", "text_sensor", "select"]
MULTI_CONF = True

# ---------------------------------------------------------------------------
# C++ class references — all classes now live in shelly_blu_bridge (bridge component)
# ---------------------------------------------------------------------------
shelly_blu_ns = cg.esphome_ns.namespace("shelly_blu_bridge")

ShellyBluBridge                    = shelly_blu_ns.class_("ShellyBluBridge", cg.Component)
ShellyBluButton                    = shelly_blu_ns.class_("ShellyBluButton", cg.Component)

ShellyBluButtonPressTrigger        = shelly_blu_ns.class_("ShellyBluButtonPressTrigger",       automation.Trigger.template())
ShellyBluButtonDoublePressTrigger  = shelly_blu_ns.class_("ShellyBluButtonDoublePressTrigger", automation.Trigger.template())
ShellyBluButtonTriplePressTrigger  = shelly_blu_ns.class_("ShellyBluButtonTriplePressTrigger", automation.Trigger.template())
ShellyBluButtonLongPressTrigger    = shelly_blu_ns.class_("ShellyBluButtonLongPressTrigger",   automation.Trigger.template())
ShellyBluButtonHoldTrigger         = shelly_blu_ns.class_("ShellyBluButtonHoldTrigger",        automation.Trigger.template())



# ---------------------------------------------------------------------------
# Config keys
# ---------------------------------------------------------------------------
CONF_BRIDGE_ID              = "bridge_id"
CONF_MAC_ADDRESS          = "mac_address"
CONF_ENCRYPTION_KEY       = "encryption_key"
CONF_PASSKEY              = "passkey"
CONF_MULTICLICK_BUTTON   = "multiclick_button"
CONF_MULTICLICK_SELECT   = "multiclick_select"
CONF_MAX_CLICKS_SELECT   = "max_clicks_select"
CONF_PROVISIONING_BUTTON  = "provisioning_button"
CONF_BUZZER_SWITCH       = "buzzer_switch"
CONF_BEACON_SWITCH       = "beacon_switch"
CONF_LOCATE_BUTTON       = "locate_button"
CONF_TIME_SYNC_BUTTON    = "time_sync_button"
CONF_DEVICE_INFO_BUTTON  = "device_info_button"
CONF_FACTORY_RESET_BUTTON = "factory_reset_button"
CONF_BTHOME_SAMPLE_BUTTON = "bthome_sample_button"
CONF_BTHOME_SAMPLE       = "bthome_sample"
CONF_TIME_ID             = "time_id"
CONF_BATTERY             = "battery"
CONF_FIRMWARE_VERSION    = "firmware_version"
CONF_MODEL_NUMBER        = "model_number"
CONF_BOOTLOADER_MAC      = "bootloader_mac"
CONF_MULTICLICK_SPEED    = "multiclick_speed"
CONF_MAX_CLICKS          = "max_clicks"
CONF_STATUS              = "status"
CONF_ON_PRESS           = "on_press"
CONF_PROVISIONING_STATUS = "provisioning_status"
CONF_ON_DOUBLE_PRESS = "on_double_press"
CONF_ON_TRIPLE_PRESS = "on_triple_press"
CONF_ON_LONG_PRESS   = "on_long_press"
CONF_ON_HOLD         = "on_hold"

# ---------------------------------------------------------------------------
# Config schema
# ---------------------------------------------------------------------------
def validate_legacy_options(config):
    if CONF_MAX_CLICKS_SELECT in config:
        raise cv.Invalid(
            "max_clicks_select is no longer supported: max_clicks is "
            "reserved/undocumented on current firmware and intentionally disabled"
        )
    return config


CONFIG_SCHEMA = cv.All(
    common.migrate_legacy_options(),
    validate_legacy_options,
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ShellyBluButton),

        cv.Required(CONF_BRIDGE_ID): cv.use_id(ShellyBluBridge),

        # MAC address of the button, e.g. "AA:BB:CC:00:00:05"
        cv.Required(CONF_MAC_ADDRESS): cv.mac_address,

        # Optional 16-byte AES-128 key for encrypted BTHome advertisements.
        # Copy from the Shelly app provisioning data (encryptionKey field).
        # Alternative: use provisioning_button to read the key automatically.
        # Example: "0123456789ABCDEF0123456789ABCDEF"
        cv.Optional(CONF_ENCRYPTION_KEY): validate_encryption_key,

        # 6-digit passkey (0–999999) written to the device during provisioning.
        # Writing this activates BTHome encryption and causes the device to generate
        # a new AES key, which is then read back automatically.
        cv.Optional(CONF_PASSKEY): cv.int_range(min=0, max=999999),

        # The PIN the device uses for bonding right now. Only needed when it is not the factory PIN and the
        # bridge does not remember it (a device reset by hand, a passkey set through the Shelly app).
        cv.Optional(common.CONF_BLE_PASSKEY): cv.int_range(min=0, max=999999),

        # HA button that triggers the one-time provisioning sequence.
        # Press it while the BLU Button is in pairing mode (hold physical button >10 s).
        cv.Optional(CONF_PROVISIONING_BUTTON): button.button_schema(
            ShellyBluButtonProvisioningButton,
            icon=ICON_BLUETOOTH,
        ).extend(cv.COMPONENT_SCHEMA),
        # Writes the stored bindkey to the log on request, without connecting to the device.
        cv.Optional(shared.CONF_BINDKEY_LOG_BUTTON): shared.bindkey_log_button_schema(),

        # HA button that cycles multiclick speed (0→1→2→3→4→5→0...)
        cv.Optional(CONF_MULTICLICK_BUTTON): button.button_schema(
            ShellyBluButtonMulticlickButton,
            icon="mdi:gesture-tap-button",
        ).extend(cv.COMPONENT_SCHEMA),

        # Preferred UI: direct multiclick speed select
        cv.Optional(CONF_MULTICLICK_SELECT): select.select_schema(
            ShellyBluButtonMulticlickSelect,
            icon="mdi:tune-variant",
        ).extend(cv.COMPONENT_SCHEMA),

        # HA switch to enable/disable buzzer (beep on press)
        cv.Optional(CONF_BUZZER_SWITCH): switch.switch_schema(
            ShellyBluButtonBuzzerSwitch,
            icon="mdi:volume-high",
        ).extend(cv.COMPONENT_SCHEMA),

        # HA switch to enable/disable beacon mode (required for locate)
        cv.Optional(CONF_BEACON_SWITCH): switch.switch_schema(
            ShellyBluButtonBeaconSwitch,
            icon="mdi:broadcast",
        ).extend(cv.COMPONENT_SCHEMA),

        # HA button to trigger locate (button beeps + LED blinks for ~30s)
        cv.Optional(CONF_LOCATE_BUTTON): button.button_schema(
            ShellyBluButtonLocateButton,
            icon="mdi:map-marker-question",
        ).extend(cv.COMPONENT_SCHEMA),

        # HA button to synchronize button's internal clock with ESP32 time
        cv.Optional(CONF_TIME_SYNC_BUTTON): button.button_schema(
            ShellyBluButtonTimeSyncButton,
            icon="mdi:clock-sync",
        ).extend(cv.COMPONENT_SCHEMA),

        # HA button to read device info (firmware version) from Device Info Service
        cv.Optional(CONF_DEVICE_INFO_BUTTON): button.button_schema(
            ShellyBluButtonDeviceInfoButton,
            icon="mdi:information-outline",
        ).extend(cv.COMPONENT_SCHEMA),

        # HA button to factory-reset the device (DESTRUCTIVE: it has to be paired again)
        cv.Optional(CONF_FACTORY_RESET_BUTTON): button.button_schema(
            shared.ShellyBluButtonFactoryResetButton,
            icon="mdi:restore-alert",
        ).extend(cv.COMPONENT_SCHEMA),

        # HA button to read the latest raw BTHome payload into the bthome_sample text sensor
        cv.Optional(CONF_BTHOME_SAMPLE_BUTTON): button.button_schema(
            shared.ShellyBluButtonBTHomeSampleButton,
            icon="mdi:database-search",
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_BTHOME_SAMPLE): common.bthome_sample_schema(),

        # Optional time component for time synchronization
        cv.Optional(CONF_TIME_ID): cv.use_id(cg.PollingComponent),

        # Optional battery level sensor
        cv.Optional(CONF_BATTERY): sensor.sensor_schema(
            unit_of_measurement="%",
            accuracy_decimals=0,
            device_class="battery",
            state_class="measurement",
            entity_category="diagnostic",
        ),

        # Optional firmware version text sensor (read once on first connection)
        # Follows the provisioning/config flow so it can be watched in Home
        # Assistant instead of in the log. Distinct from the status sensor,
        # which carries the device's own BLE status byte.
        cv.Optional(CONF_PROVISIONING_STATUS): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            icon="mdi:progress-wrench",
        ),

        cv.Optional(CONF_FIRMWARE_VERSION): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            icon="mdi:chip",
        ),

        # Optional model number text sensor (extracted from JWT)
        cv.Optional(CONF_MODEL_NUMBER): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            icon="mdi:label-outline",
        ),

        # Optional bootloader MAC text sensor (for OTA updates)
        cv.Optional(CONF_BOOTLOADER_MAC): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            icon="mdi:network-outline",
        ),

        # Optional multiclick speed text sensor (shows current speed: "55ms", "90ms", etc.)
        cv.Optional(CONF_MULTICLICK_SPEED): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            icon="mdi:timer-outline",
        ),

        # Optional max clicks text sensor (shows max detectable clicks: "3" or "5")
        cv.Optional(CONF_MAX_CLICKS): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            icon="mdi:gesture-tap",
        ),

        # Optional status text sensor (shows device status byte)
        cv.Optional(CONF_STATUS): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            icon="mdi:information-outline",
        ),

        # Per-event automations (all optional, multiple allowed each)
        cv.Optional(CONF_ON_PRESS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonPressTrigger)}
        ),
        cv.Optional(CONF_ON_DOUBLE_PRESS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonDoublePressTrigger)}
        ),
        cv.Optional(CONF_ON_TRIPLE_PRESS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonTriplePressTrigger)}
        ),
        cv.Optional(CONF_ON_LONG_PRESS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonLongPressTrigger)}
        ),
        cv.Optional(CONF_ON_HOLD): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluButtonHoldTrigger)}
        ),
        }
    ).extend(cv.COMPONENT_SCHEMA).extend(shared.PAIRING_TRIGGER_SCHEMA)
)
CONFIG_SCHEMA = cv.All(
    CONFIG_SCHEMA, common.warn_deprecated_multiclick_button, shared.validate_distinct_passkeys
)

FINAL_VALIDATE_SCHEMA = common.final_validate_passkeys

# ---------------------------------------------------------------------------
# Code generation
# ---------------------------------------------------------------------------
async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    await common.configure_device(config, var, shared.FACTORY_BLE_PASSKEY["SBBT-002C"])

    # Optional UI entities (shared wiring helpers)
    await shared.register_optional_button(config, CONF_PROVISIONING_BUTTON, var)
    await shared.register_optional_button(config, shared.CONF_BINDKEY_LOG_BUTTON, var)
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
    await shared.register_optional_button(config, CONF_DEVICE_INFO_BUTTON, var)
    await shared.register_optional_button(config, CONF_FACTORY_RESET_BUTTON, var)
    await shared.register_optional_button(config, CONF_BTHOME_SAMPLE_BUTTON, var)
    await shared.register_optional_text_sensor(
        config, CONF_BTHOME_SAMPLE, var.set_bthome_sample_sensor
    )

    # Optional time component for time sync
    if CONF_TIME_ID in config:
        time_comp = await cg.get_variable(config[CONF_TIME_ID])
        cg.add(var.set_time_component(time_comp))

    # Optional battery sensor
    if CONF_BATTERY in config:
        bat = await sensor.new_sensor(config[CONF_BATTERY])
        cg.add(var.set_battery_sensor(bat))

    # Optional diagnostic text sensors
    await shared.register_optional_text_sensor(
        config, CONF_PROVISIONING_STATUS, var.set_provisioning_status_sensor
    )
    await shared.register_pairing_triggers(config, var)
    await shared.register_optional_text_sensor(
        config, CONF_FIRMWARE_VERSION, var.set_firmware_version_sensor
    )
    await shared.register_optional_text_sensor(
        config, CONF_MODEL_NUMBER, var.set_model_number_sensor
    )
    await shared.register_optional_text_sensor(
        config, CONF_BOOTLOADER_MAC, var.set_bootloader_mac_sensor
    )
    await shared.register_optional_text_sensor(
        config, CONF_MULTICLICK_SPEED, var.set_multiclick_speed_sensor
    )
    await shared.register_optional_text_sensor(
        config, CONF_MAX_CLICKS, var.set_max_clicks_sensor
    )
    await shared.register_optional_text_sensor(
        config, CONF_STATUS, var.set_status_sensor
    )

    # Automation triggers — each trigger class subscribes itself in its constructor
    for conf_key, trigger_class in [
        (CONF_ON_PRESS,        ShellyBluButtonPressTrigger),
        (CONF_ON_DOUBLE_PRESS, ShellyBluButtonDoublePressTrigger),
        (CONF_ON_TRIPLE_PRESS, ShellyBluButtonTriplePressTrigger),
        (CONF_ON_LONG_PRESS,   ShellyBluButtonLongPressTrigger),
        (CONF_ON_HOLD,         ShellyBluButtonHoldTrigger),
    ]:
        for conf in config.get(conf_key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
            await automation.build_automation(trigger, [], conf)
