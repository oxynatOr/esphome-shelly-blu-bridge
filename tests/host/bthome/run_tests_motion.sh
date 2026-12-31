#!/bin/sh
# Build + run the Motion ZB host test (public vectors only, no private capture needed).
set -eu

here=$(cd "$(dirname "$0")" && pwd)

echo "== building =="
g++ -std=c++17 -Wall -Wextra -I "$here/../stubs" -o "$here/test_bthome_motion" "$here/test_bthome_motion.cpp"

echo "== running =="
"$here/test_bthome_motion"
