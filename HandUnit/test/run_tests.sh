#!/bin/sh
# PC tests of the hand unit and the console receiver. Needs only g++.
#   cd HandUnit/test && ./run_tests.sh
set -e
cd "$(dirname "$0")"
ROOT=../..
fail=0
for c in $ROOT/HandUnit/HandUnit/hand_link_protocol.h $ROOT/ESP32/HandReceiverTest/hand_link_protocol.h; do
  if ! cmp -s $ROOT/ESP32/hand_link_protocol.h "$c"; then
    echo "FAIL: $c differs from ESP32/hand_link_protocol.h (run tools/sync_hand_protocol.sh)"; fail=1
  fi
done
mkdir -p build
g++ -std=c++14 -Wall -Wextra -O1 -o build/test_logic test_logic.cpp
g++ -std=c++14 -Wall -Wextra -O1 -Istubs -o build/test_link_sim test_link_sim.cpp
./build/test_logic || fail=1
echo
./build/test_link_sim || fail=1
echo
[ $fail -eq 0 ] && echo "==== ALL PASSED ====" || { echo "==== SOME TESTS FAILED ===="; exit 1; }
