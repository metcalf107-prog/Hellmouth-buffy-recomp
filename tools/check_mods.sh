#!/bin/bash
# The pak rebuild behind mods (src/game/mods.h), without a window or a game: tools/mods_check.cpp built here (clang++, no
# libraries) and run over a made up pak, and over any real paks given (the disc's pak/*.pak, unpacked with
# tools/hellmouth_pak.py or copied off the disc). Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_mods.sh [file.pak ...]
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/mods"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
"${CXX:-clang++}" -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/src" "$REPO/tools/mods_check.cpp" -o "$O/mods_check" || { echo "FAIL  mods_check does not compile"; exit 1; }
"$O/mods_check" "$@"
