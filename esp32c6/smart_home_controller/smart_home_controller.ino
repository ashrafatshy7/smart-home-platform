// ESP32-C6 Smart Home controller: roller shutters (two relays per motor) and lights (one
// relay each), any number and mix of them. Control comes from the Smart Home app
// (authenticated local API), Home Assistant (MQTT discovery, optional), push buttons and
// the original remotes of the shutters (heard by a 433 MHz receiver).
//
// Wi-Fi: hold the pairing buttons (the Pairing line below) 5 s and release for EZ mode
// (ESPTouch V2), or hold 10 s for AP mode (protected access point "SmartHome-C6-XXXX");
// the app does the rest. All settings are made at runtime and stored in flash: see
// README.md and ../docs/.
//
// Arduino IDE: board "ESP32C6 Dev Module", USB CDC On Boot: Enabled,
// Flash Size: 8MB, Partition Scheme: "Custom" (this folder's partitions.csv).
// The first 3.x upload onto a 2.x board must be done over USB (README.md).

#include "Features.h"
#include "src/app/App.h"
#include "src/input/Pairing.h"
#include "src/light/Light.h"
#include "src/shutter/Shutter.h"

using sc::Pairing;
#if SC_SHUTTERS
using sc::Buttons;
using sc::Relays;
using sc::Shutter;
#endif
#if SC_LIGHTS
using sc::Button;
using sc::Light;
using sc::Relay;
#endif

// Everything that is connected to this board. One line adds a device, nothing else has
// to be changed; the user gives it a name in the app.
//
// Features.h (next to this file) chooses what is compiled: shutters, the receiver of their
// remotes, lights. A board with only lights has no code for shutters, and the other way round.
//
// The order of the lines is the order everywhere: in the app, on the server, in the serial
// monitor. Shutter, light, shutter here is shutter, light, shutter there.
//
//   Shutter shutter1(1, Relays{0, 1}, Buttons{18, 19, 20});
//     number    1 to 22, each one once, also between shutters and lights. It is the identity
//               of the device (position, settings, app): keep it when you add, move or remove
//               lines. It does not have to follow the order.
//     Relays    GPIO of the UP relay, GPIO of the DOWN relay
//     Buttons   GPIO of UP, STOP, DOWN; can be left out for a shutter without buttons.
//               Only two, Buttons{21, 23}: UP and DOWN without STOP. The same button again
//               stops, the other one reverses; it starts to move when the button is released.
//
//   Light light1(3, Relay{3}, Button{6});
//     number    as above
//     Relay     GPIO of the relay
//     Button    GPIO of a push button that switches the light on and off; can be left out
//
// HIGH switches every relay on: use high-level trigger relay modules only. Which pins can be
// used: README.md.
static Shutter shutter1(1, Relays{0, 1}, Buttons{18, 19, 20});
static Light light1(3, Relay{7}, Button{6});
static Shutter shutter2(2, Relays{10, 11}, Buttons{21, 23});

// The buttons that start the Wi-Fi setup of this board: one GPIO, or two that are held
// together. A STOP button from above (it stays a normal STOP), or a button of its own to
// GND. UP and DOWN only as a pair, of a shutter without STOP: it does not move while both
// are held. Examples:
//
//   Pairing pairing(19, 22);   two buttons together, for example the STOP buttons of two shutters
//   Pairing pairing(19);       one button, for example on a board with one shutter
//   Pairing pairing(21, 23);   UP and DOWN of a shutter with Buttons{21, 23}
//   Pairing pairing(9);        the BOOT button: 5 s = EZ mode, 10 s = still the factory reset
static Pairing pairing(21, 23);

static sc::App app;

void setup() { app.setup(); }

void loop() { app.loop(); }
