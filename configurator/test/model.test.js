import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import test from 'node:test';

import { PINS, caution, emptyConfig, makeFeatures, makeSketch, nextNumber, normalize, readSketch, validate } from '../public/model.js';

const firmware = path.join(import.meta.dirname, '../../esp32c6/smart_home_controller');
const ino = readFileSync(path.join(firmware, 'smart_home_controller.ino'), 'utf8');
const features = readFileSync(path.join(firmware, 'Features.h'), 'utf8');

const shutter = (number, up, down, ...b) => ({
  kind: 'shutter', number, up, down, buttons: ['none', '', 'two', 'three'][b.length],
  btnUp: b[0] ?? null, btnStop: b.length === 3 ? b[1] : null, btnDown: b.length ? b.at(-1) : null,
});
const light = (number, relay, button = null) => ({ kind: 'light', number, relay, hasButton: button !== null, button });
const boot = [{ type: 'boot' }];
const lines = (c) => makeSketch(ino, c).split('\n').filter((l) => /^static (?!sc::)/.test(l));
const keys = (c) => validate(c).errors.map((e) => e.key);

test('the lines come out in the chosen order', () => {
  const c = { receiver: true, devices: [light(3, 3), shutter(1, 0, 1, 18, 19, 20), light(4, 10, 6), shutter(2, 11, 22, 21, 23)], pairing: [{ type: 'stop', number: 1 }, { type: 'light', number: 4 }] };
  assert.deepEqual(validate(c).errors, []);
  assert.deepEqual(lines(c), [
    'static Light light3(3, Relay{3});',
    'static Shutter shutter1(1, Relays{0, 1}, Buttons{18, 19, 20});',
    'static Light light4(4, Relay{10}, Button{6});',
    'static Shutter shutter2(2, Relays{11, 22}, Buttons{21, 23});',
    'static Pairing pairing(19, 6);',
  ]);
});

test('Features.h has only the parts of the board', () => {
  const on = (c) => [...makeFeatures(features, c).matchAll(/^#define SC_\w+ ([01])$/gm)].map((m) => m[1]).join('');
  assert.equal(on({ receiver: true, devices: [shutter(1, 0, 1), light(2, 3)], pairing: boot }), '111');
  assert.equal(on({ receiver: false, devices: [shutter(1, 0, 1)], pairing: boot }), '100');
  assert.equal(on({ receiver: true, devices: [light(1, 3)], pairing: boot }), '001');  // no shutters: no remotes
});

test('the sketch of the project can be read and written back', () => {
  const c = readSketch(ino, features);
  assert.deepEqual(validate(c).errors, []);
  // Except the names of the variables, which follow the numbers.
  const unnamed = (text) => text.replace(/^(static (?:Shutter|Light)) \w+\(/gm, '$1 _(');
  assert.equal(unnamed(makeSketch(ino, c)), unnamed(ino));
  assert.equal(makeFeatures(features, c), features);
  assert.deepEqual(normalize(JSON.parse(JSON.stringify(c))), c);
});

test('pins: taken, missing, not usable', () => {
  assert.deepEqual(keys({ receiver: false, devices: [shutter(1, 0, 0)], pairing: boot }), ['0.up', '0.down']);
  assert.deepEqual(keys({ receiver: false, devices: [light(1, null)], pairing: boot }), ['0.relay']);
  for (const pin of [8, 9, 12, 13, 14, 24, 30]) assert.deepEqual(keys({ receiver: false, devices: [light(1, pin)], pairing: boot }), ['0.relay']);
  // GPIO 2 is free only without the receiver, which counts only with shutters.
  const two = (receiver) => keys({ receiver, devices: [shutter(1, 2, 3)], pairing: boot });
  assert.deepEqual([two(true), two(false)], [['0.up'], []]);
  assert.deepEqual(keys({ receiver: true, devices: [light(1, 2)], pairing: boot }), []);
  assert.deepEqual(keys(emptyConfig()), ['devices']);
});

test('numbers: once each, and a new device does not get an old one', () => {
  assert.deepEqual(keys({ receiver: false, devices: [light(1, 0), light(1, 1), light(23, 3)], pairing: boot }), ['1.number', '2.number']);
  const uploaded = { devices: [light(1, 0), light(2, 1)] };
  assert.equal(nextNumber({ devices: [light(1, 0)] }, uploaded), 3);
  assert.equal(nextNumber({ devices: [] }, null), 1);
});

test('pairing buttons', () => {
  const devices = [shutter(1, 0, 1, 18, 19, 20), shutter(2, 10, 11, 21, 23), light(3, 3)];
  const errors = (...pairing) => keys({ receiver: false, devices, pairing });
  const up = { type: 'up', number: 2 };
  const down = { type: 'down', number: 2 };
  assert.deepEqual(errors(up, down), []);
  assert.deepEqual(errors(down, up), []);
  assert.deepEqual(errors(up), ['pairing.0']);
  assert.deepEqual(errors(up, { type: 'stop', number: 1 }), ['pairing.0']);
  assert.deepEqual(errors({ type: 'up', number: 1 }), ['pairing.0']);  // would move the shutter
  assert.deepEqual(errors({ type: 'stop', number: 2 }), ['pairing.0']);  // has none
  assert.deepEqual(errors({ type: 'light', number: 3 }), ['pairing.0']);  // has none
  assert.deepEqual(errors({ type: 'stop', number: 7 }), ['pairing.0']);
  assert.deepEqual(errors({ type: 'pin', pin: 22 }), []);
  assert.deepEqual(errors({ type: 'pin', pin: 0 }), ['0.up', 'pairing.0']);
  assert.deepEqual(errors({ type: 'boot' }, { type: 'boot' }), ['pairing.1']);
  assert.deepEqual(errors(null), ['pairing.0']);
});

test('nothing but numbers gets into the code', () => {
  const evil = '0}); system("x"); //';
  assert.throws(() => normalize({ devices: [light(1, evil)], pairing: boot }));
  assert.throws(() => normalize({ devices: [light(evil, 1)], pairing: boot }));
  assert.throws(() => normalize({ devices: [], pairing: [{ type: 'pin', pin: evil }] }));
  assert.throws(() => normalize({ devices: [], pairing: [] }));
  assert.throws(() => normalize(null));
});

test('the pin rules are those of the firmware (PinRules.cpp)', () => {
  const dir = mkdtempSync(path.join(os.tmpdir(), 'pinrules-'));
  try {
    writeFileSync(path.join(dir, 'main.cpp'), `#include <cstdio>
#include "${firmware}/src/config/PinRules.h"
using namespace sc::pins;
int main() { for (int p = 0; p <= 30; ++p) printf("%d %d %d\\n", !problem(p, Use::Input), !!caution(p, Use::Input), !!caution(p, Use::Output)); }`);
    execFileSync('c++', ['-std=c++17', `-I${firmware}/test/shim`, `${dir}/main.cpp`, `${firmware}/src/config/PinRules.cpp`, '-o', `${dir}/a`]);
    execFileSync(`${dir}/a`, { encoding: 'utf8' }).trim().split('\n').forEach((line, pin) => {
      const [usable, input, output] = line.split(' ').map((x) => x === '1');
      if (pin !== 14) assert.equal(PINS.includes(pin), usable, `GPIO ${pin}`);  // 14 is on the chip, not on the module
      if (!usable) return;
      assert.equal(Boolean(caution(pin, 'button')), input, `button on GPIO ${pin}`);
      assert.equal(Boolean(caution(pin, 'relay')), output, `relay on GPIO ${pin}`);
    });
  } finally {
    rmSync(dir, { recursive: true });
  }
});
