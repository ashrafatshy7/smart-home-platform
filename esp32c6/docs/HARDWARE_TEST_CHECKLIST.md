# Hardware test checklist

## Already verified without hardware

| Area | How | Result |
|---|---|---|
| Firmware compiles for ESP32-C6 (core 4.0.0, 16 MB, app3M partition) | `arduino-cli compile` | builds, about 1.59 MB (50 %), no warnings from the sketch |
| STOP gesture timing: holds of 3, 4.99, 5, 5.001, 7, 9.9, 10, 15 s; one button; staggered presses; partial release; held at boot; bounce; glitches; `millis()` overflow | `smart_home_controller/test/gesture_test.cpp` | pass |
| Provisioning state machine: EZ success, lost ack, timeout → AP → restore, no fallback, wrong password, invalid data, AP retry, deadline, cancel, reconnect backoff, overflow | `test/provisioning_test.cpp` | pass |
| SHA-256 / HMAC, setup code, derivations, protocol MACs and frames (firmware) | `test/crypto_test.cpp` + shared vectors | pass |
| Same derivations, MACs and frames in the app | `app/src/__tests__` + the same vectors | pass |
| App: handshake, forged frames, replays, claim with a fake device, EZ / AP / claim flows, fallback, error mapping | Jest | pass |
| App type check | `npm run typecheck` | pass |
| LED patterns, paired-app registry, RF, shutter model, configuration | firmware host tests | pass |
| 3.1: firmware compiles (8 MB flash, custom partitions) | `arduino-cli compile … FlashSize=8M,PartitionScheme=custom` | builds, 1.60 MB (41 % of a 3.75 MB slot), 69 KB static RAM |
| 3.0: backoff + jitter, duplicate ids, state revision, cloud sync status | `test/sync_test.cpp` | pass |
| 3.2: joining an account, answers of the server, JSON commands | `test/cloud_test.cpp` | pass |
| 3.3: buttons, controller, position model and relay driver together on a simulated board (power cut, weeks of idling, blocked main loop, restart, factory reset, STOP held, learning, 200,000 random steps) | `test/board_test.cpp` | pass |
| 3.5: lights (button, relay on LOW, unknown wiring, restart), the order of the lines, boards with only lights, the stored wiring of 3.3 and 3.4, topics and commands of the wrong kind | `test/board_test.cpp`, `config_test.cpp`, `cloud_test.cpp` | pass |
| 3.3: moving the 2.x data with storage errors at every point | `test/migration_test.cpp` | pass |

Everything below needs the board, the relays (motors optional at first), and phones.
Record the phone models and OS versions. Use a 2.4 GHz network.

## 1. Safety first (relays without motors)

- [ ] Relay polarity settings match each relay module (see the firmware README) before any motor is connected.
- [ ] Press UP then DOWN quickly on one shutter: the UP relay drops, both stay off for the reverse delay, then DOWN. Never both on (check the relay LEDs, or a meter).
- [ ] Hold both STOP buttons: both shutters stop **immediately** at press, before any timing starts.
- [ ] During EZ mode and AP mode, no relay switches unless a button, remote or app command asks for it.
- [ ] Power-cycle during a movement: after boot no relay is on.

New in 3.3, **motors disconnected**, watching the relay LEDs or a meter:
- [ ] First start after the update: `wiring` says "Confirmed" and shows the real polarity of every relay.
- [ ] `restart` during a movement: both relays off before the restart, and none clicks during the start.
- [ ] Upload over Wi-Fi during a movement: the relay goes off before the upload starts. Cancel an upload: the buttons work again.
- [ ] Factory reset (BOOT 10 s): `wiring` still shows the same polarity, and no relay is on.
- [x] (2026-12-26) Power cut during a movement: `status` says "unknown"; *Close* runs the full time; afterwards the position is known.
- [x] (2026-12-26) 50 % while unknown: fully up, a pause, then down to about 50 %.
- [ ] STOP held: app, remote and Home Assistant cannot move that shutter; the other one can.
- [ ] UP + DOWN together: stops, and nothing starts until both are released.
- [ ] Serial monitor connected but not reading (suspend it): the buttons still react at once.
- [ ] While the cloud connects (the first 10 s after a start, and after the router was off): the buttons react at once, and `log` has no "main loop was blocked / waited" line.
- [ ] Type in the serial monitor while the controller starts: afterwards the console still answers.

New in 3.4, **motors disconnected**:
- [ ] First start after the update from 3.3: `wiring` says "confirmed" for both shutters, with the same polarity as before.
- [ ] Add a third shutter in the sketch: the first two work, the third stays off until `wiring confirm`.
- [ ] Change the relay pins of a shutter in the sketch: only that shutter stays off until `wiring confirm`.
- [ ] A sketch with one shutter and `Pairing pairing(19)`: buttons, app and remote work; holding its STOP button 5 s / 10 s starts EZ / AP mode.
- [ ] `Pairing pairing(9)`: BOOT held 5.5 s and released starts EZ mode; held 10 s is the factory reset, and AP mode opens after the restart. The STOP buttons only stop.
- [x] (2026-12-27) A shutter with `Buttons{21, 23}`: UP starts it on the release, UP again stops it, DOWN while it goes up reverses it after the pause; the same the other way round.
- [ ] With `Pairing pairing(21, 23)` as well: hold both 5.5 s / 10 s, also with the second button 2 s later: **no relay clicks**, and EZ / AP mode starts. While the shutter moves: it stops at the first button and stays there.

New in 3.5, **motors disconnected**:
- [ ] First start after the update from 3.4: `wiring` says "confirmed" for the shutters, with the same polarity; names, travel times and positions are the same.
- [ ] Add a light line between the two shutters: the shutters work, the light stays off until `wiring confirm`. `status`, `wiring` and the app show shutter, light, shutter.
- [ ] The light's button: each press switches it, once, also a long one. The app and Home Assistant follow within about a second.
- [ ] Light on, then a power cut and `restart`: it is off afterwards, and its relay does not click during the start; Home Assistant's history shows no switch-on.
- [ ] "Close all" in the app: the shutters close, the light stays as it was.
- [ ] A relay module that switches on LOW: after `set {"lights":[…{"relay":{"active_high":false}}]}` it is off when the app says off, also during the start.
- [ ] Move the light line to the top and upload: the app shows light, shutter, shutter; names and settings stay with their devices.
- [ ] A sketch with lights only: the app shows no shutter buttons ("open all") for this board.

## 2. Pairing buttons (with a stopwatch; watch the LED)

With `Pairing pairing(19, 22)`, the two STOP buttons.

| Hold both STOP | Expected | Pass |
|---|---|---|
| 3 s, release | normal stop only, no LED change, Wi-Fi untouched | [ ] |
| 5 s | LED fast white blink at 5 s | [ ] |
| 5 s → release at ~5.5 s | EZ mode (fast cyan blink) | [ ] |
| 7 s, release | EZ mode | [ ] |
| 9.9 s, release | EZ mode | [ ] |
| 10 s, keep holding | AP mode starts at 10 s without releasing (slow blue blink); nothing more happens on release | [ ] |
| 15 s, release | AP mode (started at 10 s), not restarted | [ ] |
| one STOP held 12 s | only that shutter stops; no mode change | [ ] |
| first STOP, the second 2 s later | the gesture counts from the second press | [ ] |
| release one button at 6 s, keep the other | EZ mode; nothing more until both are released | [ ] |
| hold both, release both, press both again at once | a new gesture only after both were released | [ ] |
| UP pressed while the same shutter's STOP is held | ignored | [ ] |
| in EZ mode: 2 s, release | the setup ends at 2 s (yellow, then green), back on the saved Wi-Fi | [ ] |
| in AP mode: 2 s, release | the same | [ ] |
| new device in its first AP mode: 5.5 s, release | AP mode ends at 2 s, EZ mode starts on the release | [ ] |

After each EZ / AP test: positions, travel times, names, remotes and paired apps are unchanged (`status`, `config`, `clients` on the console).

## 3. EZ mode (ESPTouch V2)

Android phone, and an iPhone **with** the multicast entitlement (without it, the first Add Device screen warns and offers AP mode; an attempt anyway times out).

- [ ] Add device → type **only** the Wi-Fi name and password (no device ID, no code) → gesture 5 s, release → stages complete in order; the device appears with live state; serial log `Paired with app "…" (EZ mode)`.
- [ ] A second phone doing EZ mode with another device at the same time pairs only with its own device (session tag).
- [ ] Serial log never shows the Wi-Fi password, the setup code or any key.
- [ ] Wrong Wi-Fi password: device reports failure; the app ends with an error (timeout or wrong password) and offers AP mode; the previously saved network still works after the timeout.
- [ ] Device not in EZ mode: app times out after about 70 s and offers AP mode; tapping it goes to AP mode **without retyping the password**.
- [ ] 60 s without a phone: falls back to AP mode once (if enabled), then restores the old network after the AP timeout. No loop.
- [ ] 5 GHz-only network: the app warns on Android; the device does not join; error is clear.

## 4. AP mode (SoftAP + Security 2)

- [ ] AP `SmartHome-C6-XXXX` is WPA2 (the phone asks for a password; joining with a wrong one fails).
- [ ] iOS: the system "Join" prompt appears; after setup the phone is back on the home Wi-Fi and the device network is gone from the list.
- [ ] Android: the "connect to device" sheet appears; after setup the phone uses the home Wi-Fi for the internet again (open a web page).
- [ ] A wrong setup code (type the code of another device) fails at "Opening an encrypted session".
- [ ] A network the device cannot see → "cannot see this network".
- [ ] Wrong password → "check the password"; retry with the right one in the same AP session works.
- [ ] 5 minutes without a phone: AP closes, the previous network is used again.
- [ ] With no Wi-Fi saved, `provision stop` closes AP mode (`AP mode closed`) without a restart; `provision ap` opens it again.
- [x] (2026-12-25, C6-BD0BF8C4, 3.1.1) AP mode closed without a restart; EZ mode from an iPhone: network received, Wi-Fi, MQTT and Home Assistant connected.
- [x] (2026-12-25, C6-BD0BF8C4, 3.1.2) The same EZ mode also logs `EZ mode: app session received`; the app finds the device.
- [ ] 3.1.3: the app then pairs without a code (`Paired with app "…" (EZ mode)`).
- [ ] Setup page without the app: join with the *AP password* from `pairing`, open `http://192.168.4.1/`, save Wi-Fi → joins.

## 5. Pairing and ownership

- [ ] A new device can be claimed by the first phone (no setup needed if it is already on Wi-Fi: "Already on my Wi-Fi").
- [ ] A second phone cannot claim it while the pairing window is closed ("paired with another phone" in Discovery; claim fails with the explanation).
- [ ] First phone → Device settings → *Allow another phone* → second phone can add it within the window.
- [ ] Remove the second phone from the first: its session closes at once; it shows "Needs pairing".
- [ ] 6 wrong setup codes in a row → "Too many attempts", accepted again after 2 minutes.
- [ ] Factory reset (BOOT 10 s): the phone shows "Needs pairing"; the same setup code still works.

## 6. Control and sync

- [ ] Open / stop / close per shutter and for "all", from Home, Device, Room, Shutter Control.
- [ ] Switch a light from Home, Device and Room, at home and with the phone on mobile data.
- [ ] Drag to 40 %: the shutter stops near 40 % of its travel; the app shows "estimated".
- [ ] Physical buttons and the RF remote update the app within about a second.
- [ ] Two phones at once: both show the same state; commands from either work.
- [ ] Double-tap a button quickly: the command is sent once.
- [ ] Router restart: device shows "Wi-Fi failed" LED, reconnects by itself; the app reconnects without user action.
- [ ] DHCP gives the device a new address: the app finds it again (mDNS / scan).
- [ ] Phone on mobile data only: devices show offline; buttons and remotes keep working on the device.
- [ ] Home Assistant (if MQTT configured) and the app control the device at the same time.

## 7. App quality

- [ ] iPhone and iPad (portrait and landscape), an Android phone.
- [ ] Light and dark; switching while open.
- [ ] Hebrew and Arabic: layout mirrored after the restart prompt; numbers, chevrons and the shutter drag still correct.
- [ ] VoiceOver / TalkBack: buttons have labels; the shutter is adjustable (swipe up / down).
- [ ] Kill and reopen: devices, rooms and settings are kept; the Wi-Fi password is not prefilled.

## 8. Upgrade and MQTT sync (firmware 3.x)

Upgrade (USB, once):
- [x] (2026-12-14, C6-BD0BF8C4, firmware 3.0) A 2.x board with settings, paired phone, remotes and positions: flash over USB. Serial log shows `Moved N entries from firmware 2.x`; device ID, setup code, names, travel times, remotes, positions and the paired phone are unchanged.
- [x] (2026-12-14, firmware 3.0) Second boot (OTA restart): no migration again.
- [ ] 3.0 → 3.1: device ID, names, travel times, remotes, positions and the paired phone are unchanged; `<hostname>.local` and the Arduino IDE network port are still found.

Cloud (firmware 3.2, development server, `npm run try -- <device ID>`):
- [ ] `cloud` in the serial monitor shows the server's address; `cloud <token>` answers `Added to the account` and then `Connected`.
- [ ] `open 1`, `stop 1`, `position 2 40` typed in `npm run try` move the shutters; a wall button and the remote show up there within a second.
- [ ] While the connection is being made (restart the server a few times), a wall button STOP still acts at once and a running shutter still stops at its position.
- [ ] Server stopped for a few minutes: the device keeps working at home, reconnects by itself, and executes nothing old.
- [ ] Power cut: connected again without joining again.
- [ ] Free heap (`status`) stays stable over a day.

Control and sync:
- [ ] Router internet unplugged (LAN up): app still controls the device; indicator "Sync pending" after a change; back to "Local" after internet returns.
- [ ] Phone on mobile data: indicator "Cloud (Home Assistant)", control works; back home: "Local" again without user action.
- [ ] Broker stopped: device keeps working locally; after the broker returns `<base>/state` has the newest `rev`; no old command is executed.
- [ ] Device restarted / power cut: the app controls it again without pairing.
- [ ] Group "Open all" with several devices: every device moves once.
- [ ] Never both relays of one shutter on (scope / LEDs), whatever the mix of app, MQTT, buttons and remote commands.
