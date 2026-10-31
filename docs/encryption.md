# Encryption (BTHome `encryption_key`)

[← Back to the README](../README.md)

Shelly BLU devices broadcast their data as [BTHome v2](https://bthome.io/) advertisements. Once a
device has been set up with a passkey it **encrypts** those advertisements (AES-128-CCM) with a
random 16-byte key (the *bindkey*). Anyone in range can read plain advertisements; encrypted ones can
only be read, and cannot be forged, by whoever holds the key.

**Use encryption whenever the device supports it**, in particular for contacts and buttons that
trigger automations (alarms, locks, lights).

## Why you need the key

1. **Home Assistant's BTHome integration.** Once a device is encrypted, Home Assistant discovers it
   (through any Bluetooth adapter or ESPHome Bluetooth proxy) but asks for its **bindkey** before it
   can add it. That bindkey is the `encryption_key` — without it the device cannot be added.
2. **The bridge itself.** If you let the bridge decode the device (`encryption_key` in the YAML, or
   the key it remembered), it verifies each frame and drops forged ones.

## Getting the key

The key is created by the device when a passkey is set. The bridge fetches it for you:

1. Press the bridge's pair button and follow the prompts — see [Pairing and provisioning](pairing.md).
2. The bridge reads the key back from the device, **stores it in the ESP's flash (NVS)** and prints
   it to the log as a ready-to-paste YAML line. Copy it from there into Home Assistant's BTHome
   dialog.

Other ways: the Shelly BLE Debug App shows it, or factory-reset the device and run unencrypted.

Because the bridge keeps the key in flash and reloads it at boot, nothing has to be copied into
the YAML for it to keep working. Paste it in anyway if you want it to survive a full flash erase.

## Using the key in the YAML

```yaml
shelly_blu_door_window:
  - id: dw_office
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:02"
    encryption_key: "00112233445566778899AABBCCDDEEFF"   # optional, overrides the remembered key
```

Optional for every device component (`shelly_blu_door_window`, `shelly_blu_button1`,
`shelly_blu_button_tough_1`, `shelly_blu_rc_button_4`, `shelly_blu_remote_control_zb`). Without any
key (none in the YAML, none in flash) only unencrypted advertisements are accepted, which is right
for a factory-reset device.

Treat the key like a password: keep it in `secrets.yaml`
(`encryption_key: !secret office_window_key`) and never post it in issues, logs or screenshots.

## Checking that it works

- `mic_failures` (Door/Window diagnostic sensor) counts advertisements that failed verification.
  Rising numbers mean the configured key does not belong to this device.
- Nothing is published while the key is wrong or missing for an encrypted device.
- The encryption counter restarts at `0` after a reboot or battery change; it is not a replay
  counter, duplicates are filtered by the BTHome packet id.

## Exceptions

- **Remote Control ZB (SBRC-005B)** always advertises in plaintext, even after provisioning with
  the official app. No key is needed or available; see its [device page](devices/remote-control-zb.md).
- The **TRV** is configured over a bonded connection rather than encrypted advertisements; see its
  [device page](devices/trv.md).
