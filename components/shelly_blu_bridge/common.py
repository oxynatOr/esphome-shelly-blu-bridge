"""Schema and code generation shared by every Shelly BLU device component.

The device components (door_window, ht, rc_button_4, ...) used to repeat the same option names,
entity schemas and the first thirty lines of to_code. They now build on these pieces and keep
only what is specific to the model: its sensors, defaults and events.

Order matters in to_code: ESPHome emits the C++ in the order the calls are made, so the helpers
register things in the order the device components always did. A change of order shows up as a
diff of the generated main.cpp (docker/check.sh gen / compare).
"""

import logging

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome import automation
from esphome.components import button, sensor, switch, text_sensor
from esphome.const import CONF_ID, CONF_TRIGGER_ID, ICON_BLUETOOTH

from . import DOMAIN, get_global_passkey, shared

# --- Option names ------------------------------------------------------------------------
CONF_BRIDGE_ID = "bridge_id"
CONF_MAC_ADDRESS = "mac_address"
CONF_ENCRYPTION_KEY = "encryption_key"
CONF_PASSKEY = shared.CONF_PASSKEY
CONF_BLE_PASSKEY = shared.CONF_BLE_PASSKEY
CONF_BATTERY = "battery"
CONF_FIRMWARE_VERSION = "firmware_version"
CONF_MIC_FAILURES = "mic_failures"
CONF_COUNTER = "counter"
CONF_PROVISIONING_STATUS = "provisioning_status"
CONF_PROVISIONING_BUTTON = "provisioning_button"
CONF_DEVICE_INFO_BUTTON = "device_info_button"
CONF_LOCATE_BUTTON = "locate_button"
CONF_BEACON_SWITCH = "beacon_switch"
CONF_FACTORY_RESET_BUTTON = "factory_reset_button"
CONF_BTHOME_SAMPLE_BUTTON = "bthome_sample_button"
CONF_BTHOME_SAMPLE = "bthome_sample"
CONF_BINDKEY_LOG_BUTTON = shared.CONF_BINDKEY_LOG_BUTTON

# The NEW BTHome passkey provisioning writes when neither the device nor the bridge sets one. It has
# to differ from the PIN the device already uses: writing the value it has is accepted (status=0) but
# changes nothing, so the device never switches to encrypted advertising and the key stays zero.
# shared.validate_distinct_passkeys checks it against every model's factory PIN.
DEFAULT_PASSKEY = 123456

shelly_blu_ns = shared.shelly_blu_ns
ShellyBluBridge = shelly_blu_ns.class_("ShellyBluBridge", cg.Component)

_LOGGER = logging.getLogger(__name__)

# Options of earlier versions, and what they are called now. Every device component migrates these before it
# validates, so an old YAML keeps working and says what to change. Remove this table (and the validator below)
# once the deprecation window has passed.
LEGACY_RENAMES = {
    "read_button": CONF_DEVICE_INFO_BUTTON,
    "multiclick_speed_sensor": "multiclick_speed",
}
# Accepted by the schemas of earlier versions and never used by anything.
LEGACY_DEAD_OPTIONS = ("name",)


def migrate_legacy_options(renames=None):
    """Validator, run before the schema: renames old option names to the current ones (a warning says which)
    and drops options that never did anything. `renames` adds the ones only one model had."""
    table = {**LEGACY_RENAMES, **(renames or {})}

    def validator(config):
        for old, new in table.items():
            if old not in config:
                continue
            if new in config:
                raise cv.Invalid(f"'{old}' was renamed to '{new}': set only '{new}'")
            _LOGGER.warning("'%s' is deprecated and will be removed: use '%s' instead", old, new)
            config[new] = config.pop(old)
        for dead in LEGACY_DEAD_OPTIONS:
            if dead in config:
                _LOGGER.warning("'%s' has no effect and will be removed from the schema: delete it", dead)
                config.pop(dead)
        return config

    return validator


def warn_deprecated_multiclick_button(config):
    """The cycle button steps through the speeds one press at a time; the select picks one directly."""
    if "multiclick_button" in config:
        _LOGGER.warning(
            "'multiclick_button' (cycles the speed) is deprecated: use 'multiclick_select' to pick the speed directly"
        )
    return config


# --- Schema pieces -----------------------------------------------------------------------
def device_schema(device_cls):
    """The options every device has: id, name, bridge, MAC, key and the two passkeys."""
    return {
        cv.GenerateID(): cv.declare_id(device_cls),
        cv.Required(CONF_BRIDGE_ID): cv.use_id(ShellyBluBridge),
        cv.Required(CONF_MAC_ADDRESS): cv.mac_address,
        cv.Optional(CONF_ENCRYPTION_KEY): shared.validate_encryption_key,
        cv.Optional(CONF_PASSKEY): cv.int_range(min=0, max=999999),
        cv.Optional(CONF_BLE_PASSKEY): cv.int_range(min=0, max=999999),
    }


def battery_schema():
    return sensor.sensor_schema(
        unit_of_measurement="%",
        accuracy_decimals=0,
        device_class="battery",
        state_class="measurement",
        entity_category="diagnostic",
    )


def provisioning_status_schema():
    # Follows the provisioning/config flow so it can be watched in Home Assistant instead of in the
    # log. Distinct from the status sensor, which carries the device's own BLE status byte.
    return text_sensor.text_sensor_schema(
        entity_category="diagnostic",
        icon="mdi:progress-wrench",
    )


def bthome_sample_schema():
    return text_sensor.text_sensor_schema(entity_category="diagnostic")


def firmware_version_schema():
    return text_sensor.text_sensor_schema(entity_category="diagnostic", icon="mdi:chip")


def mic_failures_schema():
    # Counts advertisements whose MIC did not verify: wrong encryption_key, or a foreign device
    # advertising on the same MAC.
    return sensor.sensor_schema(
        accuracy_decimals=0,
        state_class="total_increasing",
        entity_category="diagnostic",
        icon="mdi:shield-alert",
    )


def counter_schema():
    # Encryption counter, only present on encrypted advertisements. Not monotonic: it restarts at 0
    # on every reboot or battery change, which makes it a reboot indicator. ESPHome sensors are
    # float, so wall-clock values (~1.79e9) lose their last digits.
    return sensor.sensor_schema(
        accuracy_decimals=0,
        entity_category="diagnostic",
        icon="mdi:counter",
    )


def _button(cls, icon):
    return button.button_schema(cls, icon=icon).extend(cv.COMPONENT_SCHEMA)


def standard_entities_schema(*, device_info_button=True, locate=False, beacon=True, bindkey_log=True):
    """Provisioning, bindkey log, read, locate, beacon, factory reset, sample: the entities the
    models share. Pass device_info_button=False when the model brings its own device info button."""
    s = {
        cv.Optional(CONF_PROVISIONING_BUTTON): _button(
            shared.ShellyBluButtonProvisioningButton, ICON_BLUETOOTH
        ),
    }
    if bindkey_log:
        # Writes the stored bindkey to the log on request, without connecting to the device.
        s[cv.Optional(CONF_BINDKEY_LOG_BUTTON)] = shared.bindkey_log_button_schema()
    if device_info_button:
        s[cv.Optional(CONF_DEVICE_INFO_BUTTON)] = _button(
            shared.ShellyBluButtonDeviceInfoButton, "mdi:information-outline"
        )
    if locate:
        s[cv.Optional(CONF_LOCATE_BUTTON)] = _button(
            shared.ShellyBluButtonLocateButton, "mdi:map-marker-question"
        )
    if beacon:
        s[cv.Optional(CONF_BEACON_SWITCH)] = switch.switch_schema(
            shared.ShellyBluButtonBeaconSwitch, icon="mdi:broadcast"
        ).extend(cv.COMPONENT_SCHEMA)
    s[cv.Optional(CONF_FACTORY_RESET_BUTTON)] = _button(
        shared.ShellyBluButtonFactoryResetButton, "mdi:restore-alert"
    )
    s[cv.Optional(CONF_BTHOME_SAMPLE_BUTTON)] = _button(
        shared.ShellyBluButtonBTHomeSampleButton, "mdi:database-search"
    )
    s[cv.Optional(CONF_PROVISIONING_STATUS)] = provisioning_status_schema()
    s[cv.Optional(CONF_BTHOME_SAMPLE)] = bthome_sample_schema()
    return s


def finish_schema(schema, renames=None):
    """Turn the option dict into the component's CONFIG_SCHEMA. `renames`: old option names only this model
    had (see LEGACY_RENAMES)."""
    return cv.All(
        migrate_legacy_options(renames),
        cv.Schema(schema)
        .extend(cv.COMPONENT_SCHEMA)
        .extend(shared.PAIRING_TRIGGER_SCHEMA),
        shared.validate_distinct_passkeys,
    )


def _bridge_passkey():
    """The bridge-wide passkey as written in the YAML, or None. For final validation, which runs before any to_code."""
    bridge = fv.full_config.get().get(DOMAIN) or {}
    return bridge.get(CONF_PASSKEY)


def final_validate_passkeys(config):
    """Every model's FINAL_VALIDATE_SCHEMA: compares ble_passkey with the passkey the device inherits.

    shared.validate_distinct_passkeys sees one block only, so it catches a passkey written next to ble_passkey but
    not one that comes from the bridge or from DEFAULT_PASSKEY."""
    if CONF_PASSKEY in config or CONF_BLE_PASSKEY not in config:
        return config
    inherited = _bridge_passkey()
    source = f"the '{CONF_PASSKEY}' of {DOMAIN}"
    if inherited is None:
        inherited, source = DEFAULT_PASSKEY, "the default"
    if config[CONF_BLE_PASSKEY] == inherited:
        raise cv.Invalid(
            f"'{CONF_BLE_PASSKEY}' is the PIN the device uses right now, and the new passkey this device would get "
            f"({source}) is the same. Provisioning would change nothing. Add a different six-digit '{CONF_PASSKEY}' "
            f"to this device.",
            path=[CONF_BLE_PASSKEY],
        )
    return config


# --- Events ------------------------------------------------------------------------------
def event_keys_per_button(event_codes, buttons):
    """{'on_button_<n>_<event>': (button_index, code)} for n = 1..buttons."""
    keys = {}
    for button_idx in range(1, buttons + 1):
        for name, code in event_codes.items():
            keys[f"on_button_{button_idx}_{name}"] = (button_idx - 1, code)
    return keys


def add_event_schema(schema, keys, trigger_cls):
    """Add one automation option per key, all backed by the same trigger class."""
    for key in keys:
        schema[cv.Optional(key)] = automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(trigger_cls)}
        )


async def register_event_triggers(config, var, keys):
    """keys maps an option name to the arguments the trigger takes after the device."""
    for key, args in keys.items():
        if not isinstance(args, tuple):
            args = (args,)
        for conf in config.get(key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var, *args)
            await automation.build_automation(trigger, [], conf)


# --- Code generation ---------------------------------------------------------------------
async def configure_device(config, var, default_ble_passkey=None):
    """Hand the device to the bridge and set MAC, key and both passkeys.

    The caller creates the variable and calls cg.register_component itself: ESPHome names the
    component after the module that registers it, and that name shows up in its warnings (a slow
    loop() is blamed on it), so it has to be the device's module and not this one.
    """
    bridge = await cg.get_variable(config[CONF_BRIDGE_ID])
    cg.add(bridge.register_device(var))

    mac = config[CONF_MAC_ADDRESS]
    cg.add(
        var.set_mac_address(
            mac.parts[0], mac.parts[1], mac.parts[2],
            mac.parts[3], mac.parts[4], mac.parts[5],
        )
    )

    if CONF_ENCRYPTION_KEY in config:
        cg.add(var.set_encryption_key(config[CONF_ENCRYPTION_KEY]))

    # Explicit setting wins, then the bridge-wide passkey, then the default. Resolved here rather than
    # as a schema default because the bridge-wide value only exists once the bridge's to_code has run,
    # which the get_variable() above guarantees.
    passkey = config.get(CONF_PASSKEY, DEFAULT_PASSKEY if get_global_passkey() is None else get_global_passkey())
    cg.add(var.set_passkey(passkey))
    # Explicit beats remembered beats factory default. The flag exists because at runtime an
    # explicitly written ble_passkey and an applied schema default look identical, and only the former
    # may outrank what provisioning remembered.
    if default_ble_passkey is not None:
        cg.add(var.set_ble_pairing_passkey(config.get(CONF_BLE_PASSKEY, default_ble_passkey)))
        cg.add(var.set_ble_passkey_pinned(CONF_BLE_PASSKEY in config))


async def register_standard_entities(config, var, *, device_info_button=True, before_status=None):
    """Register what standard_entities_schema() declared, in the order the models always did.

    device_info_button=False leaves the device info button to a model that brings its own (the H&T).
    before_status is an optional coroutine function (config, var) for an entity that sits between the
    beacon switch and the provisioning status (the multiclick select of the RC Button 4).
    """
    await shared.register_optional_button(config, CONF_PROVISIONING_BUTTON, var)
    await shared.register_optional_button(config, CONF_BINDKEY_LOG_BUTTON, var)
    if device_info_button:
        await shared.register_optional_button(config, CONF_DEVICE_INFO_BUTTON, var)
    await shared.register_optional_button(config, CONF_LOCATE_BUTTON, var)
    await shared.register_optional_button(config, CONF_FACTORY_RESET_BUTTON, var)
    await shared.register_optional_button(config, CONF_BTHOME_SAMPLE_BUTTON, var)
    await shared.register_optional_switch(
        config, CONF_BEACON_SWITCH, var, var.set_beacon_switch_entity
    )
    if before_status is not None:
        await before_status(config, var)
    await shared.register_optional_text_sensor(
        config, CONF_PROVISIONING_STATUS, var.set_provisioning_status_sensor
    )
    await shared.register_pairing_triggers(config, var)
    await shared.register_optional_text_sensor(
        config, CONF_BTHOME_SAMPLE, var.set_bthome_sample_sensor
    )


async def register_sensors(config, pairs):
    """pairs: (option, setter) in registration order; creates each sensor that is configured."""
    for key, setter in pairs:
        if key in config:
            sens = await sensor.new_sensor(config[key])
            cg.add(setter(sens))
