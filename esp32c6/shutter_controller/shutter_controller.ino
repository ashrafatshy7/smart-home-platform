// ESP32-C6 controller for roller shutters.
// Two relays per motor; control comes from the Smart Home app (authenticated
// local API), Home Assistant (MQTT discovery, optional), push buttons and the
// original remotes (heard by a 433 MHz receiver).
//
// Wi-Fi: hold both STOP buttons 5 s and release for EZ mode (ESPTouch V2), or
// hold 10 s for AP mode (protected access point "SmartHome-C6-XXXX"); the app
// does the rest. All settings are made at runtime and stored in flash: see
// README.md and ../docs/. The sketch itself only starts the application.
//
// Arduino IDE: board "ESP32C6 Dev Module", USB CDC On Boot: Enabled,
// Flash Size: 8MB, Partition Scheme: "Custom" (this folder's partitions.csv).
// The first 3.x upload onto a 2.x board must be done over USB (README.md).

#include "src/app/App.h"

static sc::App app;

void setup() { app.setup(); }

void loop() { app.loop(); }
