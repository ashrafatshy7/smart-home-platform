// Development: tries a real controller with this server, without the app.
//   npm run try -- C6-XXXXXXXX https://api-dev.example.com
//   npm run try -- C6-XXXXXXXX remove      takes it out of this trial account, so that
//                                          the app can add it to a real one
// The ID is in the serial command "status". Without an address: the server on this computer.
// Prints the line to type in the controller's serial monitor, then shows its state
// live and sends what you type: open 1 | close 2 | stop all | position 1 40 | on 3 | off 3
import { createInterface } from 'node:readline';
import { WebSocket } from 'ws';

const id = (process.argv[2] ?? '').toUpperCase();
if (process.env.APP_ENV !== 'development' || !/^C6-[0-9A-F]{8}$/.test(id)) {
  console.error('Usage: npm run try -- C6-XXXXXXXX [https://address of the server] [remove]');
  process.exit(1);
}
const args = process.argv.slice(3);
const base = (args.find((a) => a !== 'remove') ?? `http://localhost:${process.env.PORT || 3000}`).replace(/\/+$/, '');
let token = '';
async function call(method: string, path: string, body?: unknown) {
  const r = await fetch(base + path, {
    method,
    headers: { 'content-type': 'application/json', ...(token ? { authorization: `Bearer ${token}` } : {}) },
    body: body === undefined ? undefined : JSON.stringify(body),
  });
  const text = await r.text();
  return { status: r.status, body: text ? JSON.parse(text) : {} };
}

// An account that only exists in the development database.
const account = { email: 'try@example.org', password: 'development only', clientName: 'npm run try' };
let r = await call('POST', '/v1/auth/login', account);
if (r.status === 401) r = await call('POST', '/v1/auth/register', account);
if (!r.body.accessToken) throw new Error(`sign-in failed: ${JSON.stringify(r)}`);
token = r.body.accessToken;

type Channel = { ch: number; cap?: string; state: string; position: number; on?: boolean };
const text = (c: Channel) => (c.cap === 'onoff' ? `light ${c.ch}: ${c.on ? 'on' : 'off'}` : `shutter ${c.ch}: ${c.state} ${c.position} %`);
const show = (d: { online: boolean; state: { channels: Channel[] } | null }) =>
  console.log(`${d.online ? 'online ' : 'offline'} ${(d.state?.channels ?? []).map((c) => `| ${text(c)} `).join('')}`);

if (args.includes('remove')) {
  const { status } = await call('DELETE', `/v1/devices/${id}`);
  console.log(status === 204 ? 'Removed. The app can add it now.' : status === 404 ? 'It is not in the trial account.' : `Not removed (${status}).`);
  process.exit(0);
}

const device = await call('GET', `/v1/devices/${id}`);
if (device.status === 200) show(device.body);
if (device.status !== 200 || !device.body.online) {
  const { bindToken } = (await call('POST', '/v1/devices/bind-token', { deviceId: id })).body;
  console.log(`\nType this in the serial monitor of the controller (within 10 minutes):\n\n  cloud ${bindToken}\n`);
}

const ws = new WebSocket(`${base.replace('http', 'ws')}/v1/live`);
ws.on('open', () => ws.send(JSON.stringify({ type: 'auth', token })));
ws.on('message', (data) => {
  const m = JSON.parse(data.toString());
  if (m.type === 'state' && m.deviceId === id) show(m);
});
ws.on('close', () => {
  console.log('The connection to the server ended (it lasts 15 minutes). Start again to continue.');
  process.exit(0);
});

for await (const line of createInterface({ input: process.stdin })) {
  const [action, ch, position] = line.trim().split(/\s+/);
  if (!action) continue;
  const channel = ch === 'all' ? 'all' : Number(ch);
  const a = await call('POST', `/v1/devices/${id}/commands`, { channel, action, ...(position ? { position: Number(position) } : {}) });
  console.log(a.status === 202 ? 'sent' : `not sent: ${a.body.error}`);
}
ws.close();
