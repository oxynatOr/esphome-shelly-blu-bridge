#!/bin/sh
# Build + run the H&T BtHomeParser host test (public vectors only, no private capture needed).
set -eu

here=$(cd "$(dirname "$0")" && pwd)

echo "== building =="
g++ -std=c++17 -Wall -Wextra -I "$here/../stubs" -o "$here/test_bthome_ht" "$here/test_bthome_ht.cpp"

echo "== running =="
"$here/test_bthome_ht"
