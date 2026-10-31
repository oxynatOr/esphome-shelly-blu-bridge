import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import sensor, button, switch, text_sensor
from esphome.components.shelly_blu_bridge import shared
from esphome.components.shelly_blu_bridge import get_global_passkey
from esphome.components.shelly_blu_bridge.shared import (
    validate_encryption_key,
    ShellyBluButtonProvisioningButton,
    ShellyBluButtonDeviceInfoButton,
    ShellyBluButtonLocateButton,
    ShellyBluButtonBeaconSwitch,
    ShellyBluButtonFactoryResetButton,
    ShellyBluButtonBTHomeSampleButton,
)
from esphome.const import CONF_ID, CONF_NAME, CONF_TRIGGER_ID, ICON_BLUETOOTH

CODEOWNERS = ["@oxynatOr"]
DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["sensor", "button", "switch", "text_sensor"]
MULTI_CONF = True

shelly_blu_ns = cg.esphome_ns.namespace("shelly_blu_bridge")
shelly_blu_remote_control_zb_ns = cg.esphome_ns.namespace("shelly_blu_remote_control_zb")

ShellyBluBridge = shelly_blu_ns.class_("ShellyBluBridge", cg.Component)

ShellyBluRemoteControlZb = shelly_blu_remote_control_zb_ns.class_(
    "ShellyBluRemoteControlZb", cg.Component
)
ShellyBluRemoteControlZbEventTrigger = shelly_blu_remote_control_zb_ns.class_(
    "ShellyBluRemoteControlZbEventTrigger", automation.Trigger.template()
)
ShellyBluRemoteControlZbWheelTrigger = shelly_blu_remote_control_zb_ns.class_(
    "ShellyBluRemoteControlZbWheelTrigger", automation.Trigger.template(cg.int_)
)


# Used when neither this device nor the bridge sets a passkey. It has to differ
# from the PIN the device already uses, or the write is a silent no-op.
DEFAULT_PASSKEY = 123456

# The PIN this model expects for bonding while it is still unencrypted. Taken from
# shared.py so the schema default and the collision check cannot drift apart.
DEFAULT_BLE_PASSKEY = shared.FACTORY_BLE_PASSKEY["SBRC-005B"]

CONF_PROVISIONING_STATUS = "provisioning_status"
CONF_BRIDGE_ID = "bridge_id"
CONF_MAC_ADDRESS = "mac_address"
CONF_ENCRYPTION_KEY = "encryption_key"
CONF_PASSKEY = "passkey"
CONF_BLE_PASSKEY = "ble_passkey"
CONF_BATTERY = "battery"
CONF_ACTIVE_CHANNEL = "active_channel"
CONF_ROTATION_X = "rotation_x"
CONF_ROTATION_Y = "rotation_y"
CONF_ROTATION_Z = "rotation_z"
CONF_PROVISIONING_BUTTON = "provisioning_button"
CONF_READ_BUTTON = "read_button"
CONF_LOCATE_BUTTON = "locate_button"
CONF_BEACON_SWITCH = "beacon_switch"
CONF_FACTORY_RESET_BUTTON = "factory_reset_button"
CONF_BTHOME_SAMPLE_BUTTON = "bthome_sample_button"
CONF_BTHOME_SAMPLE = "bthome_sample"
CONF_ON_WHEEL = "on_wheel"


# This device emits only press (0x01) and hold (0x80) per button (verified from capture).
EVENT_CODE_BY_NAME = {
    "press": 0x01,
    "hold": 0x80,
}

ROTATION_KEYS = [CONF_ROTATION_X, CONF_ROTATION_Y, CONF_ROTATION_Z]

BUTTON_EVENT_KEYS = {}
for button_idx in range(1, 3):
    for event_name, event_code in EVENT_CODE_BY_NAME.items():
        BUTTON_EVENT_KEYS[f"on_button_{button_idx}_{event_name}"] = (button_idx - 1, event_code)


def _rotation_sensor_schema():
    return sensor.sensor_schema(
        unit_of_measurement="°",
        accuracy_decimals=1,
        state_class="measurement",
        entity_category="diagnostic",
        icon="mdi:rotate-3d-variant",
    )


schema = {
    cv.GenerateID(): cv.declare_id(ShellyBluRemoteControlZb),
    cv.Optional(CONF_NAME): cv.string,
    cv.Required(CONF_BRIDGE_ID): cv.use_id(ShellyBluBridge),
    cv.Required(CONF_MAC_ADDRESS): cv.mac_address,
    cv.Optional(CONF_ENCRYPTION_KEY): validate_encryption_key,
    cv.Optional(CONF_PASSKEY): cv.int_range(min=0, max=999999),
    cv.Optional(CONF_BLE_PASSKEY): cv.int_range(min=0, max=999999),
    cv.Optional(CONF_PROVISIONING_BUTTON): button.button_schema(
        ShellyBluButtonProvisioningButton,
        icon=ICON_BLUETOOTH,
    ).extend(cv.COMPONENT_SCHEMA),
    cv.Optional(CONF_READ_BUTTON): button.button_schema(
        ShellyBluButtonDeviceInfoButton,
        icon="mdi:information-outline",
    ).extend(cv.COMPONENT_SCHEMA),
    cv.Optional(CONF_LOCATE_BUTTON): button.button_schema(
        ShellyBluButtonLocateButton,
        icon="mdi:map-marker-question",
    ).extend(cv.COMPONENT_SCHEMA),
    cv.Optional(CONF_BEACON_SWITCH): switch.switch_schema(
        ShellyBluButtonBeaconSwitch,
        icon="mdi:broadcast",
    ).extend(cv.COMPONENT_SCHEMA),
    cv.Optional(CONF_FACTORY_RESET_BUTTON): button.button_schema(
        ShellyBluButtonFactoryResetButton,
        icon="mdi:restore-alert",
    ).extend(cv.COMPONENT_SCHEMA),
    cv.Optional(CONF_BTHOME_SAMPLE_BUTTON): button.button_schema(
        ShellyBluButtonBTHomeSampleButton,
        icon="mdi:database-search",
    ).extend(cv.COMPONENT_SCHEMA),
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
    cv.Optional(CONF_BATTERY): sensor.sensor_schema(
        unit_of_measurement="%",
        accuracy_decimals=0,
        device_class="battery",
        state_class="measurement",
        entity_category="diagnostic",
    ),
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

for key in BUTTON_EVENT_KEYS:
    schema[cv.Optional(key)] = automation.validate_automation(
        {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShellyBluRemoteControlZbEventTrigger)}
    )

CONFIG_SCHEMA = cv.Schema(schema).extend(cv.COMPONENT_SCHEMA)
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
    await shared.register_optional_button(config, CONF_READ_BUTTON, var)
    await shared.register_optional_button(config, CONF_LOCATE_BUTTON, var)
    await shared.register_optional_button(config, CONF_FACTORY_RESET_BUTTON, var)
    await shared.register_optional_button(config, CONF_BTHOME_SAMPLE_BUTTON, var)
    await shared.register_optional_switch(
        config, CONF_BEACON_SWITCH, var, var.set_beacon_switch_entity
    )
    await shared.register_optional_text_sensor(
        config, CONF_PROVISIONING_STATUS, var.set_provisioning_status_sensor
    )
    await shared.register_pairing_triggers(config, var)
    await shared.register_optional_text_sensor(
        config, CONF_BTHOME_SAMPLE, var.set_bthome_sample_sensor
    )

    if CONF_BATTERY in config:
        bat = await sensor.new_sensor(config[CONF_BATTERY])
        cg.add(var.set_battery_sensor(bat))

    if CONF_ACTIVE_CHANNEL in config:
        chan = await sensor.new_sensor(config[CONF_ACTIVE_CHANNEL])
        cg.add(var.set_active_channel_sensor(chan))

    for axis, key in enumerate(ROTATION_KEYS):
        if key in config:
            rot = await sensor.new_sensor(config[key])
            cg.add(var.set_rotation_sensor(axis, rot))

    for conf in config.get(CONF_ON_WHEEL, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [(cg.int_, "steps")], conf)

    for key, (button_index, event_code) in BUTTON_EVENT_KEYS.items():
        for conf in config.get(key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var, button_index, event_code)
            await automation.build_automation(trigger, [], conf)
