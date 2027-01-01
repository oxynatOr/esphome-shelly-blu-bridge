# Troubleshooting

[← Back to the README](../README.md)

The log of the bridge is the first place to look: a pairing run that fails ends with a `PROVISIONING ABORTED` block that
names the step, the reason and what to do.

## Pairing

| What you see | What to do |
|---|---|
| `no advertisement from this device was received at all` | Check the `mac:` in the YAML, see [Finding the MAC address](pairing.md#finding-the-mac-address). Move the device closer to the bridge |
| `UNKNOWN DEVICE IN PAIRING MODE` | The device is not in the YAML. Copy its MAC address from this message into the YAML, install, pair again |
| `the device never entered pairing mode` | See [Putting the device into pairing mode](pairing.md#putting-the-device-into-pairing-mode) |
| *Nothing entered pairing mode* after the global pair button | The same. The H&T ZB, the Remote Control ZB and the TRV do not work with the global button, use their own |
| `no button press arrived` | Press the device's button when the log asks for it, not before |
| `the device refused to bond` | [Factory reset](factory-reset.md) the device and pair again |
| `the device is still unencrypted` | `passkey` must be different from the PIN the device uses now (`ble_passkey`) |
| `pvcy_add_entry failed; rc=519` in red | Harmless. A small list in the Bluetooth chip, for devices that change their address, is full. Shelly BLU devices keep their address, and the pairing is already stored |
| `No record found for the given address` and `Encryption failed` while pairing a TRV | Normal until you press the button on the TRV: it refuses every attempt before that |

Keep the device within a few metres of the bridge while pairing. Bluetooth proxies do not help here.

## Values and events

| What you see | What to do |
|---|---|
| No values, the log says `decrypt_failed reason=mic_mismatch` or `mic_failures` rises | The key does not belong to the device. Remove an old `encryption_key:` from the YAML and pair again, see [Encryption](encryption.md#keeping-the-key-and-getting-it-again) |
| No values after a factory reset | The bridge ignores unencrypted data while it has a key. [Pair the device again](factory-reset.md#using-the-device-with-the-bridge-again) |
| The device is in Home Assistant twice, a press triggers twice | It is set up in the bridge and in the BTHome integration. Use only one of them, see [How it works](how-it-works.md#adding-bluetooth-proxies) |
| Home Assistant asks for a bindkey | Press the [bindkey button](encryption.md#showing-the-key) and copy the key from the log |
| A button press is missing now and then | It came while the bridge was connecting to another device, or the button is at the edge of the range, see [How it works](how-it-works.md) |

## Building the firmware

| What you see | What to do |
|---|---|
| The configuration check complains about `bluetooth_proxy`, `esp32_ble_tracker` or `ble_client` | They cannot run on the bridge node, see [How it works](how-it-works.md) |
| `shelly_blu_motion`, `shelly_blu_door_window_zb` or a TRV setting is unknown | They came with v0.3.0. Change the version in both places of your YAML, see [Updating](../README.md#updating) |

## Still stuck?

[Open an issue](https://github.com/oxynatOr/esphome-shelly-blu-bridge/issues/new/choose) with the log. Remove Wi-Fi
data, keys and passkeys first. For problems with the Bluetooth connection itself, the
[HCI log](debugging.md) shows every packet.
