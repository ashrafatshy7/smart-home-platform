#!/usr/bin/env bash
# Builds the sketch folder diagnostics/shutter_controller_diag/: an exact copy of
# ../smart_home_controller plus diag_monitor.cpp. The original is only read.
set -euo pipefail
cd "$(dirname "$0")"
out=shutter_controller_diag
mkdir -p "$out"
cp -R ../smart_home_controller/src ../smart_home_controller/partitions.csv ../smart_home_controller/Features.h "$out"/
cp ../smart_home_controller/smart_home_controller.ino "$out/$out.ino"
cp diag_monitor.cpp "$out"/
echo "Ready: $(pwd)/$out"
