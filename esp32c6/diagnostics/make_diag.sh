#!/usr/bin/env bash
# Builds the sketch folder diagnostics/shutter_controller_diag/: an exact copy of
# ../shutter_controller plus diag_monitor.cpp. The original is only read.
set -euo pipefail
cd "$(dirname "$0")"
out=shutter_controller_diag
mkdir -p "$out"
cp -R ../shutter_controller/src ../shutter_controller/partitions.csv "$out"/
cp ../shutter_controller/shutter_controller.ino "$out/$out.ino"
cp diag_monitor.cpp "$out"/
echo "Ready: $(pwd)/$out"
