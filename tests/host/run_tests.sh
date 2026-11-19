#!/bin/sh
# Build and run the host test of the pure parts (UUID tables, base64url, RPC frame, NVS record, text helpers).
# Needs only a C++17 compiler; no ESPHome, no ESP-IDF.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
src="$here/../../components/shelly_blu_bridge"

echo "== building =="
g++ -std=c++17 -Wall -Wextra -o "$here/test_pure" "$here/test_pure.cpp" "$src/common_format.cpp"

echo "== running =="
"$here/test_pure"
