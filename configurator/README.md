# Configurator

A local web page that defines what one ESP32-C6 controller has, and then compiles and uploads its firmware over USB: shutters and lights and their order, pins, the 433 MHz receiver of the remotes, and the pairing buttons. Only the code the board needs is compiled (`Features.h`).

## Run

Needs Node 22 or newer, and `arduino-cli` with the esp32 core 4.0.0 and ArduinoJson 7. There are no npm packages to install.

```bash
npm start
```

Open http://localhost:4400. Connect the board to its **USB** socket (not UART). It appears by itself, with the same device ID as in the app (`C6-…`).

## Where the firmware comes from

From `../esp32c6/smart_home_controller`, read again at every build, so a change there is in the next compilation. Nothing in that folder is changed. The build works on a fresh copy in `.build/`, where only two things differ: the device and pairing lines in the `.ino`, and the switches in `Features.h`.

What this app knows by itself, in `public/model.js`, has to follow when the firmware changes:

- the form of the lines (`Shutter`, `Light`, `Pairing`). A new kind of device, or a new value in a line, needs a change here too.
- the pin rules. A test compares them with `PinRules.cpp`.

A running board gets a change only with a new upload.

## Good to know

- `boards/<device ID>.json` keeps the configuration of each board, and what was uploaded to it last. The page cannot read the lines from a board. Commit these files to keep them.
- The number of a device is its identity (position, settings, names). Change the order freely, and leave the number. A new device does not get a number that was in the last upload.
- The upload goes to the board with the chosen device ID, whatever its port is. It stops if that board is not connected.
- The server listens on this computer only.

## Files

| File | What it does |
|---|---|
| `public/model.js` | rules, checks and generated lines; used by the page and by the server |
| `public/app.js` | the page |
| `lib/build.js` | copy of the sketch, compile, upload |
| `lib/boards.js` | boards on USB, saved configurations |
| `lib/app.js` | the web server |

Tests: `npm test` (needs a C++ compiler for the comparison with `PinRules.cpp`).
