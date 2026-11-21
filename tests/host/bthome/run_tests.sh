#!/bin/sh
# Regenerate the vectors and build + run the BtHomeParser host test (Linux / Docker).
# Same job as run_tests.ps1; the parser needs no ESPHome or ESP-IDF headers, tests/host/stubs
# provides the few it includes.
set -eu

here=$(cd "$(dirname "$0")" && pwd)

echo "== generating vectors =="
python3 "$here/gen_vectors.py"

echo "== building =="
g++ -std=c++17 -Wall -Wextra -I "$here/../stubs" -o "$here/test_bthome_sbdw" "$here/test_bthome_sbdw.cpp"

echo "== running =="
"$here/test_bthome_sbdw"
