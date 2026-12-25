# Smart Home server

The cloud part of the system: accounts, who owns which controller, and the way
from the app to a controller when the phone is not at home.

```
app ──HTTPS / WSS──► this server (Express) ◄──MQTT over TLS──► broker (Mosquitto) ◄──MQTT over TLS── controllers
                          │
                          └──TLS──► PostgreSQL
```

The app never talks to the broker. Every request is checked here against the owner of the device; somebody else's device answers `404`, like one that does not exist. At the broker every controller has an account of its own that can only use the topics below `devices/<its ID>/`.

There is no Home Assistant in this server, in either environment.

## Development on this computer

Needs Node.js 22 or newer and Docker Desktop.

```bash
cd server
npm install
npm run setup      # random passwords in .env.development, certificate for the broker
npm run services   # starts PostgreSQL and Mosquitto
npm run dev        # the server, on ports 3000 (http) and 3443 (https); restarts when a file changes
npm test           # needs the services; uses a database of its own
```

Run `npm run setup` again when the computer got a new address in the home network, then `npm run services:stop` and `npm run services`.

`npm run setup` also writes `src/cloud/DevServer.h` for the development firmware: the address and the certificate authority of this computer. The controllers only connect encrypted, to ports 3443 and 8883.

To try a real controller without the app: `npm run try -- C6-XXXXXXXX`.

What is not encrypted here: the way from a phone to `http://<this computer>:3000` and from the server to the database on the same computer. Do not use a real password there. With `PUBLIC_URL=https://…` (a development server with an address of its own) plain HTTP is refused.

## Development and production

The code is the same, only the settings differ. Both sets are completely separate: other addresses, other passwords, another database. A token of one environment is not accepted by the other.

| Setting | Development | Production |
|---|---|---|
| `PUBLIC_URL` | `http://<this computer>:3000` or `https://api-dev.…` | `https://api.…` |
| `MQTT_PUBLIC_URL` | `mqtts://<this computer>:8883` or `mqtts://mqtt-dev.…:8883` | `mqtts://mqtt.…:8883` |
| `DATABASE_URL` | local container, or a remote database over TLS | remote database over TLS |
| `ALLOW_UNREGISTERED_DEVICES` | `true` | `false` |

`.env.production.example` lists everything production needs. The real values belong only on the production server. It does not start when a value is missing, weak or still the example, when MQTT is not `mqtts://`, or when the public address is not `https://`. A database without a trusted certificate is never used.

Run one instance of the server per environment (rate limits and live connections are kept in memory).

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
| `POST /v1/devices/:id/commands` | `{channel: 1…n or "all", action: "open"\|"close"\|"stop"}` or `{channel, action: "position", position: 0…100}` → `202`, or `409 device_offline` |
| `POST /v1/devices/bind-token` | `{deviceId}` → permission to add this one device, valid for 10 minutes |
| `GET/POST /v1/rooms`, `PATCH/DELETE /v1/rooms/:id` | `{name, icon, position}` |
| `GET /v1/live` (WebSocket) | first message `{"type":"auth","token":"<accessToken>"}`, then `{"type":"state", deviceId, online, state}` on every change. Closes with code 4401 when the token ends |

### Adding a controller

1. The app, connected to the controller at home with the setup code, asks for a bind token and hands it over on that connection.
2. The controller calls `POST /v1/bind` with `{deviceId, deviceKey, bindToken, name?, type?, channels?, firmware?}`. `deviceKey` is its own secret (32 random bytes as hex), of which the server only stores a hash.
3. It gets `{mqtt: {url, clientId, username, password, baseTopic}}` and connects. All phones of the account see it at once.

A controller that has an owner cannot be added to another account (`409 already_owned`) until the owner removes it.

## Not there yet

- E-mail confirmation and "forgot my password" (need an e-mail service).
- A tool for the factory list of devices (`devices.id`, `devices.key_hash`), which production requires. The controller's serial command `cloud` shows both values.
- The app's side of all this.
