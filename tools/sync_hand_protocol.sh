#!/bin/sh
# Copies the shared ESP-NOW message format into every sketch that uses it.
# Run after editing ESP32/hand_link_protocol.h (Arduino can't include files
# from outside the sketch folder).
cd "$(dirname "$0")/.." || exit 1
for d in HandUnit/HandUnit ESP32/HandReceiverTest; do
  cp ESP32/hand_link_protocol.h "$d/hand_link_protocol.h" && echo "updated $d/hand_link_protocol.h"
done
