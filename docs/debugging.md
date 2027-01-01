# Debugging Bluetooth problems: the HCI log

[← Back to the README](../README.md)

When a device behaves differently on the bridge than in the official app, the log of the bridge shows the result
(an error code) but not what was sent on the way. The HCI log shows it: every command, event and data packet between
the Bluetooth host and the controller, in both directions. That is the same kind of record an Android phone writes
(`btsnoop_hci.log`), so the two can be compared packet by packet.

> **The log contains secrets.** It records the traffic before Bluetooth encrypts it. After `wifi_setup` that includes
> the **Wi-Fi name and password**, readable by anyone who converts the hex, and other calls can carry PINs and keys. The
> converted btsnoop file contains the same. Use a throwaway Wi-Fi password for the recording, or change the password
> afterwards, and do not post either file in an issue unless you have checked it.

## Switch it on

Build the firmware with the ESP-IDF option `CONFIG_BT_HCI_LOG_DEBUG_EN`. `examples/debug_hci_log.yaml` is the
Wi-Fi setup example with it; for your own configuration add

```yaml
esp32:
  framework:
    sdkconfig_options:
      CONFIG_BT_HCI_LOG_DEBUG_EN: "y"
      CONFIG_BT_HCI_LOG_DATA_BUFFER_SIZE: "16"   # KiB of text (hex), about 4 KiB of HCI traffic
      CONFIG_BT_HCI_LOG_ADV_BUFFER_SIZE: "1"     # advertisements have their own buffer; not needed here
```

The cost is the ring buffer in RAM and a pause of a second or two in the main loop when the log is printed, so use
it for a test and take it out again.

## What the bridge does with it

After every `rpc_call` / `wifi_setup` job, successful or not, the bridge prints the recorded traffic to the log:

```
[hcilog] ---- HCI log begin (5230 bytes) ----
[hcilog] 00 C:...
[hcilog] ---- HCI log end ----
```

The ring buffer holds the last few kilobytes, so run the call soon after the boot or the last busy phase. The
advertisements of other devices do not take space in it.

## Turn it into a file you can read

Save the log of the run (`esphome logs ... > bridge.log`) and convert it:

```powershell
python tools/hcilog_to_btsnoop.py bridge.log bridge.btsnoop
```

The result opens in Wireshark (filter `btatt` shows the GATT traffic). A btsnoop file from a phone, for example the
Shelly app's, opens the same way, so the order and the timing of the two can be put side by side.
