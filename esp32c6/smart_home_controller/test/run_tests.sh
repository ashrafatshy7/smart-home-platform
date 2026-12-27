#!/bin/sh
# Builds and runs the host unit tests:
#   RF protocol/decoder, shutter position model, configuration, the simulated board
#   (devices of the sketch, buttons, controller, relays, power cuts), crypto / identity /
#   local protocol (shared vectors), STOP gesture + debounce, Wi-Fi provisioning
#   state machine, LED patterns + paired-app registry, cloud sync building blocks,
#   joining an account and cloud commands, and the firmware with only some of its parts.
# ARDUINOJSON_DIR can point to the ArduinoJson library (default: the Arduino sketchbook).
set -e
cd "$(dirname "$0")/.."
OUT="${TMPDIR:-/tmp}/smart_home_controller_tests"
AJ="${ARDUINOJSON_DIR:-$HOME/Documents/Arduino/libraries/ArduinoJson}/src"
mkdir -p "$OUT"
FLAGS="-std=c++17 -O2 -Wall -Wextra -Werror"

# All at the same time; wait_builds stops the script when one of them failed.
PIDS=""
build() { c++ "$@" & PIDS="$PIDS $!"; }
wait_builds() { for p in $PIDS; do wait "$p"; done; }

build $FLAGS test/aok_protocol_test.cpp src/rf/AokProtocol.cpp src/core/Hex.cpp -o "$OUT/aok_protocol_test"
build $FLAGS test/shutter_test.cpp src/shutter/ShutterModel.cpp -o "$OUT/shutter_test"
build $FLAGS -Wno-unused-parameter -Itest/shim -I"$AJ" test/config_test.cpp src/config/ConfigStore.cpp src/config/WiringStore.cpp \
  src/config/Defaults.cpp src/config/PinRules.cpp src/core/Types.cpp src/core/Hex.cpp src/core/LogLevel.cpp \
  src/rf/AokProtocol.cpp src/net/HaEntities.cpp src/device/Device.cpp src/device/Channel.cpp -o "$OUT/config_test"
build $FLAGS -Wno-unused-parameter -Itest/shim -I"$AJ" test/board_test.cpp src/shutter/ShutterController.cpp src/shutter/ShutterButtons.cpp src/rf/RemoteControl.cpp \
  src/shutter/RelayMotorDriver.cpp src/shutter/Shutter.cpp src/shutter/ShutterModel.cpp src/light/Light.cpp src/device/Device.cpp src/device/Channel.cpp \
  src/input/ButtonManager.cpp src/input/StopGesture.cpp \
  src/config/ConfigStore.cpp src/config/WiringStore.cpp src/config/Defaults.cpp src/config/PinRules.cpp \
  src/core/Types.cpp src/core/Hex.cpp src/core/LogLevel.cpp src/rf/AokProtocol.cpp -o "$OUT/board_test"
build $FLAGS test/crypto_test.cpp src/core/Sha256.cpp src/identity/SetupCode.cpp src/net/LocalProtocol.cpp \
  -o "$OUT/crypto_test"
build $FLAGS -Wno-unused-parameter -Itest/shim test/migration_test.cpp src/core/NvsMigration.cpp -o "$OUT/migration_test"
build $FLAGS test/gesture_test.cpp src/input/StopGesture.cpp -o "$OUT/gesture_test"
build $FLAGS test/provisioning_test.cpp src/net/ProvisioningFsm.cpp -o "$OUT/provisioning_test"
build $FLAGS -Wno-unused-parameter -Itest/shim test/misc_test.cpp src/ui/LedPattern.cpp src/identity/ClientRegistry.cpp \
  src/core/LogLevel.cpp -o "$OUT/misc_test"
build $FLAGS -I"$AJ" test/sync_test.cpp src/sync/SyncCore.cpp src/device/Channel.cpp src/core/Types.cpp -o "$OUT/sync_test"
build $FLAGS -I"$AJ" test/cloud_test.cpp src/cloud/CloudProtocol.cpp src/device/JsonCommand.cpp src/core/Sha256.cpp \
  src/core/Types.cpp -o "$OUT/cloud_test"
# Every choice of parts in Features.h: shutters, remotes, lights. -Wundef: a file that asks
# for a part without including Features.h would silently leave it out.
for parts in "1 1 1" "1 1 0" "1 0 1" "1 0 0" "0 0 1"; do
  set -- $parts
  build $FLAGS -Wundef -Wno-unused-parameter -DSC_SHUTTERS=$1 -DSC_REMOTES=$2 -DSC_LIGHTS=$3 -Itest/shim -isystem "$AJ" \
    test/parts_test.cpp src/shutter/*.cpp src/light/*.cpp src/rf/AokProtocol.cpp src/rf/RemoteControl.cpp src/device/*.cpp \
    src/input/*.cpp src/config/*.cpp src/core/Types.cpp src/core/Hex.cpp src/core/LogLevel.cpp src/net/HaEntities.cpp \
    -o "$OUT/parts_test_$1$2$3"
done
wait_builds

echo "== RF protocol =="
"$OUT/aok_protocol_test"
echo
echo "== Shutter =="
"$OUT/shutter_test"
echo
echo "== Configuration =="
"$OUT/config_test"
echo
echo "== Board: buttons, relays, positions =="
"$OUT/board_test"
echo
echo "== Moving firmware 2.x data =="
"$OUT/migration_test"
echo
echo "== Crypto, identity, local protocol =="
"$OUT/crypto_test"
echo
echo "== STOP gesture =="
"$OUT/gesture_test"
echo
echo "== Provisioning state machine =="
"$OUT/provisioning_test"
echo
echo "== LED patterns, paired apps =="
"$OUT/misc_test"
echo
echo "== Cloud sync =="
"$OUT/sync_test"
echo
echo "== Cloud account and commands =="
"$OUT/cloud_test"
echo
echo "== Only some of the parts =="
for t in 111 110 101 100 001; do "$OUT/parts_test_$t"; done
