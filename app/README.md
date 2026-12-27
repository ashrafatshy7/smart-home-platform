# Smart Home app (Expo, iOS / Android / iPad)

Sets up and controls the ESP32-C6 controllers for shutters and lights: directly at home
(also without internet), and from anywhere through the user's account on [our server](../server/README.md).
Protocol and security design: [`../esp32c6/docs/PROTOCOL.md`](../esp32c6/docs/PROTOCOL.md).

- Expo SDK 58, React Native 0.88, TypeScript, Expo Router (routes in `src/app/`)
- **Development build required** (custom native code); Expo Go cannot run the setup flows
- English, Hebrew and Arabic with right-to-left layout; light and dark themes; haptics

## Screens

| Route | Screen |
|---|---|
| `sign-in` | Sign in, or create an account. The first screen; signed in once, the app also starts offline |
| `account` | E-mail, connection to the server, change password, sign out, delete account |
| `(tabs)/index` | Home: greeting, connection summary, group control of all shutters, favorites, rooms |
| `(tabs)/rooms` | Rooms: create / rename / delete, group control of the shutters per room |
| `(tabs)/devices` | All Devices (with search) |
| `(tabs)/settings` | App Settings: account, theme, language, haptics, phone name, EZ→AP fallback |
| `add/index` | Add Device, EZ mode by default: type only the Wi-Fi name and password (no device ID, no setup code); links to AP mode and to devices already on the Wi-Fi |
| `add/code` | Device ID + setup code, only for AP mode (backup) and for a device already on the Wi-Fi |
| `add/discover` | Discovery: devices on this network (mDNS + subnet probe) |
| `add/wifi` | Wi-Fi Config: network name (read from the phone) and password |
| `add/ez` | SmartConfig (EZ mode) setup instructions |
| `add/ap` | SoftAP (AP mode) setup instructions |
| `add/progress` | Pairing Progress: real stages up to joining the account, errors with the next step, EZ→AP fallback |
| `add/done` | Device Added: name, room, icon, names of the shutters and lights, favorite |
| `device/[id]` | Device Details: live shutters and lights (a light is switched on its card), status, network, firmware, identify |
| `device/[id]/shutter/[ch]` | Shutter Control: drag the window to a position, open / stop / close, presets |
| `device/[id]/settings` | Device Settings: room, icon, favorite (from anywhere); at home names, travel times and calibration of shutters, LED, paired phones, pairing window, Wi-Fi change, restart, remove |

## Code layout

```
src/app/                         routes (Expo Router)
src/components/                  UI kit (ui.tsx), shutter visuals and controls, light card, steps, device row, room editor
src/lib/crypto/                  HMAC-SHA256 (@noble/hashes), setup-code derivations, CSPRNG
src/lib/protocol/                MACs and frames, HTTP info + claim, authenticated WebSocket session, message validation
src/lib/discovery/               mDNS (native) + subnet probe, locate a device by ID
src/lib/provisioning/flow.ts     EZ / AP / claim-only flows as verified stages (platform services injected)
src/lib/provisioning/adapters.ts the real platform services (ESPTouch, ESP provisioning, hotspot, claim, session)
src/lib/cloud/client.ts          the server's API: sign-in, tokens (renewed by themselves), devices, rooms, commands
src/lib/cloud/hub.ts             the live connection: every change on every phone
src/lib/cloud/join.ts            adds a controller to the account
src/lib/cloud/account.ts         sign in / out, rooms, room and icon of a device
src/lib/settings.ts              device names and settings: what to show, and only what changed in frames of at most 1024 bytes
src/lib/net/manager.ts           reaches every device: directly at home, otherwise through the server
src/state/                       zustand stores: app (persisted, no secrets), session, pairing (memory only), secure (Keychain/Keystore)
src/i18n/                        en, he, ar
modules/smarthome-native/        local Expo module (Swift + Kotlin): ESPTouch V2, mDNS browse, iOS hotspot join, Android unbind
plugins/withSmarthome.js         entitlements, Info.plist and Android permissions
```

Shutters and lights are shown mixed, in the order in which the device reports them (the
lines of its sketch), never sorted by number, kind or name. "Open / Stop / Close all" is
only for shutters, and only shown where there is one.

## The server's address

One line per environment, `EXPO_PUBLIC_API_URL`:

| File | Used by |
|---|---|
| `.env.development` | `npm start` and debug builds |
| `.env.production` | release builds. Empty until the production server exists: the app then says so |

It is an address, not a secret, and it is readable in the app: never put a password there.
Release builds accept https only. After changing it, restart `npm start` with `--clear`.

## Accounts

- Adding a device: the app asks the server for a one-time token for exactly this controller
  and gives it to the controller over the authenticated session at home. The controller
  fetches its MQTT login from the server by itself; it never passes the phone.
- Devices, rooms, icons and names belong to the account and are the same on all its phones.
  Changes to them need internet; controlling shutters and lights at home does not.
- A phone that is only signed in controls the shutters and lights through the server. To control them
  directly at home and change the controller's settings, pair it as well (Add Device).
- Signing in with another account removes the previous account's devices and keys from the phone.

## Run it

Requirements: Node 20+, Xcode 16+ with an iOS 16.4+ device or simulator, Android Studio with SDK 35+ and JDK 17+.

```bash
cd app
npm install
npm run typecheck
npm test
```

Development build on a phone (setup needs a real phone: simulators have no Wi-Fi radio to talk to the device):

```bash
npx expo prebuild --clean
```

```bash
npx expo run:ios --device
```

```bash
npx expo run:android --device
```

Then `npm start` and open the app. `ios/` and `android/` are generated by prebuild from `app.json` and the config plugins: do not edit them by hand.

If `pod install` fails with `Unicode Normalization not appropriate for ASCII-8BIT`, run it with a UTF-8 locale: `LANG=en_US.UTF-8 LC_ALL=en_US.UTF-8 npx pod-install`.

Before a release, change `ios.bundleIdentifier` and `android.package` in `app.json` (they are `com.example.smarthome.shutters`).

## iOS: entitlements and permissions

Added by `plugins/withSmarthome.js`, `expo-location` and the ESP provisioning plugin:

| Entitlement / key | Why | Approval |
|---|---|---|
| `com.apple.developer.networking.HotspotConfiguration` | join the device's protected AP (`NEHotspotConfiguration`) | enable the *Hotspot* capability for the App ID |
| `com.apple.developer.networking.wifi-info` | read the current Wi-Fi name to prefill it | enable *Access Wi-Fi Information* for the App ID |
| `com.apple.developer.networking.multicast` | ESPTouch V2 sends UDP broadcast/multicast | approved by Apple for this team (2026-12); on. Another team must [request it](https://developer.apple.com/contact/request/networking-multicast) first |
| `NSLocalNetworkUsageDescription` | local network access (discovery, control, ESPTouch) | user prompt |
| `NSBonjourServices` `_smarthome._tcp`, `_http._tcp` | mDNS discovery | none |
| `NSLocationWhenInUseUsageDescription` | iOS returns the Wi-Fi name only with location permission | user prompt |
| `NSAppTransportSecurity.NSAllowsLocalNetworking` | plain HTTP/WebSocket to the device on the LAN (authenticated with HMAC); `NSAllowsArbitraryLoads` stays false | none |
| `NSBluetoothAlwaysUsageDescription` | the ESP provisioning SDK links CoreBluetooth; the app never uses Bluetooth | none (required by App Store processing) |

**Signing.** `app.json` signs with a paid team (`ios.appleTeamId`), which can use Hotspot Configuration and Access Wi-Fi Information. A free (personal) team cannot: set `"personalTeam": true` for `./plugins/withSmarthome` and run prebuild again to leave both out. AP mode then shows the device's network name and password: join it in Settings → Wi-Fi, come back and tap Retry (the app checks it is really on that device's AP before continuing), and type the home Wi-Fi name by hand. `ios.appleTeamId` and `ios.bundleIdentifier` in `app.json` are set for the developer's own team.

**EZ mode needs no code** (the app's random session bytes prove the pairing, docs/PROTOCOL.md §3), but its broadcast is not encrypted: the Wi-Fi password can be decoded by someone recording the radio during setup. AP mode with the setup code is the protected alternative.

**EZ mode on iOS needs the multicast entitlement.** It is on (`"multicast": true` for `./plugins/withSmarthome` in `app.json`) and must be in the signed build: run prebuild after changing it. When building with a team that has no approval, set it to `false`: the first Add Device screen then says so and offers AP mode, which works without any special approval.

## Android: permissions

| Permission | Why |
|---|---|
| `ACCESS_FINE_LOCATION` (+ coarse) | read the Wi-Fi name; `WifiNetworkSpecifier` for the device AP |
| `NEARBY_WIFI_DEVICES` | Wi-Fi operations on Android 13+ |
| `ACCESS_WIFI_STATE`, `CHANGE_WIFI_STATE`, `ACCESS_NETWORK_STATE`, `CHANGE_NETWORK_STATE` | join the device AP, bind to it, release it |
| `CHANGE_WIFI_MULTICAST_STATE` | ESPTouch V2 and mDNS (multicast lock held only during EZ mode) |
| `INTERNET` | local HTTP / WebSocket |

`usesCleartextTraffic` is on for the local HTTP/WebSocket API (no secrets travel in clear;
every message is authenticated). ESPTouch V2 comes from JitPack
(`com.github.EspressifApp:lib-esptouch-v2-android:2.2.1`), added through `expo-build-properties`.

AP mode on Android: the ESP provisioning library requests the device network with
`WifiNetworkSpecifier` (the system shows a "connect to device" sheet) and binds the app to
it; after provisioning the app releases the binding (`bindProcessToNetwork(null)`) so the
phone returns to its normal Wi-Fi. On iOS the app joins with `NEHotspotConfiguration`
(`joinOnce`) and removes the configuration afterwards.

## Data kept by the app

| What | Where |
|---|---|
| This app's client ID, one key per paired device, the account's e-mail and tokens | Keychain / Keystore (`expo-secure-store`, this device only) |
| Devices (ID, name, last address, room, icon, favorite), rooms, settings | AsyncStorage, no secrets |
| Wi-Fi password, setup code | memory only, during setup; dropped when the device is added or setup is cancelled |
| Account password | never stored |

Removing a device takes it out of the account (and so off every phone), asks it to delete
this app's key, then deletes the local key.

## Tests

`npm test` (Jest) covers: HMAC (RFC 4231), the setup-code derivations and all
protocol MACs against `esp32c6/docs/protocol-test-vectors.json` (the firmware's tests use the same
file), the WebSocket handshake and framing against a scripted device (mutual
authentication, wrong device, forged frames, replays, timeouts), the claim exchange with
a mocked device (including a device that cannot prove the code), the EZ / AP / claim
flows with fake platform services (stage order, EZ timeout → AP fallback, AP cleanup on
failure, error mapping, cancel), the account (token renewal, live connection, joining and
its failures, merging with what the phone knows), shutters and lights in the device's order
with their commands at home and through the server, saving names and settings, the texts
in every language, the subnet probe, UTF-8 name limits and the reconnect backoff.
What needs a phone and a device is listed in `../esp32c6/docs/HARDWARE_TEST_CHECKLIST.md`.
