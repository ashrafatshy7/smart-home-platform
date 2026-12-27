import assert from 'node:assert/strict';
import { chmodSync, existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import test, { after, before, beforeEach } from 'node:test';

import { createApp } from '../lib/app.js';
import { BoardStore, boardOfPort } from '../lib/boards.js';
import { Builder } from '../lib/build.js';

// arduino-cli is replaced by a script that writes down how it was called.
const dir = mkdtempSync(path.join(os.tmpdir(), 'configurator-'));
const command = path.join(dir, 'arduino-cli');
const calls = path.join(dir, 'calls');
const source = path.join(import.meta.dirname, '../../esp32c6/smart_home_controller');
const A = 'C6-AABBCCDD';
const config = { receiver: false, devices: [{ kind: 'light', number: 1, relay: 3, hasButton: false, button: null }], pairing: [{ type: 'boot' }] };
let connected, store, builder, server, base;

const fake = (body) => {
  writeFileSync(command, `#!/bin/sh\necho "$@" >> "${calls}"\n${body}\n`);
  chmodSync(command, 0o755);
};
const api = async (method, url, body, headers = {}) => {
  const res = await fetch(base + url, { method, headers: { 'content-type': 'application/json', ...headers }, body: body && JSON.stringify(body) });
  return { status: res.status, body: await res.json() };
};
const done = () => new Promise((resolve) => {
  const on = (e) => {
    if (e.type !== 'end') return;
    builder.off('event', on);
    resolve(e);
  };
  builder.on('event', on);
});

before(async () => {
  store = new BoardStore(path.join(dir, 'boards'));
  const listBoards = async () => connected;
  builder = new Builder({ source, buildDir: path.join(dir, 'build'), listBoards, command });
  server = createApp({ store, builder, source, publicDir: path.join(import.meta.dirname, '../public'), listBoards });
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  base = `http://127.0.0.1:${server.address().port}`;
});
beforeEach(() => {
  rmSync(calls, { force: true });
  connected = [{ id: A, port: '/dev/cu.one' }];
  fake('echo "Sketch uses 1681163 bytes"; printf "Writing at 0x1 [==] 50.0%% 1/2 bytes\\r"');
});
after(() => {
  server.closeAllConnections();
  server.close();
  rmSync(dir, { recursive: true });
});

test('a board is known by its USB serial number', () => {
  const port = (serialNumber, vid = '0x303A') => boardOfPort({ address: '/dev/x', protocol: 'serial', properties: { vid, serialNumber } });
  assert.deepEqual(port('40:4C:CA:55:E4:90'), { id: 'C6-CA55E490', port: '/dev/x' });
  assert.equal(port('578E024567', '0x1A86'), null);
  assert.equal(boardOfPort({ address: '192.168.1.2', protocol: 'network', properties: {} }), null);
});

test('compile and upload: the right port, only the needed files, and it is remembered', async () => {
  const end = done();
  assert.equal((await api('POST', `/api/boards/${A}/build`, { config, upload: true })).status, 202);
  assert.deepEqual(await end, { type: 'end', id: A, upload: true, ok: true, version: (await end).version, size: 1681163 });
  const [compile, upload] = readFileSync(calls, 'utf8').trim().split('\n');
  assert.match(compile, /^compile /);
  assert.match(upload, /^upload .*-p \/dev\/cu\.one /);
  const sketch = path.join(dir, 'build', A, 'smart_home_controller');
  assert.match(readFileSync(path.join(sketch, 'smart_home_controller.ino'), 'utf8'), /^static Light light1\(1, Relay\{3\}\);$/m);
  assert.ok(existsSync(path.join(sketch, 'src/light/Light.cpp')));
  assert.ok(!existsSync(path.join(sketch, 'src/shutter/Shutter.cpp')) && !existsSync(path.join(sketch, 'src/rf/RfReceiver.cpp')));
  assert.equal(builder.events.find((e) => e.type === 'progress').percent, 50);
  assert.deepEqual((await store.load(A)).uploaded.config, config);
});

test('no upload after a failed compilation, to another board, or without one', async () => {
  fake('echo "x.cpp:1: error: no"; exit 1');
  let result = await builder.start({ id: A, config, upload: true });
  assert.equal(result.ok, false);
  assert.doesNotMatch(readFileSync(calls, 'utf8'), /^upload/m);

  // The board is replaced by another one on the same port during the compilation.
  fake('');
  const work = builder.start({ id: A, config, upload: true });
  builder.once('event', () => (connected = [{ id: 'C6-00000001', port: '/dev/cu.one' }]));
  result = await work;
  assert.match(result.reason, /לא מחובר/);
  assert.doesNotMatch(readFileSync(calls, 'utf8'), /^upload/m);

  connected = [];
  rmSync(calls);
  result = await builder.start({ id: A, config, upload: true });
  assert.ok(!result.ok && !existsSync(calls));
});

test('a busy port is explained, and arduino-cli can be missing', async () => {
  fake('case $1 in upload) echo "port is busy"; exit 1;; esac');
  assert.match((await builder.start({ id: A, config, upload: true })).reason, /Serial Monitor/);
  const missing = new Builder({ source, buildDir: path.join(dir, 'b2'), listBoards: async () => connected, command: '/nowhere' });
  assert.match((await missing.start({ id: A, config, upload: false })).reason, /לא מותקן/);
});

test('one job at a time, and only a valid configuration', async () => {
  fake('sleep 0.3');
  const end = done();
  await api('POST', `/api/boards/${A}/build`, { config, upload: false });
  assert.equal((await api('POST', `/api/boards/${A}/build`, { config, upload: false })).status, 409);
  await end;
  const bad = { ...config, devices: [{ ...config.devices[0], relay: 8 }] };
  assert.equal((await api('POST', `/api/boards/${A}/build`, { config: bad, upload: true })).status, 422);
  assert.equal((await api('PUT', `/api/boards/${A}`, { devices: 1 })).status, 400);
});

test('drafts are saved, and saving keeps what was uploaded', async () => {
  const draft = { ...config, devices: [{ ...config.devices[0], relay: null }] };
  await store.save(A, { uploaded: { config } });
  await Promise.all([api('PUT', `/api/boards/${A}`, draft), store.save(A, { uploaded: { config, version: 'x' } })]);
  const { body } = await api('GET', `/api/boards/${A}`);
  assert.deepEqual(body, { config: draft, uploaded: { config, version: 'x' } });
});

test('other web pages and other files are refused', async () => {
  assert.equal((await api('GET', '/api/boards', undefined, { origin: 'http://evil.example' })).status, 403);
  const status = (options) => new Promise((resolve) => http.get(base, options, (res) => { res.resume(); resolve(res.statusCode); }));
  assert.equal(await status({ headers: { host: 'evil.example:80' } }), 403);
  assert.equal(await status({ path: '/..%2fserver.js' }), 404);
  assert.equal(await status({ path: '/' }), 200);
  assert.equal((await api('GET', '/api/boards/..%2f..%2fx')).status, 404);
});
