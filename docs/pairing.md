# Pairing and provisioning

[← Back to the README](../README.md)

How the bridge pairs with devices and reads their encryption key. Applies to Door/Window, H&T ZB, Motion ZB, RC Button 4, Wall Switch 4,
Button1, Button Tough 1 and (not needed to receive it, and without a key) the Remote Control ZB. An unpaired Button1
works too, but sends its events unencrypted: pair it. For what the resulting key is used for, see [Encryption](encryption.md).

## One button for every device

`shelly_blu_bridge` can expose a single `pair_button` instead of one per device:

```yaml
shelly_blu_bridge:
  id: ble_bridge
  pair_button:
    name: "Pair a Shelly BLU device"
  pairing_status:
    name: "BLU Pairing"
  # The NEW passkey, inherited by every device that does not set its own.
  # passkey: 123456
```

Press it, then put a device into pairing mode. Shelly BLU devices announce that in their
advertisements (Allterco manufacturer data, flags bit 4), and the same payload carries the
model id — so the bridge works out which of the configured devices is asking and runs the
normal provisioning flow on it. Pressing the button while a device is *already* in pairing
mode starts straight away, so either order works.

A device that is **not** in the YAML is named but not touched:

```
***  UNKNOWN DEVICE IN PAIRING MODE  ***
AA:BB:CC:00:00:02 — SBDW-002C (Shelly BLU Door/Window)
not configured in this YAML — add it, then pair again
```

No bond, no passkey write. There is no key of ours to push — the device generates its own
after the passkey write and the bridge only reads it back — and without a YAML entry there
would be nowhere to store it and no entities for its values.

**The per-device `provisioning_button` stays.** The pairing-mode flag is confirmed on the
Button1, the Door/Window, the RC Button 4, the Wall Switch 4, the Button Tough 1 and the Motion ZB; it has never been observed
on the Remote Control ZB, the H&T ZB sends it too rarely for the bridge to see, and it is untested on the TRV.
These three models need their own button. It is also still the way to re-provision one specific device on purpose.

`passkey` on the bridge is the **new** PIN to write, inherited by any device that does not
set its own. Only that one is global: `ble_passkey` is the PIN a device currently expects,
and that is a per-model factory value (288466 Door/Window, 526527 the Button1/Tough family,
521241 RC Button 4, 91797 Wall Switch 4, 388953 H&T ZB, 858990 Motion ZB). Setting `passkey` to any of those is
rejected at config time, because writing a device its own current PIN is acknowledged but changes nothing. For the same
reason a device's `ble_passkey` must not equal the `passkey` it inherits. That happens when a device already uses your
passkey and you name it in `ble_passkey`, for instance after replacing the ESP: give that device a different `passkey`
of its own.

## Reacting to the outcome

Every provisioning run ends in exactly one of two places, and both are available as
automation triggers — on each device, and on the bridge:

```yaml
shelly_blu_bridge:
  id: ble_bridge
  pair_button:
    name: "Pair a Shelly BLU device"
  on_pairing_failed:
    - homeassistant.service:
        service: notify.notify
        data:
          message: "Pairing did not work — check the ESPHome log"

shelly_blu_door_window:
  - id: dw_office
    on_pairing_finished:
      - logger.log:
          format: "pairing finished, success=%d"
          args: [ 'success' ]
```

| Key | Fires |
|---|---|
| `on_pairing_started` | once when a pairing run begins, however it was started (bridge only) |
| `on_pairing_finished` | always, with `success` as a `bool` |
| `on_pairing_success` | only after a successful run |
| `on_pairing_failed` | only after an abort |

Put them on the **bridge** when you use the global `pair_button`: you cannot know in
advance which device will answer, and a pairing window that expires with nothing in pairing
mode never reaches a device at all — only the bridge can report that one. The bridge's
triggers fire for every device, however provisioning was started.

Which device and why it failed stay in the log and in the status sensors; the reason is not
a trigger argument.

## Getting the bindkey

A factory-reset device advertises **unencrypted** — then no `encryption_key` is needed at
all. As soon as a passkey has been set (by the Shelly app or by this component), the device
generates a random AES key and only advertises encrypted. Three ways to get that key:

1. **Let the bridge read it.** Either press the bridge's `pair_button` — one button for
   every device, see below — or that device's own `provisioning_button`. Press it **first**, then
   follow the prompts. The device wants two separate actions and the bridge waits for each,
   numbering the steps and repeating the pending one every 10 seconds:
   * **Hold the device button** until it advertises pairing mode. Outside pairing mode an
     SBDW-002C terminates the connection itself after ~100 ms, so the bridge does not even
     try; it watches the Allterco manufacturer data and connects when the flag appears.
   * After the bond, **press the device button once more**. Only then does the device
     accept the new passkey, and it reboots to activate encryption.
   * **Button1 and Button Tough 1 send only while their button is pressed**, so the bridge cannot
     reconnect on its own. They are asked for a press twice, and each time the bridge connects as
     soon as the press makes the device advertise:
     1. After `Bonded`: `PRESS THE BUTTON ONCE` and the status `Bonded - press the button once`.
        The press makes the bridge write the passkey, and the device reboots.
     2. After the reboot, status `Waiting for reboot` for about 15 seconds. **Wait for it to end**,
        then `PRESS THE BUTTON ONCE` appears again with the status `Reading key - press the button
        once`. The press makes the bridge read the key. A press during the wait is not used.

     The reminders repeat every 10 seconds, and the whole run has 5 minutes. If it ends with
     `no button press arrived` after the passkey was written, factory-reset the device and start over.

   Add a `provisioning_status` text sensor to follow the same steps in Home Assistant
   instead of in the log. If a step is not completed in time the run stops with a single
   `PROVISIONING ABORTED` block saying where it stopped and what to do — nothing is left
   half-applied, and the button can be pressed again straight away.

   `passkey` (the new PIN to write) must differ from `ble_passkey` (the one the device
   uses right now, 288466 from the factory). Writing the current value back is accepted
   but changes nothing, and the device never switches to encrypted advertising — the
   component rejects that combination at config time.

   The bridge then waits out the reboot, reads characteristic
   `eb0fb41b-af4b-4724-a6f9-974f55aba81a` and stores the key in flash. The log
   does not show it; [Showing the key](encryption.md#showing-the-key) says how to see it.

   **Nothing has to be copied back into the YAML.** Both the key and the passkey the device
   now expects are kept in flash and reloaded at boot. Paste the key in anyway if you want
   it to survive re-flashing the ESP — that wipes the stored copies with everything else. See
   [Keeping the key, and getting it again](encryption.md#keeping-the-key-and-getting-it-again).
   `ble_passkey` is only needed to *override* what was remembered, for instance after
   resetting the device by hand or letting the Shelly app issue a different passkey.
2. **Shelly BLE Debug App.** The key shows up in the provisioning merge JSON.
3. **Factory reset** and run unencrypted.

Without the right key nothing is published and the `mic_failures` sensor counts up — that is
the signal that the configured `encryption_key` does not belong to this device.
