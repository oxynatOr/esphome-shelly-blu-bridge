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

## Factory PINs

Every model ships with the same BLE PIN on all units (for example 288466 on the Door/Window). The values in
the component come from the traffic of the author's own devices, read from Shelly's BLE debug app log and
Bluetooth captures. They are defaults, not secrets of your device, and anyone with the same model has them.
That is why pairing writes a PIN of your own: the factory PIN protects nothing once the device is in range
of someone else.

## Keeping the key, and getting it again

The bridge keeps the key in the ESP's flash and reloads it at boot ("Loaded encryption key from flash").
That is enough for everyday use: **nothing has to be copied into the YAML for it to work**, and it
survives reboots and OTA updates.

It does **not** survive a full flash erase or **replacing the ESP**, for example swapping the board
for another one. The new ESP starts with an empty flash: the stored key, the passkey the bridge
remembered and all bonds are gone. The devices keep their own key and passkey, only the bridge forgets
them, and it can then neither decrypt nor bond with a device that is no longer on its factory PIN.

So do this once per encrypted device, right after pairing:

1. Copy the `encryption_key: "…"` line from the log into `secrets.yaml` and reference it, as shown below.
2. Enter the same key in Home Assistant's BTHome dialog.
3. Keep a private copy of the key and of the passkey you used, together with the device's MAC address.

A key in the YAML always wins over the one in flash. That has a consequence when you **pair a device
again**: pairing creates a new key and stores it in flash, but the old key in the YAML still wins, so the
device shows up as encrypted with a key that does not fit (`mic_failures` rises, nothing is published).
Replace the secret with the new key, or remove the `encryption_key:` line, before you pair again. At
boot the log line `Encryption key: yes, from the YAML` (or `stored in flash`) tells which one is in use.

**Showing the key again.** The bridge never prints the stored key on its own, and no entity shows it.
These ways get it back:

- **Bindkey button** (`bindkey_log_button`, optional on Door/Window, Button1, Button Tough 1, RC Button 4 and Wall Switch 4):
  writes the stored key to the log, in full, on a button press. No connection to the device and no
  button press on it are needed, so it also works when the device is out of reach or the info read fails.
  Add it to the device while you need it:

  ```yaml
  bindkey_log_button:
    name: "Office Window Bindkey to log"
  ```

  The block shows whether the key comes from flash or from the YAML. It ends up in every log sink, so
  treat it like a password and remove the button again if you do not need it.
- **Read the device's info** with its info button (`device_info_button` on Button1 and Button Tough 1,
  `device_info_button` on Door/Window, RC Button 4 and Wall Switch 4). The bridge connects, reads the key from the device and
  logs it. At the default level only the first four and the last two bytes appear
  (`BTHome key: AABBCCDD...EEFF (16 bytes)`); the **full key is logged at `DEBUG` level** (`Full key: …`), so
  set `logger: logs: shelly_blu_btn: DEBUG` first. The bridge must be able to bond with the device,
  which needs the passkey the device uses now: the remembered one, or `ble_passkey:` in the YAML after
  the flash was erased.
- **Shelly BLE Debug App**, which shows it in the provisioning merge JSON.
- **Factory-reset the device and pair it again.** That creates a new key, so it has to be entered in
  Home Assistant again.

Do not rely on Home Assistant to show a bindkey after you have entered it.

## Using the key in the YAML

```yaml
shelly_blu_door_window:
  - id: dw_office
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:02"
    encryption_key: "00112233445566778899AABBCCDDEEFF"   # optional, overrides the remembered key
```

Optional for every device component (`shelly_blu_door_window`, `shelly_blu_button1`,
`shelly_blu_button_tough_1`, `shelly_blu_rc_button_4`, `shelly_blu_wall_switch_4`, `shelly_blu_remote_control_zb`). Without any
key (none in the YAML, none in flash) only unencrypted advertisements are accepted, which is right
for a factory-reset device. With a key only encrypted advertisements are accepted: plain ones are ignored (one
warning in the log), since anyone in range could send them. A device that was factory reset therefore stays
silent until you pair it again.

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
- The **TRV** (firmware v1.5.2) advertises unencrypted: it takes a passkey as its PIN but makes no key, which
  looks like a firmware limitation. It is
  controlled over a bonded, encrypted connection. See its [device page](devices/trv.md).
