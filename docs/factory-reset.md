# Factory reset: back to the original state

[← Back to the README](../README.md)

Pairing changes two things on a device: it writes a new passkey, and most models then create an encryption key.
Settings you change through the bridge are stored on the device too. **None of this is permanent:** a factory reset erases
the pairing keys and restores the default settings, see the
[Shelly documentation](https://shelly-api-docs.shelly.cloud/docs-ble/common), and the device uses its factory passkey
again. It can then be paired like a new one, with the bridge or with the Shelly app. The bridge does not change the
firmware of the device.

**For most models: take the battery out, put it back in, then hold the button for 30 seconds.** On those models the
reset only works shortly after the battery was inserted.

| Device | How | Sign that it worked | Source |
|---|---|---|---|
| Button1 | Re-insert the battery, hold the button for 30 s | not documented | [Shelly](https://www.shelly.com/blogs/documentation/shellyblu-button1) |
| Button Tough 1 | Re-insert the battery, hold the button for 30 s | not documented; the ZB version plays a melody: release then, holding on cancels the reset | [Shelly](https://www.shelly.com/blogs/documentation/shelly-blu-button-tough-1), [ZB version](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/button1_ZB) |
| Door/Window | Re-insert the battery, hold the button for 30 s | not documented | [Shelly](https://www.shelly.com/blogs/documentation/shellyblu-door-window) |
| Door/Window Outdoor ZB, Mini ZB | Hold the button for 30 s (documented for the sibling SBDW-103C) | the LED turns on | [Shelly](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/dw_ZB) |
| H&T ZB | Re-insert the battery, hold the button for 30 s | one long LED flash | [Shelly](https://www.shelly.com/blogs/documentation/shelly-blu-h-t-zb) |
| Motion ZB | Hold the button for 30 s | the red LED turns on | [Shelly](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/BluMotionZB) |
| RC Button 4 | Re-insert the battery, hold any button for 30 s | not documented | [Shelly](https://www.shelly.com/blogs/documentation/shelly-blu-rc-button-4) |
| Wall Switch 4 | Re-insert the battery, within 3 minutes hold any button for 30 s | LED turns on | [Shelly](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/button22_ZB) |
| Remote Control ZB | Hold the left or right button for 30 s | all LEDs flash twice | [Shelly](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/blu_remote) |
| TRV V1 | Hold the button next to the battery cover for more than 30 s | not documented | [Shelly](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/trv) |

The steps come from Shelly's documentation; not every one was tried by this project.

## From Home Assistant

Every model except the TRV has an optional `factory_reset_button`. In the packages it is commented out, because it
cannot be undone. The bridge then also forgets the passkey it remembered for the device.

## Using the device with the bridge again

The bridge keeps the old key and ignores the unencrypted advertisements of a device that was reset, until you pair
it again:

1. Remove `encryption_key:` from the device's YAML if you set it there. It would win over the new key.
2. Pair the device, see [Pairing and provisioning](pairing.md). This creates a new key.
3. Give the new key to Home Assistant's BTHome integration if you use it.

If pairing fails after a reset by hand and the log says `passkey_entry source=last provisioning`, the bridge tried the
old passkey. Set `ble_passkey:` to the model's factory PIN, pair again, then remove the line:

| Model | Factory PIN |
|---|---|
| Button1, Button Tough 1, Remote Control ZB | 526527 |
| Door/Window | 288466 |
| Door/Window Outdoor ZB | 33645 |
| Door/Window Mini ZB | 854519 |
| H&T ZB | 388953 |
| Motion ZB | 858990 |
| RC Button 4 | 521241 |
| Wall Switch 4 | 91797 |
