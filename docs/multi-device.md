# Several devices on one bridge

[← Back to the README](../README.md)

One ESP32 serves any number of devices: include one package block per device, each with its
own `slug`, `name` and `mac`, as in [`examples/multi_device.yaml`](../examples/multi_device.yaml)
or, with every package at once, [`examples/demo.yaml`](../examples/demo.yaml).

## One Home Assistant device per Shelly device

Every device package registers its Shelly device as an ESPHome
[sub-device](https://esphome.io/components/esphome/#sub-devices) with the id `<slug>_device`,
named after `name`, and puts all of its entities on it. Home Assistant then lists "Office Window"
as a device of its own, with the entities "Window", "Battery", "Brightness" and so on, instead of
a long list on the bridge's device. Entity names do not repeat the device name.

**Upgrading from a version without sub-devices:** the entities move to the new device and get new
names, so Home Assistant treats them as new entities with new entity IDs. The old ones stay behind
as unavailable and can be removed; automations that use them need the new IDs.

## More than 10 paired devices

`packages/base.yaml` has room for 10 paired devices (bonds). The bridge refuses the next one, so that no existing pairing is
lost: the log then says `BLE bond store full`. Raise the limit in your node before you pair more:

```yaml
esp32:
  framework:
    sdkconfig_options:
      CONFIG_BT_NIMBLE_MAX_BONDS: "16"
```

The devices that are already paired stay paired. At boot, the line `bond_list: total=… capacity=…` shows how many places are
taken.

## Areas

Each sub-device can sit in a Home Assistant area. Declare the areas once under `esphome: areas:`,
then either set one for all devices or pick one per device with `area:` in the package's `vars:`:

```yaml
substitutions:
  area: free_shelly              # default for every device package

esphome:
  areas:
    - id: free_shelly
      name: "Free Shelly!"
    - id: hallway
      name: "Hallway"

packages:
  office_window: !include
    file: packages/door_window.yaml
    vars:
      slug: office_window
      name: Office Window
      mac: "AA:BB:CC:00:00:02"   # gets the default area, free_shelly

  hall_button: !include
    file: packages/button1.yaml
    vars:
      slug: hall_button
      name: Hall Button
      mac: "AA:BB:CC:00:00:05"
      area: hallway              # this one overrides it
```

Without either, a device goes into the area "Shelly BLU", which `packages/base.yaml` declares as
the default. This needs the base package; a node that brings its own base has to declare an area
with the id `shelly_blu` or set `area:` itself.

## Writing the component blocks yourself

The device components accept `device_id:` on every entity. Declare the sub-device and put the
`device_id` on each entity of that device:

```yaml
esphome:
  devices:
    - id: office_window_device
      name: "Office Window"
      area_id: free_shelly       # optional, an id from esphome: areas:
      relation: child

shelly_blu_door_window:
  - id: office_window
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:02"
    window:
      name: "Window"
      device_id: office_window_device
    battery:
      name: "Battery"
      device_id: office_window_device
```
