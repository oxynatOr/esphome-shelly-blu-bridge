#!/bin/sh
# Runs inside the ESPHome image, from the repository copy docker/run-checks.sh makes. Checks which passkey a device
# ends up with: a ble_passkey equal to the inherited passkey is rejected, and the device packages do not override the
# passkey of the bridge.
set -u

cd "$(dirname "$0")"
cp ../../examples/secrets.yaml secrets.yaml
failed=0

# write_yaml <bridge passkey or ""> <extra lines of the H&T block>
write_yaml() {
  cat > case.yaml <<YAML
substitutions:
  devicename: "shelly-blu-passkeys"
  friendly_name: Shelly BLU Passkeys
  timezone: Europe/Berlin
external_components:
  - source: { type: local, path: ../../components }
packages:
  board: !include ../../boards/esp32-c5-devkitc1.yaml
  base: !include ../../packages/base.yaml
  time: !include ../../packages/time.yaml
  rc4: !include { file: ../../packages/rc_button_4.yaml, vars: { slug: rc4, name: RC4, mac: "AA:BB:CC:00:00:01" } }
  ws4: !include { file: ../../packages/wall_switch_4.yaml, vars: { slug: ws4, name: WS4, mac: "AA:BB:CC:00:00:02" } }
  zb: !include { file: ../../packages/remote_control_zb.yaml, vars: { slug: zb, name: ZB, mac: "AA:BB:CC:00:00:03" } }
  mo: !include { file: ../../packages/motion.yaml, vars: { slug: mo, name: MO, mac: "AA:BB:CC:00:00:05" } }
  dwz: !include { file: ../../packages/door_window_zb.yaml, vars: { slug: dwz, name: DWZ, mac: "AA:BB:CC:00:00:06" } }
shelly_blu_bridge:
  id: ble_bridge
  pair_button: { id: shelly_blu_pair_button, name: "Pair" }
$( [ -n "$1" ] && echo "  passkey: $1" )
shelly_blu_ht:
  - id: ht
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:04"
$2
YAML
}

expect() {  # ok|rejected, what
  esphome config case.yaml > out.txt 2>&1
  rc=$?
  if [ "$1" = ok ] && [ "$rc" != 0 ]; then
    echo "FAIL $2: should be valid"; tail -n 20 out.txt; failed=1
  elif [ "$1" = rejected ] && { [ "$rc" = 0 ] || ! grep -q "Provisioning would change nothing" out.txt; }; then
    echo "FAIL $2: should be rejected for the passkey"; tail -n 20 out.txt; failed=1
  else
    echo "ok   $2"
  fi
}

write_yaml "" "    ble_passkey: 123456";                              expect rejected "ble_passkey = default passkey"
write_yaml 654987 "    ble_passkey: 654987";                          expect rejected "ble_passkey = passkey of the bridge"
sed -i "s/^shelly_blu_ht:/shelly_blu_motion:/" case.yaml;             expect rejected "the same on the Motion ZB"
sed -i "s/^shelly_blu_motion:/shelly_blu_door_window_zb:/" case.yaml;  expect rejected "the same on the Door/Window ZB"
write_yaml 654987 "    ble_passkey: 123456";                          expect ok "the default does not count when the bridge has a passkey"
printf '%s\n' "    ble_passkey: 123456" "    passkey: 654321" > extra.txt
write_yaml "" "$(cat extra.txt)";                                     expect ok "a passkey of its own"
write_yaml 654987 "";                                                 expect ok "bridge passkey only"

# The generated code of the last case: every device writes the passkey of the bridge.
ESPHOME_DATA_DIR=/tmp/passkeys-gen esphome compile --only-generate case.yaml > out.txt 2>&1 ||
  { echo "FAIL code generation"; tail -n 20 out.txt; failed=1; }
main=$(find /tmp/passkeys-gen -name main.cpp 2>/dev/null | head -n 1)
[ -n "$main" ] || exit 1
for id in dwz ht mo rc4 ws4 zb; do
  if grep -q "$id->set_passkey(654987)" "$main"; then
    echo "ok   $id inherits the passkey of the bridge"
  else
    echo "FAIL $id does not inherit the passkey of the bridge"; grep "$id->set_passkey" "$main"; failed=1
  fi
done
exit $failed
