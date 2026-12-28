# Smart Home server

The cloud part of the system: accounts, who owns which controller, and the way
from the app to a controller when the phone is not at home.

```
app ──HTTPS / WSS──► this server (Express) ◄──MQTT over TLS──► broker (Mosquitto) ◄──MQTT over TLS── controllers
                          │
                          └──TLS──► Supabase (PostgreSQL)
```

The app never talks to the broker. The server checks device ownership on every request. Somebody else's device answers `404`, like one that does not exist. Each controller has its own MQTT account and fixed client ID. Under `devices/<its ID>/` it can publish `state`, `status` and `ack` and receive `+/set` commands.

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

`npm test` needs a dedicated PostgreSQL and Mosquitto named in `.env.test` or a file selected by `SERVER_TEST_ENV_FILE`. Set `APP_ENV=development`, use local PostgreSQL with permission to create databases and roles, and configure an isolated TLS Mosquitto 2 broker with Dynamic Security. For a private test CA set `MQTT_CA_FILE`. The test harness reads only that file. Tests create and delete databases, reset the API broker account and alter broker permissions. Never point tests at real services. Email delivery is mocked.

Run one active server per environment. Stop the previous process before starting a replacement. Rate limits, live sockets, connection readiness, active provisioning operations and recent command results are local to the process. Two active instances can interfere with each other's provisioning.

### Upgrading

The first startup applies migrations 005 and 006. Use a database backup and allow time for the first pass over existing controllers. The server tightens existing MQTT roles without changing their credentials. Controllers may reconnect once. The broker must allow the server to manage these roles. Check that deployed controllers subscribe to `devices/<id>/+/set` or individual command topics.

When adding or removing a controller, PostgreSQL records a pending operation before the server changes MQTT credentials. Pending devices are hidden and cannot receive commands. A competing pairing may return `409 device_busy`. Failed pairing needs a new bind token after cleanup. Removal takes effect for the owner at database commit, even if the broker is unavailable. The server retries unfinished credential revocation and retained message cleanup on startup and every 15 seconds. An interrupted pairing is canceled. Re-pair a previously owned controller with its original owner if needed.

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
  shared/             passwords and hashes, error codes, common fields, limits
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

JSON over HTTPS. Errors are `{"error":"<code>"}`. Passwords are checked two at a time; one that waits longer than 8 seconds gets `503 temporarily_unavailable`. Send `Authorization: Bearer <accessToken>` except when registering, logging in, refreshing, requesting or completing password recovery, or calling `/v1/bind`. WebSocket authentication uses the first message.

| Request | |
|---|---|
| `POST /v1/auth/register`, `/login` | `{email, password, clientName?}` → `{accessToken, expiresInS, refreshToken}` |
| `POST /v1/auth/refresh` | `{refreshToken}` → new tokens. A retry within 30 seconds can retrieve the same current successor. Later reuse of a used, unexpired token revokes that session and closes its live connections. |
| `POST /v1/auth/logout` | this phone only |
| `GET /v1/me`, `DELETE /v1/me` | The account includes `emailVerified`. Deleting needs `{password}`. |
| `POST /v1/auth/request-verification`, `POST /v1/auth/verify-email` | Signed in. Request an email, then submit `{token}` from that email. |
| `POST /v1/auth/forgot-password`, `POST /v1/auth/reset-password` | Request with `{email}`, then submit `{token,newPassword}`. A successful reset signs out every session. |
| `POST /v1/me/password` | `{password, newPassword}`; signs out the other phones |
| `GET /v1/devices`, `GET /v1/devices/:id` | with `online` and the last `state` |
| `GET /v1/home` | `{devices,rooms}` in one request and one SQL statement, including the active session and ownership checks |
| `PATCH /v1/devices/:id` | any of `{name, icon, favorite, roomId}` |
| `DELETE /v1/devices/:id` | removes it from the account and ends its access to the broker |
| `POST /v1/devices/:id/commands` | for a shutter `{channel: 1…32 or "all", action: "open"\|"close"\|"stop"}` or `{channel, action: "position", position: 0…100}`, for a light `{channel, action: "on"\|"off"}` → `202`, `400 bad_channel` or `409 device_offline`. `"all"` is every shutter and never a light |
| `POST /v1/devices/bind-token` | `{deviceId}` → permission to add this one device, valid for 10 minutes |
| `GET /v1/devices/:id/commands/:commandId` | Recent result for the owner, including individual channel results. Unknown or expired IDs return `404`. |
| `GET/POST /v1/rooms`, `PATCH/DELETE /v1/rooms/:id` | `{name, icon, position}` |
| `GET /v1/live` (WebSocket) | first message `{"type":"auth","token":"<accessToken>"}`, then `{"type":"state", deviceId, online, state}` and `changed` events. `{"type":"ping"}` comes every 30 s. Closes with code 4401 when the token ends |

### Commands and live updates

Command submission retains its empty `202` body. `X-Command-Id` identifies the submission and `Location` provides the result path. MQTT publishes use QoS 0, with no retain, offline queue or automatic replay. `sent` means the server submitted the command. Only a matching device report on `devices/<id>/ack` can confirm it. Send a non-retained JSON message such as `{"id":"<id from the set payload>","status":"completed"}`. Supported controller statuses are `acknowledged`, `completed` and `failed`. A multi-channel request has one group ID and one ID per channel. All channels must complete for the group to complete.

Without an ACK the result becomes `timeout` after 10 seconds. An acknowledged command has 120 seconds from submission to finish. A timeout leaves physical execution unknown, including on firmware without ACK support. Recent results are retained in memory for up to five minutes and 8,192 channels, and cleared on handover or restart.

The server allows `COMMAND_TIMEOUT_MS` (default 2000) from receipt to publishing. An expired lookup returns `504 command_expired`. A publication timeout returns `504 command_timeout` and may have reached the controller. Do not retry motion automatically. STOP has its own per-user budget of 120 requests per minute and cancels older pending movements for overlapping channels (`409 command_superseded`). Controller-side checks are needed for an end-to-end deadline after a message leaves the server.

Devices need a valid reported channel map and an online signal on the current connection. Stale or malformed reconnect data blocks commands. A missing map returns `409 device_not_ready` or `409 device_offline`. The server never infers channels from a count. Only identified firmware before 3.4 can use reported channels without a capability.

Compatible `type: "changed"` messages now include an `event` field. `room.added` and `room.updated` include `room`, and `room.removed` includes `roomId` (clear matching device room IDs). `device.added` and `device.removed` include `deviceId`. Fetch an added device by ID. `device.updated` includes `deviceId` and `changes`. `broker.offline` marks every device offline until fresh reports arrive. Clients can refresh `/v1/home` on reconnect or when an event is unknown.

### Optional email and monitoring

Set `MAIL_WEBHOOK_URL` and `MAIL_WEBHOOK_TOKEN` together to enable email delivery. The server sends an authenticated HTTPS POST with a bearer token and JSON `{to,purpose,token,expiresInS}`. The mail handler must deliver the one-time token for `verify-email` or `reset-password` privately, without logging it. Tokens expire after 900 seconds. Delivery requests return `503 mail_unavailable` when unconfigured. Registration and login still work. Recovery sends only to verified addresses and returns a generic `202` regardless of account existence.

Set an independent `METRICS_TOKEN` to enable `GET /metrics` with that bearer credential. It exposes database pool usage, broker availability, report queue depth and failures, recent command results, socket counts, HTTP errors, throttling and the 95th percentile of the last 512 command HTTP response times in milliseconds. `/health` remains a minimal database and MQTT readiness probe. Restrict the HTTP listener to a trusted proxy that overwrites forwarded headers.

### Channels

A channel of a controller is a shutter (`"cap":"cover"`, or no `cap` from firmware before 3.4) or a light (`"cap":"onoff"`). `state.channels` is exactly what the controller reported, and its order is the one to show: it is the order of the lines in the firmware's sketch, not that of the numbers. `ch` is the number of a channel, 1 to 32; the numbers may have gaps. `channels` of a device is the highest one.

### Adding a controller

1. The app, connected to the controller at home, asks for a bind token and hands it over on that connection.
2. The controller calls `POST /v1/bind` with `{deviceId, deviceKey, bindToken, name?, type?, channels?, firmware?}`. `deviceKey` is its own secret (32 random bytes as hex), of which the server only stores a hash.
3. It gets `{mqtt: {url, clientId, username, password, baseTopic}}` and connects. All phones of the account see it at once.

A controller that has an owner cannot be added to another account (`409 already_owned`) until the owner removes it.

## Not there yet

- A tool for the factory list of devices (`devices.id`, `devices.key_hash`), which production requires. The controller's serial command `cloud` shows both values.
