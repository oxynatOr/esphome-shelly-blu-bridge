import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import button, text_sensor
from esphome.const import CONF_DURATION, CONF_ID
from esphome.core import CORE

CODEOWNERS = ["@oxynatOr"]
# shelly_blu_button.h (compiled as part of this component) pulls in these
# ESPHome components' headers, so they must be auto-loaded into the build.
DEPENDENCIES = []
AUTO_LOAD = ["sensor", "button", "select", "switch", "text_sensor", "time", "json"]
MULTI_CONF = False
# The bridge runs its own NimBLE host. esp32_ble (and everything built on it) enables the
# Bluedroid host instead, and ESP-IDF allows only one Bluetooth host per build. A node that is
# a bridge can therefore not also be a Bluetooth proxy; use a second ESP32 for that.
CONFLICTS_WITH = [
    "esp32_ble",
    "esp32_ble_tracker",
    "esp32_ble_server",
    "esp32_ble_beacon",
    "esp32_improv",
    "bluetooth_proxy",
    "ble_client",
]

shelly_blu_ns = cg.esphome_ns.namespace("shelly_blu_bridge")

ShellyBluBridge = shelly_blu_ns.class_("ShellyBluBridge", cg.Component)
ShellyBluPairButton = shelly_blu_ns.class_(
    "ShellyBluPairButton", button.Button, cg.Component
)

RpcCallAction = shelly_blu_ns.class_("RpcCallAction", automation.Action)
WifiSetupAction = shelly_blu_ns.class_("WifiSetupAction", RpcCallAction)
ScanAction = shelly_blu_ns.class_("ScanAction", automation.Action)

CONF_MAC = "mac"
CONF_METHOD = "method"
CONF_PARAMS = "params"
CONF_SSID = "ssid"
CONF_PASSWORD = "password"
CONF_ON_SUCCESS = "on_success"
CONF_ON_ERROR = "on_error"
CONF_ON_COMPLETE = "on_complete"
CONF_TRIGGER_ID = "trigger_id"
CONF_PAIR_BUTTON = "pair_button"
CONF_PAIRING_STATUS = "pairing_status"
CONF_PASSKEY = "passkey"
# Bridge only: fires once when a pairing run begins, whoever started it (global pair button
# from Home Assistant or a physical button, or one device's own provisioning button).
CONF_ON_PAIRING_STARTED = "on_pairing_started"
# Diagnostics for the thread-safety work: counts calls that run outside the main task and measures
# the wait of a BTHome advertisement between the NimBLE task and loop(). Off by default, no effect then.
CONF_THREAD_CHECKS = "thread_checks"

DOMAIN = "shelly_blu_bridge"

from . import shared  # noqa: E402

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ShellyBluBridge),
        # One button for "pair whatever device is asking", instead of one per device.
        # The devices announce pairing mode in their advertisements, so the bridge can
        # work out which one it is. The per-device buttons stay: not every model raises
        # that flag, and sometimes a specific device needs re-provisioning on purpose.
        cv.Optional(CONF_PAIR_BUTTON): button.button_schema(
            ShellyBluPairButton, icon="mdi:bluetooth-connect"
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_PAIRING_STATUS): text_sensor.text_sensor_schema(
            entity_category="diagnostic",
            icon="mdi:bluetooth-settings",
        ),
        # The NEW passkey written during provisioning, inherited by every device that does
        # not set its own. Deliberately only this one: ble_passkey is the PIN a device
        # currently expects, and that is a per-model factory value.
        cv.Optional(CONF_PASSKEY): cv.int_range(min=0, max=999999),
        cv.Optional(CONF_THREAD_CHECKS, default=False): cv.boolean,
        cv.Optional(CONF_ON_PAIRING_STARTED): automation.validate_automation(),
    }
).extend(cv.COMPONENT_SCHEMA)
# The same three keys as the devices have. Needed here because with the global pair button
# there is no way to know in advance which device will answer — and because a window that
# expires with nothing in pairing mode never reaches a device at all.
CONFIG_SCHEMA = CONFIG_SCHEMA.extend(shared.PAIRING_TRIGGER_SCHEMA)
CONFIG_SCHEMA = cv.All(CONFIG_SCHEMA, shared.validate_distinct_passkeys)


def get_global_passkey():
    """The bridge-level passkey, or None. Devices call this to fill their own default."""
    return CORE.data.get(DOMAIN, {}).get(CONF_PASSKEY)


def _request_idf_components():
    """Keep the ESP-IDF components this bridge compiles against in the build.

    From ESPHome 2026.x on, the esp32 platform prunes built-in ESP-IDF components
    that no configured component asked for; `bt` is excluded by default. This bridge
    talks to NimBLE directly instead of going through esp32_ble, so nothing else
    requests it and the build dies on `host/ble_gap.h: No such file or directory`:
    the headers live in a component that was never added.

    request_bluetooth() re-includes `bt` and sets CONFIG_BT_ENABLED as a default;
    the NimBLE host selection still comes from the sdkconfig_options in the YAML.
    Older ESPHome versions have neither the pruning nor the API, hence the guard.
    """
    try:
        from esphome.components.esp32 import request_bluetooth
    except ImportError:
        return
    request_bluetooth()


def _request_aes_ccm():
    """Keep AES-CCM in mbedTLS: BtHomeParser decrypts encrypted advertisements with it (through PSA Crypto).

    ESPHome switches CONFIG_MBEDTLS_CCM_C off to save flash unless a component asks for it. A value in the
    user's sdkconfig_options still wins. Older ESPHome versions lack the API, hence the guard; for those
    packages/base.yaml sets the option as well.
    """
    try:
        from esphome.components.esp32 import require_mbedtls_tls_extras
    except ImportError:
        return
    require_mbedtls_tls_extras(["CONFIG_MBEDTLS_CCM_C"])


async def to_code(config):
    _request_idf_components()
    _request_aes_ccm()
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    if CONF_PASSKEY in config:
        CORE.data.setdefault(DOMAIN, {})[CONF_PASSKEY] = config[CONF_PASSKEY]

    if config[CONF_THREAD_CHECKS]:
        cg.add_define("SHELLY_BLU_THREAD_CHECKS")

    await shared.register_optional_button(config, CONF_PAIR_BUTTON, var)
    await shared.register_optional_text_sensor(
        config, CONF_PAIRING_STATUS, var.set_pair_status_sensor
    )
    await shared.register_pairing_triggers(config, var)
    for conf in config.get(CONF_ON_PAIRING_STARTED, []):
        await automation.build_callback_automation(
            var, "add_on_pairing_started_callback", [], conf
        )


# ---------------------------------------------------------------------------
# Actions: generic RPC to any Shelly device over BLE
# ---------------------------------------------------------------------------
RpcResultTrigger = automation.Trigger.template(cg.std_string)


def _mac_string(value):
    """A literal MAC as written (validated); lambdas are handled by templatable()."""
    value = cv.string_strict(value)
    cv.mac_address(value)
    return value


def _result_automation():
    return automation.validate_automation(
        {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(RpcResultTrigger)},
        single=True,
    )


_RPC_RESULT_SCHEMA = {
    cv.Optional(CONF_ON_SUCCESS): _result_automation(),
    cv.Optional(CONF_ON_ERROR): _result_automation(),
}

RPC_CALL_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(ShellyBluBridge),
        cv.Required(CONF_MAC): cv.templatable(_mac_string),
        cv.Required(CONF_METHOD): cv.templatable(cv.string_strict),
        cv.Optional(CONF_PARAMS, default=""): cv.templatable(cv.string),
        **_RPC_RESULT_SCHEMA,
    }
)

WIFI_SETUP_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(ShellyBluBridge),
        cv.Required(CONF_MAC): cv.templatable(_mac_string),
        cv.Required(CONF_SSID): cv.templatable(cv.string_strict),
        cv.Optional(CONF_PASSWORD, default=""): cv.templatable(cv.string),
        **_RPC_RESULT_SCHEMA,
    }
)


def _require_gatt_server():
    """Builds NimBLE with a GATT server when the YAML calls a Shelly device over Bluetooth (rpc_call, wifi_setup).

    A Bulb Gen3 asks the bridge for the ATT MTU right after the connect and refuses every access (ATT 0x0E) until
    that is answered. NimBLE answers it only with a GATT server, which needs the peripheral role; packages/base.yaml
    leaves both off, and nothing else in the bridge needs them. This runs after the esp32 component wrote its
    sdkconfig_options, so it also overrides the "n" of base.yaml.
    """
    from esphome.components.esp32 import add_idf_sdkconfig_option

    add_idf_sdkconfig_option("CONFIG_BT_NIMBLE_ROLE_PERIPHERAL", True)


SCAN_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(ShellyBluBridge),
        cv.Optional(CONF_DURATION, default="10s"): cv.templatable(
            cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=cv.TimePeriod(seconds=2), max=cv.TimePeriod(seconds=120)),
            )
        ),
        cv.Optional(CONF_ON_COMPLETE): _result_automation(),
    }
)


async def _result_triggers(var, config):
    for key, setter in (
        (CONF_ON_SUCCESS, var.set_success_trigger),
        (CONF_ON_ERROR, var.set_error_trigger),
    ):
        if key in config:
            conf = config[key]
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID])
            await automation.build_automation(trigger, [(cg.std_string, "x")], conf)
            cg.add(setter(trigger))


@automation.register_action(
    "shelly_blu_bridge.rpc_call", RpcCallAction, RPC_CALL_SCHEMA, synchronous=True
)
async def rpc_call_to_code(config, action_id, template_arg, args):
    _require_gatt_server()
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_mac(await cg.templatable(config[CONF_MAC], args, cg.std_string)))
    cg.add(var.set_method(await cg.templatable(config[CONF_METHOD], args, cg.std_string)))
    cg.add(var.set_params(await cg.templatable(config[CONF_PARAMS], args, cg.std_string)))
    await _result_triggers(var, config)
    return var


@automation.register_action(
    "shelly_blu_bridge.wifi_setup", WifiSetupAction, WIFI_SETUP_SCHEMA, synchronous=True
)
async def wifi_setup_to_code(config, action_id, template_arg, args):
    _require_gatt_server()
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_mac(await cg.templatable(config[CONF_MAC], args, cg.std_string)))
    cg.add(var.set_ssid(await cg.templatable(config[CONF_SSID], args, cg.std_string)))
    cg.add(var.set_password(await cg.templatable(config[CONF_PASSWORD], args, cg.std_string)))
    await _result_triggers(var, config)
    return var


@automation.register_action(
    "shelly_blu_bridge.scan", ScanAction, SCAN_SCHEMA, synchronous=True
)
async def scan_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_duration(await cg.templatable(config[CONF_DURATION], args, cg.uint32)))
    if CONF_ON_COMPLETE in config:
        conf = config[CONF_ON_COMPLETE]
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID])
        await automation.build_automation(trigger, [(cg.std_string, "x")], conf)
        cg.add(var.set_complete_trigger(trigger))
    return var
