# Generic RPC and Wi-Fi setup over BLE

[← Back to the README](../README.md)

Shelly Gen3 devices (for example the Bulb Gen3) take their Wi-Fi settings over Bluetooth, with
no pairing or bonding. The bridge can do the same for any device that is not configured in
YAML: it connects to the MAC you give it, sends one RPC call, hands you the reply and
disconnects. Calls are queued, one at a time.

```yaml
button:
  - platform: template
    name: "Send Wi-Fi settings"
    on_press:
      - shelly_blu_bridge.wifi_setup:
          id: ble_bridge
          mac: "AA:BB:CC:00:00:03"
          ssid: !secret wifi_ssid
          password: !secret wifi_password
          on_success:
            - logger.log: "accepted"
          on_error:
            - logger.log:
                format: "failed: %s"
                args: [ 'x.c_str()' ]
```

`shelly_blu_bridge.rpc_call` sends any method (`method:`, optional `params:` as a JSON object
string); `on_success` receives the raw reply JSON as `x`. `mac`, `ssid` and the rest accept
lambdas, so the MAC can come from a text entity. See `examples/wifi_setup.yaml`.

The call sequence matches a capture of the official app. The wire format is length-framed:
write the 4-byte length to the TX control characteristic, the JSON to the data characteristic,
then read the RX control characteristic until it holds a length and read that many bytes from
the data characteristic. Passwords are not written to the log, except in the
[HCI log](debugging.md), which records the raw traffic.

## Build option for the Bulb Gen3

The Bulb sends its own ATT MTU request right after the connect and answers nothing (ATT 0x0E) until it got a reply.
NimBLE answers it only when built with a GATT server, which needs `CONFIG_BT_NIMBLE_ROLE_PERIPHERAL: "y"`.
The component switches it on by itself when your configuration uses `shelly_blu_bridge.rpc_call` or
`shelly_blu_bridge.wifi_setup`; you do not set it. Without such an action the bridge is built without it, as before.
Tool used to find this: the [HCI log](debugging.md).

## Finding the device: scan for Shelly devices

`packages/rpc_tools.yaml` has a button *Scan for Shelly devices*. It listens for ten seconds and lists every Shelly
device it hears, one per line, in the log and in the text sensor *Shelly scan result*:

```
AA:BB:CC:00:20:02  Shelly BLU Door/Window  -55 dBm  configured
AA:BB:CC:00:20:03  ShellyColorBlbG3-AABBCC002001  -42 dBm
```

The address is the one to enter in *Shelly device MAC* (a Bulb Gen3 shows its Bluetooth address, the number on its
label plus 2). *pairing mode* marks a device that advertises that it is ready to be paired, *configured* one that is in
your YAML. The same as an action: `shelly_blu_bridge.scan` with `duration:` (2 to 120 s) and `on_complete:` (the list as
`x`, at most 255 characters). Devices that connect while it runs are heard less.
