import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, button, climate, sensor, text_sensor
from esphome.components import time as time_
from esphome.const import (
    CONF_ID,
    CONF_MAC_ADDRESS,
    CONF_TIME_ID,
    DEVICE_CLASS_PROBLEM,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_TEMPERATURE,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_PERCENT,
    ICON_RADIATOR,
    ICON_BLUETOOTH,
)

DEPENDENCIES = ["shelly_blu_bridge"]
AUTO_LOAD = ["sensor", "climate", "button", "binary_sensor", "text_sensor", "time"]
MULTI_CONF = True

shelly_blu_ns = cg.esphome_ns.namespace("shelly_blu_bridge")
shelly_blu_trv_ns = cg.esphome_ns.namespace("shelly_blu_trv")

ShellyBluBridge = shelly_blu_ns.class_("ShellyBluBridge", cg.Component)
ShellyBluTrv = shelly_blu_trv_ns.class_("ShellyBluTrv", cg.Component)
ShellyBluTrvClimate = shelly_blu_trv_ns.class_(
    "ShellyBluTrvClimate", climate.Climate, cg.Component
)
ShellyBluTrvPairingButton = shelly_blu_trv_ns.class_(
    "ShellyBluTrvPairingButton", button.Button, cg.Component
)
ShellyBluTrvCalibrateButton = shelly_blu_trv_ns.class_(
    "ShellyBluTrvCalibrateButton", button.Button, cg.Component
)
ShellyBluTrvTimeSyncButton = shelly_blu_trv_ns.class_(
    "ShellyBluTrvTimeSyncButton", button.Button, cg.Component
)
ShellyBluTrvProbeEncryptionButton = shelly_blu_trv_ns.class_(
    "ShellyBluTrvProbeEncryptionButton", button.Button, cg.Component
)
ShellyBluTrvSetPasskeyButton = shelly_blu_trv_ns.class_(
    "ShellyBluTrvSetPasskeyButton", button.Button, cg.Component
)

CONF_BRIDGE_ID = "bridge_id"
CONF_BTHOME_FORCE_UPDATE_COUNT = "bthome_force_update_count" 
CONF_STATUS_INTERVAL = "status_interval"
CONF_PROBLEM_STATUS_INTERVAL = "problem_status_interval"
CONF_CLIMATE = "climate"
CONF_BATTERY = "battery"
CONF_VALVE_POSITION = "valve_position"
CONF_TEMPERATURE = "temperature"
CONF_PAIRING_BUTTON = "pairing_button"
CONF_CALIBRATE_BUTTON = "calibrate_button"
CONF_TIME_SYNC_BUTTON = "time_sync_button"
CONF_PROBE_ENCRYPTION_BUTTON = "probe_encryption_button"
CONF_PASSKEY = "passkey"
CONF_SET_PASSKEY_BUTTON = "set_passkey_button"
CONF_ERRORS = "errors"
CONF_PROBLEM = "problem"
CONF_RPC_DATA_HANDLE = "rpc_data_handle"
CONF_RPC_RX_HANDLE = "rpc_rx_handle"
CONF_RPC_RX_CCCD_HANDLE = "rpc_rx_cccd_handle"
CONF_RPC_TX_HANDLE = "rpc_tx_handle"

def _passkey_for_button(config):
    if CONF_SET_PASSKEY_BUTTON in config and CONF_PASSKEY not in config:
        raise cv.Invalid(f"{CONF_SET_PASSKEY_BUTTON} needs a {CONF_PASSKEY}")
    return config


CONFIG_SCHEMA = cv.All(cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ShellyBluTrv),
        cv.Required(CONF_BRIDGE_ID): cv.use_id(ShellyBluBridge),
        cv.Required(CONF_MAC_ADDRESS): cv.mac_address,
        cv.Optional(CONF_CLIMATE): climate.climate_schema(ShellyBluTrvClimate).extend(
            cv.COMPONENT_SCHEMA
        ),
        cv.Optional(CONF_BATTERY): sensor.sensor_schema(
            unit_of_measurement=UNIT_PERCENT,
            accuracy_decimals=0,
            device_class=DEVICE_CLASS_BATTERY,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_VALVE_POSITION): sensor.sensor_schema(
            unit_of_measurement=UNIT_PERCENT,
            accuracy_decimals=0,
            icon=ICON_RADIATOR,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
            unit_of_measurement=UNIT_CELSIUS,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_TEMPERATURE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_PAIRING_BUTTON): button.button_schema(
            ShellyBluTrvPairingButton,
            icon=ICON_BLUETOOTH,
        ).extend(cv.COMPONENT_SCHEMA),
        # What the TRV reports as wrong: not_calibrated, not_mounted (back cover open), battery_low, ext_temp_missing.
        cv.Optional(CONF_ERRORS): text_sensor.text_sensor_schema(icon="mdi:alert-circle-outline"),
        cv.Optional(CONF_PROBLEM): binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_PROBLEM),
        # Starts the TRV's calibration (up to 10 s, the TRV does not answer anything else meanwhile).
        cv.Optional(CONF_CALIBRATE_BUTTON): button.button_schema(
            ShellyBluTrvCalibrateButton, icon="mdi:tune-vertical"
        ).extend(cv.COMPONENT_SCHEMA),
        # The TRV's clock starts at 00:00 after every restart, and its schedules need the time. With a time_id the
        # bridge sets it after its own start and then daily; the button does it on demand.
        cv.Optional(CONF_TIME_ID): cv.use_id(time_.RealTimeClock),
        cv.Optional(CONF_TIME_SYNC_BUTTON): button.button_schema(
            ShellyBluTrvTimeSyncButton, icon="mdi:clock-check-outline"
        ).extend(cv.COMPONENT_SCHEMA),
        # Diagnostic: asks whether the TRV has the encryption key characteristic of the other BLU devices.
        cv.Optional(CONF_PROBE_ENCRYPTION_BUTTON): button.button_schema(
            ShellyBluTrvProbeEncryptionButton, icon="mdi:shield-search"
        ).extend(cv.COMPONENT_SCHEMA),
        # The TRV's own passkey (PIN). set_passkey_button writes it to the TRV; from then on pairing needs it, and only a
        # factory reset of the TRV removes it. It does not encrypt the advertisements (firmware v1.5.2).
        cv.Optional(CONF_PASSKEY): cv.int_range(min=1, max=999999),
        cv.Optional(CONF_SET_PASSKEY_BUTTON): button.button_schema(
            ShellyBluTrvSetPasskeyButton, icon="mdi:key-plus"
        ).extend(cv.COMPONENT_SCHEMA),
        cv.Optional(CONF_RPC_DATA_HANDLE, default=38): cv.int_range(min=1, max=65535),
        cv.Optional(CONF_RPC_RX_HANDLE, default=40): cv.int_range(min=1, max=65535),
        cv.Optional(CONF_RPC_RX_CCCD_HANDLE, default=41): cv.int_range(min=1, max=65535),
        cv.Optional(CONF_RPC_TX_HANDLE, default=43): cv.int_range(min=1, max=65535),
        cv.Optional(CONF_BTHOME_FORCE_UPDATE_COUNT, default=0): cv.int_range(min=0, max=200),
        # How often the bridge connects to read the status (valve position, errors, clock). Every connection costs
        # battery: keep it long. While the TRV reports an error (it is only in the status) it is read this often.
        cv.Optional(CONF_STATUS_INTERVAL, default="5min"): cv.All(
            cv.positive_time_period_milliseconds, cv.Range(min=cv.TimePeriod(seconds=30))
        ),
        cv.Optional(CONF_PROBLEM_STATUS_INTERVAL, default="1min"): cv.All(
            cv.positive_time_period_milliseconds, cv.Range(min=cv.TimePeriod(seconds=15))
        ),
    }
).extend(cv.COMPONENT_SCHEMA), _passkey_for_button)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    bridge = await cg.get_variable(config[CONF_BRIDGE_ID])
    cg.add(bridge.register_device(var))

    mac = config[CONF_MAC_ADDRESS]
    cg.add(var.set_mac_address(*mac.parts))
    if CONF_PASSKEY in config:
        cg.add(var.set_passkey(config[CONF_PASSKEY]))

    cg.add(var.set_handle_data(config[CONF_RPC_DATA_HANDLE]))
    cg.add(var.set_handle_rx(config[CONF_RPC_RX_HANDLE]))
    cg.add(var.set_handle_cccd(config[CONF_RPC_RX_CCCD_HANDLE]))
    cg.add(var.set_handle_tx(config[CONF_RPC_TX_HANDLE]))

    cg.add(var.set_bthome_force_update(config[CONF_BTHOME_FORCE_UPDATE_COUNT]))
    cg.add(var.set_status_interval(config[CONF_STATUS_INTERVAL]))
    cg.add(var.set_problem_status_interval(config[CONF_PROBLEM_STATUS_INTERVAL]))

    if CONF_CLIMATE in config:
        clim_cfg = config[CONF_CLIMATE]
        clim = cg.new_Pvariable(clim_cfg[CONF_ID])
        await cg.register_component(clim, clim_cfg)
        await climate.register_climate(clim, clim_cfg)
        cg.add(clim.set_trv_device(var))

    if CONF_BATTERY in config:
        sens = await sensor.new_sensor(config[CONF_BATTERY])
        cg.add(var.set_battery_sensor(sens))

    if CONF_VALVE_POSITION in config:
        sens = await sensor.new_sensor(config[CONF_VALVE_POSITION])
        cg.add(var.set_valve_sensor(sens))

    if CONF_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_TEMPERATURE])
        cg.add(var.set_temperature_sensor(sens))

    if CONF_ERRORS in config:
        sens = await text_sensor.new_text_sensor(config[CONF_ERRORS])
        cg.add(var.set_errors_sensor(sens))

    if CONF_PROBLEM in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_PROBLEM])
        cg.add(var.set_problem_sensor(sens))

    if CONF_TIME_ID in config:
        cg.add(var.set_time_component(await cg.get_variable(config[CONF_TIME_ID])))

    for key in (
        CONF_PAIRING_BUTTON,
        CONF_CALIBRATE_BUTTON,
        CONF_TIME_SYNC_BUTTON,
        CONF_PROBE_ENCRYPTION_BUTTON,
        CONF_SET_PASSKEY_BUTTON,
    ):
        if key in config:
            btn_cfg = config[key]
            btn = await button.new_button(btn_cfg)
            await cg.register_component(btn, btn_cfg)
            cg.add(btn.set_button_device(var))
