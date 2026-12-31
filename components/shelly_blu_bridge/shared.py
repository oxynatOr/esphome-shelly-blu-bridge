"""Shared schema/codegen helpers for Shelly BLU button-style components.

button1, button_tough and rc_button_4 all expose the same set of optional UI
entities (provisioning/locate/factory-reset/bthome-sample buttons, beacon/buzzer
switches, multiclick select, …) that delegate to the shared ShellyBluButton base.
This module centralises the duplicated class_() refs, the encryption-key validator
and the new/register/set_button_device wiring boilerplate.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import button, switch, select, text_sensor

shelly_blu_ns = cg.esphome_ns.namespace("shelly_blu_bridge")

# Multiclick select option labels (index 0..5 → debounce window).
MULTICLICK_OPTIONS = ["800 ms", "550 ms", "300 ms", "150 ms", "90 ms", "55 ms"]

CONF_PASSKEY = "passkey"
CONF_BLE_PASSKEY = "ble_passkey"

# Source: the default PIN each model ships with, seen in the author's own devices' traffic (Shelly's BLE debug
# app log and Bluetooth captures). It is the same on every unit of a model, so it is a published default like
# a router's factory password; provisioning replaces it with a PIN of your own.
#
# The PIN each model expects for bonding while it is still unencrypted. Single source of
# truth: the models take their ble_passkey default from here, and the validator below
# checks new passkeys against all of them.
#
# Writing a NEW passkey that happens to equal the one the device already uses is
# acknowledged but changes nothing: the device never switches to encrypted advertising and
# the bindkey stays all zero. That cost several debugging runs on the SBDW-002C, so the
# check covers every model at once rather than only the one being configured.
FACTORY_BLE_PASSKEY = {
    "SBDW-002C": 288466,   # Door/Window
    "SBDW-302C": 33645,    # Door/Window Outdoor ZB (default passkey from the Shelly debug app log)
    "SBDW-203C": 854519,   # Door/Window Mini ZB (default passkey from the Shelly debug app log)
    "SBBT-002C": 526527,   # Button1, and the Button Tough family
    "SBBT-004CUS": 521241,  # RC Button 4
    "SBBT-104CEU": 91797,  # Wall Switch 4 (default passkey from the Shelly debug app log)
    "SBRC-005B": 526527,   # Remote Control ZB
    "SBHT-203C": 388953,   # H&T ZB (default passkey from the Shelly debug app log)
    "SBMO-103Z": 858990,   # Motion ZB (what the Shelly debug app writes to switch the encryption off again)
}

# Inverted for the validator's error message: PIN → the models that ship with it.
FACTORY_BLE_PASSKEYS = {}
for _sku, _pin in FACTORY_BLE_PASSKEY.items():
    FACTORY_BLE_PASSKEYS.setdefault(_pin, []).append(_sku)
FACTORY_BLE_PASSKEYS = {
    _pin: " / ".join(_skus) for _pin, _skus in FACTORY_BLE_PASSKEYS.items()
}


def validate_distinct_passkeys(config):
    """Reject a new passkey that cannot take effect."""
    new = config.get(CONF_PASSKEY)
    if new is None:
        return config
    current = config.get(CONF_BLE_PASSKEY)
    if current is not None and new == current:
        raise cv.Invalid(
            f"'{CONF_PASSKEY}' and '{CONF_BLE_PASSKEY}' must differ: "
            f"'{CONF_BLE_PASSKEY}' is the PIN the device uses right now, "
            f"'{CONF_PASSKEY}' is the new one to write. Writing the current value back "
            f"is a no-op — the device stays unencrypted and the bindkey stays all zero.",
            path=[CONF_PASSKEY],
        )
    if new in FACTORY_BLE_PASSKEYS:
        raise cv.Invalid(
            f"'{CONF_PASSKEY}' is {new}, the factory PIN of {FACTORY_BLE_PASSKEYS[new]}. "
            f"On those models writing it would change nothing, leaving the device "
            f"unencrypted. Pick a different six-digit value.",
            path=[CONF_PASSKEY],
        )
    return config

# ---------------------------------------------------------------------------
# Shared UI-wrapper class refs (all in the shelly_blu_bridge namespace)
# ---------------------------------------------------------------------------
ShellyBluButtonProvisioningButton = shelly_blu_ns.class_(
    "ShellyBluButtonProvisioningButton", button.Button, cg.Component
)
ShellyBluButtonDeviceInfoButton = shelly_blu_ns.class_(
    "ShellyBluButtonDeviceInfoButton", button.Button, cg.Component
)
ShellyBluButtonMulticlickButton = shelly_blu_ns.class_(
    "ShellyBluButtonMulticlickButton", button.Button, cg.Component
)
ShellyBluButtonMulticlickSelect = shelly_blu_ns.class_(
    "ShellyBluButtonMulticlickSelect", select.Select, cg.Component
)
ShellyBluButtonBuzzerSwitch = shelly_blu_ns.class_(
    "ShellyBluButtonBuzzerSwitch", switch.Switch, cg.Component
)
ShellyBluButtonBeaconSwitch = shelly_blu_ns.class_(
    "ShellyBluButtonBeaconSwitch", switch.Switch, cg.Component
)
ShellyBluButtonLocateButton = shelly_blu_ns.class_(
    "ShellyBluButtonLocateButton", button.Button, cg.Component
)
ShellyBluButtonTimeSyncButton = shelly_blu_ns.class_(
    "ShellyBluButtonTimeSyncButton", button.Button, cg.Component
)
ShellyBluButtonFactoryResetButton = shelly_blu_ns.class_(
    "ShellyBluButtonFactoryResetButton", button.Button, cg.Component
)
ShellyBluButtonBTHomeSampleButton = shelly_blu_ns.class_(
    "ShellyBluButtonBTHomeSampleButton", button.Button, cg.Component
)
# Writes the stored bindkey to the log on request; optional on every model that can have a key.
ShellyBluButtonLogKeyButton = shelly_blu_ns.class_(
    "ShellyBluButtonLogKeyButton", button.Button, cg.Component
)
CONF_BINDKEY_LOG_BUTTON = "bindkey_log_button"


def bindkey_log_button_schema():
    """Schema entry for the optional `bindkey_log_button` of a device component."""
    return button.button_schema(
        ShellyBluButtonLogKeyButton,
        icon="mdi:key-variant",
        entity_category="diagnostic",
    ).extend(cv.COMPONENT_SCHEMA)


def validate_encryption_key(value):
    """Validate a BTHome AES-128 key: 32 hex chars (optional :/-/space separators)."""
    value = cv.string_strict(value).replace(":", "").replace("-", "").replace(" ", "")
    if len(value) != 32:
        raise cv.Invalid(
            f"encryption_key must be 16 bytes (32 hex characters), got {len(value)}"
        )
    try:
        bytes.fromhex(value)
    except ValueError as err:
        raise cv.Invalid("encryption_key must be valid hexadecimal") from err
    return value.upper()


# ---------------------------------------------------------------------------
# Registration helpers — encapsulate new_*/register_component/set_button_device.
# The concrete C++ class comes from the schema (button_schema/switch_schema/…),
# so these helpers are class-agnostic. `var` is the owning device instance.
# ---------------------------------------------------------------------------
async def register_optional_button(config, key, var):
    if key not in config:
        return None
    btn = await button.new_button(config[key])
    await cg.register_component(btn, config[key])
    cg.add(btn.set_button_device(var))
    return btn


async def register_optional_switch(config, key, var, entity_setter=None):
    if key not in config:
        return None
    sw = await switch.new_switch(config[key])
    await cg.register_component(sw, config[key])
    cg.add(sw.set_button_device(var))
    if entity_setter is not None:
        cg.add(entity_setter(sw))
    return sw


async def register_optional_multiclick_select(config, key, var):
    if key not in config:
        return None
    sel = await select.new_select(config[key], options=MULTICLICK_OPTIONS)
    await cg.register_component(sel, config[key])
    cg.add(sel.set_button_device(var))
    cg.add(var.set_multiclick_select_entity(sel))
    return sel


# --- Pairing-outcome triggers -----------------------------------------------
#
# One callback, three YAML keys. The filtered pair comes free: ESPHome's built-in
# boolean forwarders call the same add_on_pairing_finished_callback and drop the
# argument, so no extra C++ and no Trigger objects are generated.
CONF_ON_PAIRING_FINISHED = "on_pairing_finished"
CONF_ON_PAIRING_SUCCESS = "on_pairing_success"
CONF_ON_PAIRING_FAILED = "on_pairing_failed"

PAIRING_TRIGGER_SCHEMA = {
    cv.Optional(CONF_ON_PAIRING_FINISHED): automation.validate_automation(),
    cv.Optional(CONF_ON_PAIRING_SUCCESS): automation.validate_automation(),
    cv.Optional(CONF_ON_PAIRING_FAILED): automation.validate_automation(),
}

_PAIRING_CALLBACKS = (
    automation.CallbackAutomation(
        CONF_ON_PAIRING_FINISHED,
        "add_on_pairing_finished_callback",
        [(bool, "success")],
    ),
    automation.CallbackAutomation(
        CONF_ON_PAIRING_SUCCESS,
        "add_on_pairing_finished_callback",
        [],
        automation.TriggerOnTrueForwarder,
    ),
    automation.CallbackAutomation(
        CONF_ON_PAIRING_FAILED,
        "add_on_pairing_finished_callback",
        [],
        automation.TriggerOnFalseForwarder,
    ),
)


async def register_pairing_triggers(config, var):
    """Wire on_pairing_finished / _success / _failed, if any are configured."""
    await automation.build_callback_automations(var, config, _PAIRING_CALLBACKS)


async def register_optional_text_sensor(config, key, setter):
    if key not in config:
        return None
    ts = await text_sensor.new_text_sensor(config[key])
    cg.add(setter(ts))
    return ts
