# Smart Home controller firmware (ESP32-C6)

Controls **roller shutters** and **lights**, any number and mix of them: only shutters, only lights, or both on one board.

- A shutter has **two relays per motor**. Its position is estimated from its **travel time up and down, set in seconds**.
- A light has **one relay**, and a push button that switches it on and off if you want one.

You can control them from:

- **The Smart Home app** (`../app`): local, authenticated control with live state, set up with EZ mode or AP mode. No cloud and no Home Assistant needed.
- **The cloud server** (`../../server`): the same shutters and lights from anywhere, over an encrypted connection, only for the account that owns the device.
- **Home Assistant** (development build only, optional): MQTT discovery. Each shutter appears as a `cover` with open/close/stop and a position slider, each light as a `light`, and **every setting** is an entity on the device page.
- **Push buttons**: UP / STOP / DOWN per shutter, or only UP / DOWN; one per light.
- **The original RF remotes** of the shutters: a 433 MHz receiver hears them, and a press drives the relays like a push button.

The wire protocol, identity and security design are in [`../docs/PROTOCOL.md`](../docs/PROTOCOL.md).

Only the list of shutters and lights and the pairing buttons are in the code: one line for each shutter ([below](#adding-a-shutter)) or light ([below](#adding-a-light)) and one for the pairing buttons ([below](#the-pairing-buttons)), in `smart_home_controller.ino`. Every pin, time, code and network setting is a runtime setting stored in flash; the pins in those lines and the values in `src/config/Defaults.cpp` are only the factory settings.

Where each setting lives:

| What | Where |
|---|---|
| Home Wi-Fi | the **app** (EZ mode or AP mode), or the **setup page** at `http://192.168.4.1/` while AP mode is on |
| MQTT broker (optional) | the setup page, the app's device settings, or the serial console |
| Names, travel times, LED brightness, paired phones | the **app** (device settings) or Home Assistant |
| Everything else | **Home Assistant**: Settings → Devices & services → MQTT → the controller, or the serial console |

## Two builds: development and production

One switch, `SC_PRODUCTION` in `src/core/Build.h`:

| | Development (`0`, the default) | Production (`1`, for devices you sell) |
|---|---|---|
| Server | the development address in `src/cloud/CloudServer.h`; empty = cloud off | the production address in the same file; does not compile without it |
| Home Assistant | available | not in the firmware |
| Firmware upload over Wi-Fi (ArduinoOTA) | available | not in the firmware |

Only the address of the Express server is written there; the server tells the device where the MQTT broker is. Both builds only use encrypted connections (https, mqtts) and check the certificates against the public authorities.

## Only what the board needs: Features.h

`Features.h`, next to the sketch, chooses what is compiled:

| Switch | What it adds |
|---|---|
| `SC_SHUTTERS` | shutters: relays, position, travel times, their buttons |
| `SC_REMOTES` | the 433 MHz receiver, the original remotes and learning them; only together with `SC_SHUTTERS` |
| `SC_LIGHTS` | lights |

A part that is `0` is not in the firmware: no code, settings, commands or Home Assistant entities. Wi-Fi, the app, the cloud, MQTT, the pairing buttons and updates are always there. A `Shutter` or `Light` line of a part that is `0` does not compile (*does not name a type*).

The web page in [`configurator/`](../../configurator/README.md) sets these switches and the device lines for each board, compiles and uploads, without changing this folder.

- Without the receiver, GPIO 2 is free for something else.
- **Uploading a firmware with fewer parts forgets the settings of the others** at the next change of a setting: names, travel times, learned remotes. Saved shutter positions are cleared at the first start without shutters. A later firmware with the part starts from the factory values, and the receiver is on GPIO 2 again.
- **Home Assistant over MQTT** keeps the entities of a part that was there before. Delete the controller's device in Home Assistant once and restart the controller: it comes back with the right ones.

Sizes (3.6.0): everything 1.74 MB, shutters without remotes 1.71 MB, only lights 1.68 MB. Most of a firmware is Wi-Fi and encryption.

## Build and upload

Arduino IDE, Espressif **esp32 core 4.0.0**, and the **ArduinoJson 7** library (already installed). No other libraries are needed: MQTT, ESPTouch V2 (`esp_smartconfig`), Espressif network provisioning and the HTTP/WebSocket server all come with the core.

| Tools menu | Value |
|---|---|
| Board | ESP32C6 Dev Module |
| USB CDC On Boot | **Enabled** |
| Flash Size | 8MB |
| Partition Scheme | **Custom** — the sketch's own `partitions.csv` is used (two 3.75 MB OTA slots, 256 KB of settings storage) |
| Port | the native "ESP32C6" USB port, e.g. `/dev/cu.usbmodem1101` |

With arduino-cli:

```bash
arduino-cli compile --upload -p /dev/cu.usbmodem1101 --fqbn "esp32:esp32:esp32c6:CDCOnBoot=cdc,FlashSize=8M,PartitionScheme=custom" smart_home_controller
```

Close the Serial Monitor before uploading. If the board stays silent afterwards, press RST.

**Upgrading a 2.x board to 3.x must be done once over USB** (the partition table changes; a network upload cannot change it). Settings, the device identity, shutter positions, remotes and paired apps are kept: on the first start, 3.x copies them from the old settings area (`nvs_legacy`) into the new one and then clears the old area (serial log: `Moved N entries from firmware 2.x`).

Flash layout (`partitions.csv`, 8 MiB). `nvs` must keep its offset and size, or the settings and the identity are lost:

| Name | Offset | Size | Purpose |
|---|---|---|---|
| nvs_legacy | 0x9000 | 20 KB | the 2.x settings area; moved once, then erased |
| otadata | 0xE000 | 8 KB | OTA slot selection |
| app0 / app1 | 0x10000 / 0x3D0000 | 3.75 MB each | OTA slots (firmware 3.2: 1.7 MB) |
| nvs | 0x790000 | 256 KB | settings, identity, positions, paired apps |
| unallocated | 0x7D0000 | 128 KB | free |
| coredump | 0x7F0000 | 64 KB | crash dumps |

In the development build, later updates can go over Wi-Fi: pick the controller's network port in the Arduino IDE (ArduinoOTA). The *Firmware upload password* entity in Home Assistant protects it.

## First start and Wi-Fi setup

Each controller has its own **device ID** (`C6-XXXXXXXX`) and **setup code** (`XXXX-XXXX-XXXX`), created once and kept in flash. Type `pairing` in the serial console (115200 baud) to show both, plus the device's AP network name and password. Write the device ID and setup code on a label for the device. Keep the setup code private: it proves ownership, and the device's AP password, AP-mode key and EZ-mode key are all derived from it.

1. Power the controller. With no Wi-Fi saved it starts **AP mode** by itself for 5 minutes (LED: slow blue blink). After that it waits for the pairing buttons (LED: short white blip every 2 s).
2. In the app: **Add device**, type the Wi-Fi name and password, then hold the pairing buttons (in the sketch as it is: UP and DOWN of shutter 2 together) for 5 s (**EZ mode**, no code needed; the app finds the device and pairs by itself). **AP mode** (10 s) is the backup: it asks for the device ID and setup code (`pairing` in the serial console). EZ mode is not encrypted (the Wi-Fi password can be decoded by someone recording the radio during setup); AP mode is.
3. The controller joins the Wi-Fi (LED: yellow, then green for 3 s), the app pairs with it, and the device appears in the app.

### The pairing buttons

One line in `smart_home_controller.ino` says which buttons start the Wi-Fi setup of this board:

```cpp
static Pairing pairing(19, 22);   // two buttons held together: for example the STOP buttons of two shutters
static Pairing pairing(19);       // one button: a board with one shutter
static Pairing pairing(21, 23);   // UP and DOWN of a shutter without a STOP button, Buttons{21, 23}: the sketch as it is
static Pairing pairing(15);       // a button of its own, to GND: for example a board without shutters
static Pairing pairing(9);        // the BOOT button of the board: nothing to connect
```

- Use **one** of these lines per board, with one GPIO or two. With two, both must be held; one of them alone does nothing.
- A STOP button stays a normal STOP. UP and DOWN are accepted only as the pair of one shutter that has no STOP button: that shutter does not move while both are held (below). Any other UP or DOWN button is refused, because holding it would move the shutter; so are the pins of the relays, the LED and the receiver. Then no button starts the setup, the log says why (fast red LED), and everything else works.
- **BOOT** (GPIO 9) is also the factory reset: 5 to 10 s is EZ mode, 10 s is the reset. AP mode opens by itself after a reset, because no Wi-Fi is saved then.
- Without the line no button starts the setup. What is left: AP mode by itself at the start while no Wi-Fi is saved, a paired app, Home Assistant, and `provision` on the serial console.
- The line has the GPIO, not "the STOP of shutter 1". When a STOP button moves to another GPIO, change this line too. `pins` in the serial console shows the pairing buttons and whether they are pressed.

| Hold the pairing button(s) | Result |
|---|---|
| less than 5 s | nothing; a STOP button just stops its shutter |
| 5 s | LED blinks fast white: **release now** for EZ mode |
| release between 5 and 10 s | **EZ mode** (ESPTouch V2) for 60 s, LED fast cyan blink |
| 10 s | **AP mode** starts at once (no need to release), LED slow blue blink (BOOT: factory reset) |
| 2 s **while EZ or AP mode is on** | the setup ends at once, without a release, and the saved network comes back (without one: it waits for the buttons, short white blip) |

- Each shutter stops as soon as its button is down; STOP always wins, and setup never moves a motor.
- The button of a light can be a pairing button as well. It still switches its light once when it is pressed.
- With a single STOP button as the pairing button, a STOP held for 5 s or longer starts the setup, and the Wi-Fi is gone until it ends (up to 6 minutes when nobody continues). Buttons and remotes keep working.
- Started by mistake? Hold the same buttons again for 2 s, and let go before 5 s: holding on starts EZ mode (5 s) or AP mode (10 s) again, as in the table.
- The buttons must be released before a new gesture can start. The timing uses `millis()` and is safe across its 49-day overflow.
- It is a **Wi-Fi reset only**: positions, travel times, names, remotes, the identity and the paired apps are kept. The previous network stays saved and is used again if setup does not finish (EZ mode falls back to AP mode once, then the old network is restored).
- After a successful setup the **pairing window** opens for 10 minutes, so a new phone can be added even when the controller already has paired phones.

### AP mode

The controller opens a **WPA2-protected** network `SmartHome-C6-XXXX`. Its password is derived from the setup code (an open network is never created). The app joins it, then uses Espressif provisioning with Security 2 (SRP6a, the setup code as proof of possession). Without the app: join the network with the *AP password* that `pairing` shows, then open `http://192.168.4.1/` for the setup page (Wi-Fi and MQTT only). The *AP mode password override* setting replaces the derived password if you need a fixed one.

### Without the app

Over USB serial (115200 baud):

```
wifi MyNetwork MyPassword
mqtt 192.168.1.10 1883 user password
provision ez | provision ap | provision stop
```

Home Assistant's **Start AP mode (Wi-Fi setup)** button does the same as `provision ap`.

### Changes from 1.x

- The open `shutters-xxxxxx` setup network is gone; AP mode uses the protected `SmartHome-C6-XXXX`.
- MQTT is optional. The controller no longer opens the setup page when Home Assistant is unreachable; it keeps retrying in the background (LED: purple blip).
- A saved Wi-Fi is never replaced automatically: when it is unreachable the controller retries with backoff (2 s doubling to 2 min) and only the pairing buttons, the app, Home Assistant or the console start setup.
- `wifi.ap_password` is now an optional override of the derived AP password.

## Adding a shutter

One line in `smart_home_controller.ino` is one shutter or one light. It adds itself to everything else: buttons, app, cloud, Home Assistant.

**The order of the lines is the order everywhere**: in the app (its cards, "all shutters"), on the server, in the state reports and in the serial console. Lines in the order shutter, light, shutter are shown as shutter, light, shutter, whatever their numbers and names are. After you change the order, upload the sketch; nothing else is needed. (Home Assistant sorts the entities on its own pages by name.)

```cpp
static Shutter shutter1(1, Relays{0, 1}, Buttons{18, 19, 20});   // relays: up, down; buttons: up, stop, down
static Shutter shutter2(2, Relays{10, 11}, Buttons{21, 22, 4});  // its DOWN button moved from GPIO 23 to 4
static Shutter shutter3(3, Relays{3, 23}, Buttons{5, 6, 7});     // the new one
```

A shutter without buttons is `Shutter shutter3(3, Relays{3, 23})`.

### Two buttons, without STOP

`Buttons{21, 23}` is UP and DOWN only:

```cpp
static Shutter shutter2(2, Relays{10, 11}, Buttons{21, 23});
static Pairing pairing(21, 23);   // optional: the same two buttons together start the Wi-Fi setup
```

| Press | The shutter stands still | It is going up | It is going down |
|---|---|---|---|
| UP | goes up | stops | stops, then goes up |
| DOWN | goes down | stops, then goes down | stops |
| both together | does not move | stops | stops |

- A press **stops at once**. A movement **starts when the button is released**, not when it is pressed. That is why both together never move the shutter, also when the second button comes seconds after the first.
- While both are held, and until both are released, nothing else moves this shutter either (app, remote, Home Assistant).
- With *long press for all* on, the other shutters start while the button is held, and this one when it is released.
- A STOP button that is set to -1 in Home Assistant gives the same behaviour after the restart.

- **The number** (1 to 22, each one once, also between shutters and lights) is the identity of the shutter: its position, settings and name go by it. Keep it when you add, move or remove lines; it does not have to follow the order. A single shutter is just one line.
- **The name** is not in the code: the user chooses it in the app.
- **New relay pins work right after the upload.** HIGH switches a relay on, always: use high-level trigger modules only (see *Wiring*), and check the relay LEDs before a motor is connected.
- Pins that were changed at runtime (Home Assistant, `set`) stay in use as long as the line in the sketch stays the same. When the line changes, the line wins.
- A line with a pin that is already used, or with a number that is used twice, is left out. The rest keeps working, and the log says why.
- **Which pins:** relays best use 0, 1, 3, 10, 11 and 18–23. Buttons can also use 4–7 and 15–17, which can change level while the chip starts (do not hold a button on 4, 5 or 15 while switching the board on). That is room for three shutters with buttons, as above.
- **Remotes:** only shutters 1 and 2 have factory remotes. Learn the others (below).

## Adding a light

A light is one line as well, wherever you want to see it:

```cpp
static Shutter shutter1(1, Relays{0, 1}, Buttons{18, 19, 20});
static Light light1(3, Relay{3}, Button{6});                     // relay, push button
static Shutter shutter2(2, Relays{10, 11}, Buttons{21, 23});
```

- `Light light1(3, Relay{3})` is a light without a button. A board can have only lights: then there is no `Shutter` line at all.
- **The button** is a push button (momentary) from the GPIO to GND: each press switches the light on or off, however long it is held. A button that is held while the board starts does nothing until it was released.
- **After a restart or a power cut the light is off.** It is never switched on by itself.
- **"All shutters"**, the remotes and a long press never touch a light.
- The number, the name and the pins work as for a shutter (above). The relay must be a high-level trigger module here too.
- **How many:** as many as there are free pins, one for each relay and one for each button. With one relay and one button each, about nine lights fit on a board without shutters, without a button about twice as many. For more, use a second board.
- A light needs a relay and wiring that are made for mains voltage and for the lamp's current, like the motors.

Every kind of device is a class that inherits from `Device` (`src/device/Device.h`). The base class keeps the list; the application, the cloud, the app at home and the state reports only use that list.

## Wiring (factory pins)

| Function | Shutter 1 | Shutter 2 |
|---|---|---|
| Relay UP | GPIO 0 | GPIO 10 |
| Relay DOWN | GPIO 1 | GPIO 11 |
| Button UP | GPIO 18 | GPIO 21 |
| Button STOP | GPIO 19 | none in the sketch as it is, `Buttons{21, 23}` (else GPIO 22) |
| Button DOWN | GPIO 20 | GPIO 23 |

| Shared | Pin |
|---|---|
| 433 MHz RF receiver DATA | GPIO 2, through a 4.7 kΩ / 10 kΩ divider |
| Status LED | GPIO 8 (built-in RGB LED) |
| Factory reset | GPIO 9 (the BOOT button): hold for 10 s. The pins are kept |

- **Receiver:** the XY-MK-5V from the **433 MHz** kit. VCC to **5V** (it outputs nothing on 3.3 V), GND to GND. Its DATA is 5 V, so it goes through a divider: DATA → 4.7 kΩ → GPIO 2, and GPIO 2 → 10 kΩ → GND. For range, solder a straight **17.3 cm** wire to its `ANT` pad. In the frequency test, remote 2 decoded on it but remote 1 decoded only on the 315 MHz receiver, so check remote 1 with this one.
- **Buttons:** one leg to the GPIO, the diagonally opposite leg to GND. No resistor is needed (internal pull-up).
- **Relays:** HIGH switches every relay on, LOW off. This is fixed: use *high-level trigger* modules only (on a module with a jumper, set it to H). To tell which you have, touch the module's IN to GND: if its relay LED lights, it is low-level trigger and must not be used. **Check this before connecting a motor:** a low-level trigger relay is on whenever the shutter is stopped.
- **Relay contacts:** mains live to COM, NO to the motor's up (or down) wire; NC stays free. Neutral and earth go straight to the motor. The motor needs separate up and down wires (a 4-wire tubular motor).
- **Interlock:** the two relays of a motor are never on together. When the motor reverses, both stay off for the *reverse delay* first. A relay is also never left on longer than the longest travel time + *end overrun* + 5 s, whatever else happens.
- The factory relay pins avoid the strapping pins (4, 5, 8, 9, 15) and the JTAG pins (4–7), which can glitch during boot. A pin change is refused when the pin is already used, used by the flash, or is the USB port (the log says why).

### Relay safety (3.3)

- The pins have a second copy in flash (`sc_hw`), which survives a factory reset and damaged settings. A board that is updated from an older version makes it by itself at the first start.
- The relays go off before every restart and firmware upload. A timer of its own switches a relay off when the main loop hangs.
- While a STOP button is held, nothing can move that shutter: no app, cloud, remote or Home Assistant. UP and DOWN together stop it until both are released.
- The reverse delay is at least 300 ms, whatever the settings say.

## Travel times and position

Per shutter, in **seconds** (decimals allowed, e.g. `24.5`), on the device page in Home Assistant:

| Entity | Meaning |
|---|---|
| *Shutter N travel time up* | full travel from closed to open |
| *Shutter N travel time down* | full travel from open to closed |
| *Shutter N end overrun* | how long the relays stay on after the computed end. The shutter really reaches its end even when the estimate is a bit short, and it re-syncs the position. |

To measure a travel time: close the shutter fully, then time a full open with a stopwatch. Do the same for closing.

The position (0 = closed, 100 = open) is estimated from these times. It is removed from flash when a movement starts and saved when it ends, so it survives a restart. A move to an intermediate position stops the motor when the computed time is reached. A full open or close always runs to the end plus the overrun. If the estimate drifts, one full open or close fixes it. You can also press *Mark as fully open* / *Mark as fully closed* in Home Assistant.

After a power cut during a movement (and on a new board) the position is **unknown**. Nothing moves by itself. *Open* and *Close* then always run the full travel time plus the overrun (the motors need limit switches), and the position is known again. A move to an intermediate position first goes all the way up and then down to its target. Until then the app shows "position unknown" and Home Assistant shows the cover as unknown.

## Remotes

The factory settings already contain both remotes captured in the main project README: remote 1 → shutter 1, remote 2 → shutter 2. If they are the other way round, learn them again in Home Assistant:

1. Press *Shutter N learn remote up* (or stop / down).
2. Within 30 s, press and release that button on the remote. The button code and its release code are both stored. The *Remote learning* sensor shows the progress.

The *Last remote code* sensor shows every code received, with the shutter and button it belongs to in its attributes. The raw codes are also entities (*remote ID*, *remote code up*...), created disabled.

When *follow remote* is on (the default), a press on the shutter's remote drives its relays, like a push button. Turn it off to ignore that remote.

## Settings in Home Assistant

Open the device (**Settings → Devices & services → MQTT → Smart Home**, or the name you gave it). Every setting is in its **Configuration** card.

| Per shutter | Whole controller |
|---|---|
| travel time up / down, end overrun | Long press moves all shutters, Long press time |
| reverse delay | Status LED brightness, Log level |
| follow remote | Restart, Start AP mode (Wi-Fi setup) |
| learn remote up / stop / down | EZ mode timeout, AP mode timeout, EZ mode falls back to AP mode, App pairing window |
| mark as fully open / closed | |

**Advanced** entities are created **disabled**, to keep the page short. Enable one under *+N entities not shown* when you need it:

- GPIO pins: relays, buttons (also of the lights), RF receiver, status LED, reset button
- remote ID, channel and every raw remote code
- RF tuning: glitch filter, key press end, pulse timing
- button debounce, position report interval, reset hold time
- Firmware upload password, AP mode password override (shown as `********`; sending that back keeps the password)

Travel times, overrun, reverse delay, remote codes, button timing, LED brightness and log level apply at once. Changes to pins or RF tuning save and **restart** the controller (about 3 s). A value that is not valid (for example a pin that is already used) is refused, the entity jumps back, and the log says why. A GPIO of `-1` means "not used".

The names of shutters, lights and the device are changed with Home Assistant's own rename.

Over USB serial, any setting can also be sent as JSON with `set` (only the keys you send change; the controller restarts when the setting needs it):

```
set {"shutters":[{"travel_up_s":24.5,"travel_down_s":22}]}
set {"lights":[{},{},{"name":"Kitchen"}]}
```

`shutters` and `lights` are two lists by number: the third place is number 3. `{}` leaves a place as it is.

## MQTT topics

`<base>` is `mqtt.base_topic` (by default the hostname). `N` is the number of the shutter or light.

| Topic | Direction | Payload |
|---|---|---|
| `<base>/status` | out | `online` / `offline` (last will), retained |
| `<base>/shutterN/state` | out | `opening`, `closing`, `open`, `closed`, `stopped`, retained |
| `<base>/shutterN/position` | out | `0`–`100`, retained |
| `<base>/shutterN/set` | in | `OPEN`, `CLOSE`, `STOP`; or (3.0) JSON `{"action":"open\|close\|stop\|position","position":40,"id":"<uuid>"}` — a repeated `id` within 10 min is ignored (duplicate protection) |
| `<base>/shutterN/set_position` | in | `0`–`100` |
| `<base>/lightN/state` | out | (3.5) `ON`, `OFF`, retained |
| `<base>/lightN/set` | in | (3.5) `ON`, `OFF`; or JSON `{"action":"on\|off","id":"<uuid>"}` |
| `<base>/settings` | out | all settings as JSON (passwords masked, no Wi-Fi/MQTT login), retained |
| `<base>/settings/set` | in | JSON merge patch, e.g. `{"shutters":[{},{"travel_up_s":21.5}]}` |
| `<base>/learn` | out | remote learning progress, retained |
| `<base>/diag` | out | `{"rssi":…,"uptime_s":…,"ip":…,"heap":…}` every minute |
| `<base>/rf/last` | out | last remote code heard (JSON) |
| `<base>/state` | out | (3.0) the whole device state with a revision that only grows: `{"rev":…,"device":"C6-…","type":"smart_home","fw":"3.5.0","channels":[{"ch":1,"cap":"cover","state":"open","position":100,"estimated":true,"motion":"idle","source":"app"},{"ch":3,"cap":"onoff","on":true,"source":"button"}]}`, the channels in the order of the sketch, retained, QoS 1; sent on every change and again after every reconnection |
| `<base>/cmd` | in | `restart`, `setup`, `learn N up\|stop\|down`, `learn cancel`, `calibrate N 0-100` |

Retained command messages are ignored, so a stale retained `OPEN` or `ON` can't do anything after a restart. The client connects with a clean session, so commands queued at the broker while the device was offline are not replayed either; after a reconnection the device publishes its *current* state (the revision tells consumers which copy is newer). Reconnection uses exponential backoff with jitter (1 s … 2 min). Discovery messages are sent a few at a time after connecting, so the controller's memory stays free.

## Status LED

| LED | Meaning |
|---|---|
| white | starting |
| short white blip every 2 s | no Wi-Fi saved: waiting for the pairing buttons |
| fast white blink | pairing buttons held 5 s: release now for EZ mode |
| fast cyan blink | EZ mode (ESPTouch V2) listening |
| slow blue blink | AP mode (`SmartHome-C6-XXXX`) |
| yellow double blink | joining the Wi-Fi |
| green for 3 s | connected |
| three red flashes, then a pause | Wi-Fi failed, retrying |
| short purple blip every 3 s | Wi-Fi OK, MQTT broker configured but not reachable |
| fast red blink | configuration or hardware error (see the serial log) |
| white / blue alternating | *Identify* from the app |
| off | everything connected |
| short cyan flash | a remote code was received |

## Serial console

115200 baud. Type `help` for the full list:

```
open 1 | close 2 | stop all | pos 1 40 | calibrate 1 100
on 3 | off 3
learn 1 up | learn cancel | status | rf | pins | log | config
set {...} | wifi <ssid> [pass] | mqtt <host> [port] [user] [pass]
pairing | provision ez|ap|stop | clients [forget]
cloud | cloud <token>
loglevel debug | restart | factory-reset
```

`cloud` shows the server, the account and the line for the server's factory list (device ID and the hash of the device's secret; the secret itself is never shown). `cloud <token>` joins an account without the app, only in the development build: `npm run try` in the `server` folder prints the token.

## Code layout

```
smart_home_controller.ino      the list of shutters and lights and the pairing buttons; starts sc::App
Features.h                  which parts are compiled: shutters, remotes, lights
src/app/App                 creates and runs every module
src/config/                 Config (structs), Defaults, ConfigStore (JSON in NVS, patch, validation), PinRules
src/device/                 Device (base class and list of everything on the board), Channel (the state it reports),
                            JsonCommand (a command over MQTT)
src/light/                  Light (the device: one relay and its button)
src/shutter/                Shutter (the device), ShutterModel (position), MotorDriver, RelayMotorDriver,
                            ShutterController (commands for all), ShutterButtons (the push buttons)
src/rf/                     AokProtocol (codec + decoder, pure C++), RfReceiver (ISR + decoder),
                            RemoteControl (which remote moves which shutter, learning)
src/net/ProvisioningFsm     Wi-Fi state machine (UNCONFIGURED … READY, RECONNECTING, ERROR), pure C++
src/net/WifiService         station, EZ mode (ESPTouch V2), AP mode (network_provisioning, Security 2), mDNS, OTA
src/net/LocalServer/Api     HTTP + WebSocket server: /api/v1/info, claim, authenticated session (docs/PROTOCOL.md)
src/net/LocalProtocol       protocol MACs and frames, pure C++
src/net/                    MqttService, HaBridge (covers, lights, settings, discovery), HaEntities, WebUi (the setup page)
src/cloud/                  CloudLink (joining an account, the encrypted connection), CloudProtocol (pure C++), CloudServer (addresses)
src/sync/                   SyncManager (state with a growing revision), SyncCore (pure C++)
src/identity/               SetupCode (derivations), DeviceIdentity (ID + setup code in NVS), ClientRegistry (paired apps)
src/input/                  ButtonManager (pairing and reset buttons), Pairing (the line in the sketch), Debouncer, StopGesture (Wi-Fi gesture, pure C++)
src/ui/                     LedPattern (pure C++), StatusLed, SerialConsole
src/core/                   Types, Log, System, Hex, Version, Sha256 (SHA-256 / HMAC), MainBridge (httpd task → loop)
test/                       host unit tests (run on the computer, no board needed)
```

Design notes:

- **Nothing blocks the main loop.** The receiver's interrupt only stores pulse lengths; decoding runs in the loop. MQTT runs in the ESP-IDF client's task and the HTTP server in its own task; their messages are queued to the main loop (MainBridge), so application state is only touched from one task.
- **Encryption never stops the shutters.** The https call and both MQTT clients run at the main loop's own priority: a TLS handshake is long calculations, and the relays and STOP buttons keep their timing while it runs.
- **Secrets never reach the log.** Wi-Fi passwords, the setup code and every key are left out of log lines; `pairing` prints the code only on request, straight to the console.
- **The relay dead time is accounted for.** The position estimate starts when the motor really starts, after the reverse delay.
- **The RF decoder is the proven one** from `rf_frequency_test`: deglitching, slot sampling with re-sync, checksum check, and vote + repair. It now emits a code on the first valid frame, for low latency.

## Tests

```bash
./test/run_tests.sh
```

These run on the computer, no board needed: SHA-256 / HMAC (FIPS and RFC 4231 vectors), setup code, identity and protocol MACs (checked against `docs/protocol-test-vectors.json`, the same vectors the app's tests use), the STOP gesture (holds of 3, 4.99, 5, 7, 9.9, 10 and 15 s, one button, staggered presses, bounce, glitches, `millis()` overflow), the provisioning state machine (EZ success and failures, fallback to AP once, AP timeout restoring the old network, wrong password, reconnect backoff, overflow), the LED patterns and the paired-app registry, plus the RF codec and decoder (every code from the main README, jitter, interference spikes, press + release, repair, noise), the shutter position model (separate up/down times, overrun, dead time, reversing), and the configuration (defaults, JSON round trip, patches in seconds, secrets, rejected changes, shutters and lights that are added, changed, reordered and removed in the sketch, the storage of firmware 3.3 and 3.4, older stored formats including the two-receiver and transmitter settings of 1.1, which changes need a restart, every Home Assistant entity pointing at a real setting, corrupt storage). `parts_test.cpp` is built once for each of the five possible choices in `Features.h`.
