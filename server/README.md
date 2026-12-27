# Smart Home server

The cloud part of the system: accounts, who owns which controller, and the way
from the app to a controller when the phone is not at home.

```
app ──HTTPS / WSS──► this server (Express) ◄──MQTT over TLS──► broker (Mosquitto) ◄──MQTT over TLS── controllers
                          │
                          └──TLS──► Supabase (PostgreSQL)
```

The app never talks to the broker. Every request is checked here against the owner of the device; somebody else's device answers `404`, like one that does not exist. At the broker every controller has an account of its own that can only use the topics below `devices/<its ID>/`.

There is no Home Assistant in this server, in either environment.

## Setup

Needs Node.js 22 or newer, a Supabase project and an MQTT broker, one of each for development and for production.

1. Write the addresses and logins into `.env.development` and `.env.production` (`.env.example` explains the six values). These files are not in git. On a hosting service, put the same names on its settings page instead.
2. `npm install`
3. `npm run dev` runs the server on this computer with the development values. On the real server: `npm run build`, then `npm start`.
4. Write the address of each Express server into `esp32c6/smart_home_controller/src/cloud/CloudServer.h`.

The code is the same in both environments and the data is completely separate. A token of one is not accepted by the other. Connections are always encrypted: the server does not start with an MQTT address that is not `mqtts://`, production refuses requests that did not come over https, and the server never uses a remote database without a trusted certificate. Production also accepts only controllers from the factory list.

**Supabase** is used as the database only: accounts, rules and live updates are in this server, so its Auth, Data API and Realtime are not needed.

- When you create the project, switch the Data API off. The tables are closed to it anyway (`migrations/003_private_tables.sql`), and a new table must be closed the same way; a test checks this.
- `DATABASE_URL` is the *Session pooler* address (*Connect* in the dashboard, port 5432). The direct address only works over IPv6.
- The server creates and updates its tables by itself when it starts. Do not change them in the dashboard; add a file to `migrations/`.
- `DATABASE_POOL` (10 when it is not set) is the number of connections. The session pooler refuses more than the project's *Pool Size* (*Database Settings*); raise both together. Half of them at most handle what the controllers report, the others stay free for the phones.
- Supabase's certificate is checked on every connection, with `certs/supabase-ca.crt`.
- A free project is paused after a week without use. Production belongs on a paid plan, which also has daily backups.

**The MQTT broker** must let this server make an account with its own permissions for every controller. That is what keeps the controllers of different people apart. `src/mqtt/brokerAdmin.ts` does it for Mosquitto 2 with the dynamic security plugin; `MQTT_USER` is the plugin's administrator. It also needs `max_queued_messages 20000`: when the server connects, the broker sends it two saved messages of every controller at once, and drops what does not fit.

For development, `home-assistant/smarthome_mqtt` is such a broker as a local Home Assistant app (add-on). It runs beside Home Assistant's own Mosquitto, uses the certificate in `/ssl` and listens on port 8885. `MQTT_USER` is `admin`, `MQTT_PASSWORD` is the password on its Configuration page. When you change files there, raise `version` in `config.yaml`.

`home-assistant/nginx_proxy_default_smarthome.conf` makes the development server on the Mac reachable as `https://<domain>/smarthome`, through Home Assistant's NGINX app (its option *Customize: active*). The Mac's address is written in that file.

To try a real controller without the app: `npm run try -- C6-XXXXXXXX https://<address of the server>`. This puts it in a trial account; `npm run try -- C6-XXXXXXXX remove` takes it out again, so that the app can add it.

`npm test` needs a separate PostgreSQL and Mosquitto, named in `.env.test`. Never your real servers.

Run one instance of the server per environment (rate limits and live connections are kept in memory).

## How the code is organised

```
src/
  index.ts            starts the program with the settings, stops it cleanly
  server.ts           creates every part and connects them
  app.ts              the Express application: what happens to a request, in order
  routes/             every address: method, path, rate limit → controller
    index.ts            the whole list; what is above and below the sign-in check
    auth, users, devices, rooms, binding .routes.ts
  modules/            one folder for each subject
    auth/               sign-in, tokens, sessions
    users/              the user's own account
    devices/            controllers: owner, name, state, commands
    rooms/
    binding/            how a controller joins an account
    live/               live updates to the phones (WebSocket)
  middleware/         sign-in check, rate limits, https only, errors
  mqtt/               the broker: accounts, topics, commands, reports
  database/           connection, transactions, migrations
  config/             settings from .env
  shared/             passwords and hashes, error codes, common fields
migrations/           the database tables, one SQL file for each change
certs/                the certificate authorities of Supabase (public)
home-assistant/       for development: the MQTT broker and the https address, in Home Assistant
test/                 tests, with support/ for what they share
```

A request goes through the same steps everywhere, and each file does one of them:

| File | Does | Never |
|---|---|---|
| `routes/x.routes.ts` | address → controller | anything else |
| `x.controller.ts` | reads and checks the request, sends the answer | decisions, SQL |
| `x.schema.ts` | what a valid request looks like | |
| `x.service.ts` | the decisions: who may do what, and in which order | Express, SQL |
| `x.repository.ts` | SQL | decisions |

`test/structure.test.ts` fails when a file breaks these rules.

To add something: a new folder in `modules/`, a `routes/x.routes.ts`, one line in `routes/index.ts` and, when it stores something, a new file in `migrations/`.

## Interface

JSON over HTTPS. Errors are `{"error":"<code>"}`. Everything except `auth/*` and `bind` needs `Authorization: Bearer <accessToken>`.

| Request | |
|---|---|
| `POST /v1/auth/register`, `/login` | `{email, password, clientName?}` → `{accessToken, expiresInS, refreshToken}` |
| `POST /v1/auth/refresh` | `{refreshToken}` → new tokens; the old refresh token is used up |
| `POST /v1/auth/logout` | this phone only |
| `GET /v1/me`, `DELETE /v1/me` | deleting needs `{password}` |
| `POST /v1/me/password` | `{password, newPassword}`; signs out the other phones |
| `GET /v1/devices`, `GET /v1/devices/:id` | with `online` and the last `state` |
| `PATCH /v1/devices/:id` | any of `{name, icon, favorite, roomId}` |
| `DELETE /v1/devices/:id` | removes it from the account and ends its access to the broker |
| `POST /v1/devices/:id/commands` | for a shutter `{channel: 1…32 or "all", action: "open"\|"close"\|"stop"}` or `{channel, action: "position", position: 0…100}`, for a light `{channel, action: "on"\|"off"}` → `202`, `400 bad_channel` or `409 device_offline`. `"all"` is every shutter and never a light |
| `POST /v1/devices/bind-token` | `{deviceId}` → permission to add this one device, valid for 10 minutes |
| `GET/POST /v1/rooms`, `PATCH/DELETE /v1/rooms/:id` | `{name, icon, position}` |
| `GET /v1/live` (WebSocket) | first message `{"type":"auth","token":"<accessToken>"}`, then `{"type":"state", deviceId, online, state}` on every change of a shutter or a light, and `{"type":"changed"}` when devices or rooms were added, changed or removed (read the lists again). `{"type":"ping"}` comes every 30 s. Closes with code 4401 when the token ends |

### Channels

A channel of a controller is a shutter (`"cap":"cover"`, or no `cap` from firmware before 3.4) or a light (`"cap":"onoff"`). `state.channels` is exactly what the controller reported, and its order is the one to show: it is the order of the lines in the firmware's sketch, not that of the numbers. `ch` is the number of a channel, 1 to 32; the numbers may have gaps. `channels` of a device is the highest one.

### Adding a controller

1. The app, connected to the controller at home, asks for a bind token and hands it over on that connection.
2. The controller calls `POST /v1/bind` with `{deviceId, deviceKey, bindToken, name?, type?, channels?, firmware?}`. `deviceKey` is its own secret (32 random bytes as hex), of which the server only stores a hash.
3. It gets `{mqtt: {url, clientId, username, password, baseTopic}}` and connects. All phones of the account see it at once.

A controller that has an owner cannot be added to another account (`409 already_owned`) until the owner removes it.

## Not there yet

- E-mail confirmation and "forgot my password" (need an e-mail service).
- A tool for the factory list of devices (`devices.id`, `devices.key_hash`), which production requires. The controller's serial command `cloud` shows both values.
