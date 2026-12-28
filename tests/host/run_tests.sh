#!/bin/sh
# Build and run the host tests that need no ESPHome and no ESP-IDF:
#   test_pure          UUID tables, base64url, RPC frame, NVS record, text helpers
#   test_factory_reset the remembered passkey survives until the device took the reset
#   test_provisioning  ProvisioningTask against a fake link and fake timers
#   test_pairing       PairingCoordinator: the global window, the winner, unknown devices, the model table
#   test_tasks         the switch and sample tasks: entities are published in loop(), not in a BLE callback
#   test_connection    ConnectionManager: the ways out of a disconnect, connecting when heard, against a fake NimBLE
# Needs only a C++17 compiler.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
src="$here/../../components/shelly_blu_bridge"
inc="-I $here/stubs"
flags="-std=c++17 -Wall -Wextra"

echo "== building =="
g++ $flags $inc -o "$here/test_pure" "$here/test_pure.cpp" "$src/common_format.cpp"
g++ $flags $inc -o "$here/test_factory_reset" "$here/test_factory_reset.cpp" "$src/shelly_blu_basic_tasks.cpp" "$src/shelly_blu_provisioning_task.cpp" "$src/common_format.cpp"
g++ $flags $inc -o "$here/test_provisioning" "$here/test_provisioning.cpp" "$src/shelly_blu_provisioning_task.cpp" "$src/common_format.cpp"
g++ $flags $inc -o "$here/test_pairing" "$here/test_pairing.cpp" "$src/pairing_coordinator.cpp" "$src/common_format.cpp"
g++ $flags $inc -o "$here/test_tasks" "$here/test_tasks.cpp" "$src/shelly_blu_provisioning_task.cpp" "$src/shelly_blu_switch_tasks.cpp" "$src/shelly_blu_basic_tasks.cpp" "$src/common_format.cpp"
g++ $flags $inc -o "$here/test_connection" "$here/test_connection.cpp" "$src/connection_manager.cpp" "$src/common_format.cpp"

echo "== running =="
"$here/test_pure"
"$here/test_factory_reset"
"$here/test_provisioning"
"$here/test_pairing"
"$here/test_tasks"
"$here/test_connection"
