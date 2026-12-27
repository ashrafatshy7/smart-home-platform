// What a board has, the rules for it, and the lines of code that come out of it.
// Used by the page and by the server: the server never trusts what the page checked.
//
// A configuration:
//   { receiver: bool,                       the 433 MHz receiver; counts only with shutters
//     devices: [                            in the order of the sketch, which is the order everywhere
//       { kind: 'shutter', number, up, down, buttons: 'three' | 'two' | 'none', btnUp, btnStop, btnDown },
//       { kind: 'light', number, relay, hasButton, button } ],
//     pairing: [ref] or [ref, ref] }
//   A ref names a button, so it follows when the button gets another pin:
//     { type: 'stop' | 'up' | 'down' | 'light', number }   a button of that device
//     { type: 'boot' }                                      the BOOT button
//     { type: 'pin', pin }                                  a button of its own
//   A pin that was not chosen yet is null.

export const MAX_DEVICES = 22;
export const LED_PIN = 8;
export const BOOT_PIN = 9;
export const RECEIVER_PIN = 2;
export const BUTTON_SETS = ['three', 'two', 'none'];

// GPIOs that a module brings out. 12 and 13 are USB, 24 to 30 the flash (PinRules.cpp).
export const PINS = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 15, 16, 17, 18, 19, 20, 21, 22, 23];

// Advice about a pin, or null. The same pins as caution() in PinRules.cpp (a test compares them).
export function caution(pin, use) {
  if ([4, 5, 8, 9, 15].includes(pin))
    return use === 'button'
      ? 'אם הכפתור לחוץ בזמן ההדלקה, הבקר עלול לא לעלות'
      : 'הרמה משתנה בזמן ההדלקה, והממסר עלול לקפוץ';
  if (pin === 16 || pin === 17) return 'פין של UART0. ייתכנו אותות בזמן ההדלקה';
  if (use === 'relay' && (pin === 6 || pin === 7)) return 'גבוה בזמן ההדלקה, והממסר עלול לקפוץ';
  return null;
}

export const emptyConfig = () => ({ receiver: false, devices: [], pairing: [{ type: 'boot' }] });

export const hasShutters = (c) => c.devices.some((d) => d.kind === 'shutter');
export const hasLights = (c) => c.devices.some((d) => d.kind === 'light');
export const parts = (c) => ({
  shutters: hasShutters(c),
  remotes: hasShutters(c) && c.receiver,
  lights: hasLights(c),
});

export const deviceName = (d) => `${d.kind === 'shutter' ? 'תריס' : 'תאורה'} ${d.number}`;

// The pins of a device: [{ field, pin, use, label }].
export function pinsOf(d) {
  if (d.kind === 'light') {
    const pins = [{ field: 'relay', pin: d.relay, use: 'relay', label: 'ממסר' }];
    if (d.hasButton) pins.push({ field: 'button', pin: d.button, use: 'button', label: 'כפתור' });
    return pins;
  }
  const pins = [
    { field: 'up', pin: d.up, use: 'relay', label: 'ממסר למעלה' },
    { field: 'down', pin: d.down, use: 'relay', label: 'ממסר למטה' },
  ];
  if (d.buttons !== 'none') pins.push({ field: 'btnUp', pin: d.btnUp, use: 'button', label: 'כפתור UP' });
  if (d.buttons === 'three') pins.push({ field: 'btnStop', pin: d.btnStop, use: 'button', label: 'כפתור STOP' });
  if (d.buttons !== 'none') pins.push({ field: 'btnDown', pin: d.btnDown, use: 'button', label: 'כפתור DOWN' });
  return pins;
}

// Who uses which GPIO: Map pin -> [{ owner, label, use, key }].
export function pinOwners(c) {
  const owners = new Map();
  const add = (pin, entry) => {
    if (pin === null || pin === undefined) return;
    owners.set(pin, [...(owners.get(pin) ?? []), entry]);
  };
  add(LED_PIN, { owner: 'הבקר', label: 'נורית מצב', use: 'board', key: 'led' });
  add(BOOT_PIN, { owner: 'הבקר', label: 'כפתור BOOT', use: 'board', key: 'boot' });
  if (parts(c).remotes) add(RECEIVER_PIN, { owner: 'הבקר', label: 'מקלט 433', use: 'board', key: 'receiver' });
  c.devices.forEach((d, i) => {
    for (const p of pinsOf(d)) add(p.pin, { owner: deviceName(d), label: p.label, use: p.use, key: `${i}.${p.field}` });
  });
  c.pairing.forEach((ref, i) => {
    if (ref?.type === 'pin') add(ref.pin, { owner: 'חיבור ל-Wi-Fi', label: 'כפתור נפרד', use: 'button', key: `pairing.${i}` });
  });
  return owners;
}

// ------------------------------------------------------------ pairing

export const refKey = (r) => (!r ? '' : r.type === 'pin' ? `pin:${r.pin}` : r.type === 'boot' ? 'boot' : `${r.type}:${r.number}`);

export function parseRefKey(key) {
  const [type, value] = key.split(':');
  if (type === 'boot') return { type };
  if (type === 'pin') return { type, pin: Number(value) };
  return value ? { type, number: Number(value) } : null;
}

export function refPin(c, ref) {
  if (!ref) return null;
  if (ref.type === 'boot') return BOOT_PIN;
  if (ref.type === 'pin') return ref.pin;
  const d = c.devices.find((x) => x.number === ref.number);
  if (!d) return null;
  if (ref.type === 'light') return d.kind === 'light' && d.hasButton ? d.button : null;
  if (d.kind !== 'shutter') return null;
  if (ref.type === 'stop') return d.buttons === 'three' ? d.btnStop : null;
  // UP and DOWN start a movement, except both together on a shutter without STOP.
  if (d.buttons !== 'two') return null;
  return ref.type === 'up' ? d.btnUp : d.btnDown;
}

// The buttons that can be chosen: [{ ref, label, pin }]. UP and DOWN only for two buttons.
export function pairingChoices(c, two) {
  const out = [];
  for (const d of c.devices) {
    if (d.kind === 'light') {
      if (d.hasButton) out.push({ ref: { type: 'light', number: d.number }, label: `כפתור של ${deviceName(d)}`, pin: d.button });
    } else if (d.buttons === 'three') {
      out.push({ ref: { type: 'stop', number: d.number }, label: `STOP של ${deviceName(d)}`, pin: d.btnStop });
    } else if (d.buttons === 'two' && two) {
      out.push({ ref: { type: 'up', number: d.number }, label: `UP של ${deviceName(d)}`, pin: d.btnUp });
      out.push({ ref: { type: 'down', number: d.number }, label: `DOWN של ${deviceName(d)}`, pin: d.btnDown });
    }
  }
  out.push({ ref: { type: 'boot' }, label: 'כפתור BOOT שעל הבקר', pin: BOOT_PIN });
  return out;
}

// UP or DOWN works only together with the other one of the same shutter.
export function partnerOf(ref) {
  if (ref?.type === 'up') return { type: 'down', number: ref.number };
  if (ref?.type === 'down') return { type: 'up', number: ref.number };
  return null;
}

// ------------------------------------------------------------ shape and rules

const isPin = (v) => v === null || (Number.isInteger(v) && v >= 0 && v <= 30);
const REF_TYPES = ['stop', 'up', 'down', 'light'];

// Rebuilds a configuration from untrusted JSON: only known fields with values of the right
// type. Throws when it is not a configuration at all.
export function normalize(raw) {
  const bad = (what) => {
    throw new Error(`הגדרה לא תקינה: ${what}`);
  };
  if (!raw || typeof raw !== 'object' || !Array.isArray(raw.devices) || !Array.isArray(raw.pairing)) bad('מבנה');
  if (raw.devices.length > MAX_DEVICES) bad('יותר מדי מכשירים');
  const pin = (v) => (isPin(v ?? null) ? (v ?? null) : bad('פין'));
  const devices = raw.devices.map((d) => {
    if (!Number.isInteger(d?.number)) bad('מספר מכשיר');
    if (d.kind === 'light') return { kind: 'light', number: d.number, relay: pin(d.relay), hasButton: d.hasButton === true, button: pin(d.button) };
    if (d.kind !== 'shutter' || !BUTTON_SETS.includes(d.buttons)) bad('סוג מכשיר');
    return {
      kind: 'shutter', number: d.number, up: pin(d.up), down: pin(d.down), buttons: d.buttons,
      btnUp: pin(d.btnUp), btnStop: pin(d.btnStop), btnDown: pin(d.btnDown),
    };
  });
  if (raw.pairing.length < 1 || raw.pairing.length > 2) bad('כפתורי חיבור');
  const pairing = raw.pairing.map((r) => {
    if (!r) return null;
    if (r.type === 'boot') return { type: 'boot' };
    if (r.type === 'pin') return { type: 'pin', pin: pin(r.pin) };
    if (!REF_TYPES.includes(r.type) || !Number.isInteger(r.number)) bad('כפתור חיבור');
    return { type: r.type, number: r.number };
  });
  return { receiver: raw.receiver === true, devices, pairing };
}

// { errors, warnings }, each [{ key, text }]. key is the field it belongs to ("0.up",
// "pairing.1"...), for the page.
export function validate(c) {
  const errors = [];
  const warnings = [];
  const error = (key, text) => errors.push({ key, text });
  if (!c.devices.length) error('devices', 'הוסף לפחות תריס אחד או תאורה אחת');

  const owners = pinOwners(c);
  const numbers = new Set();
  c.devices.forEach((d, i) => {
    const name = deviceName(d);
    if (d.number < 1 || d.number > MAX_DEVICES) error(`${i}.number`, `${name}: המספר חייב להיות בין 1 ל-${MAX_DEVICES}`);
    else if (numbers.has(d.number)) error(`${i}.number`, `המספר ${d.number} מופיע פעמיים`);
    numbers.add(d.number);
    for (const p of pinsOf(d)) {
      const key = `${i}.${p.field}`;
      if (p.pin === null) error(key, `${name}: בחר פין ל${p.label}`);
      else checkPin(key, `${name}, ${p.label}`, p.pin, p.use);
    }
  });

  function checkPin(key, what, pin, use) {
    if (!PINS.includes(pin)) return error(key, `${what}: אי אפשר להשתמש ב-GPIO ${pin}`);
    const other = owners.get(pin).find((o) => o.key !== key);
    if (other) return error(key, `${what}: GPIO ${pin} כבר תפוס (${other.owner}, ${other.label})`);
    const advice = caution(pin, use);
    if (advice) warnings.push({ key, text: `${what}, GPIO ${pin}: ${advice}` });
  }

  const resolved = c.pairing.map((ref, i) => {
    const key = `pairing.${i}`;
    const pin = refPin(c, ref);
    if (pin === null) error(key, ref && ref.type !== 'pin' ? 'כפתור החיבור שנבחר כבר לא קיים, או שאין לו פין' : 'בחר כפתור לחיבור ל-Wi-Fi');
    else if (ref.type === 'pin') checkPin(key, 'כפתור חיבור נפרד', pin, 'button');
    const partner = partnerOf(ref);
    if (pin !== null && partner && refKey(c.pairing[1 - i]) !== refKey(partner))
      error(key, 'UP ו-DOWN אפשריים רק יחד, שניהם של אותו תריס בלי STOP');
    return pin;
  });
  if (resolved.length === 2 && resolved[0] !== null && resolved[0] === resolved[1]) error('pairing.1', 'בחר שני כפתורים שונים');
  return { errors, warnings };
}

// The number for a new device: not one that the board already knows, because the board
// would give the new device the position and settings of the old one.
export function nextNumber(c, uploadedConfig) {
  const used = new Set(c.devices.map((d) => d.number));
  const old = new Set((uploadedConfig?.devices ?? []).map((d) => d.number));
  const all = Array.from({ length: MAX_DEVICES }, (_, i) => i + 1);
  return all.find((n) => !used.has(n) && !old.has(n)) ?? all.find((n) => !used.has(n)) ?? null;
}

// ------------------------------------------------------------ code

export function deviceLine(d) {
  if (d.kind === 'light') {
    const button = d.hasButton ? `, Button{${d.button}}` : '';
    return `static Light light${d.number}(${d.number}, Relay{${d.relay}}${button});`;
  }
  const buttons =
    d.buttons === 'three' ? `, Buttons{${d.btnUp}, ${d.btnStop}, ${d.btnDown}}` : d.buttons === 'two' ? `, Buttons{${d.btnUp}, ${d.btnDown}}` : '';
  return `static Shutter shutter${d.number}(${d.number}, Relays{${d.up}, ${d.down}}${buttons});`;
}

export const pairingLine = (c) => `static Pairing pairing(${c.pairing.map((r) => refPin(c, r) ?? '?').join(', ')});`;

const DEVICE_LINE = /^static (?:Shutter|Light) .*;.*$/;
const PAIRING_LINE = /^static Pairing .*;.*$/;

// The sketch of the project with the lines of this board.
export function makeSketch(source, c) {
  const lines = source.split('\n');
  const first = lines.findIndex((l) => DEVICE_LINE.test(l));
  if (first < 0 || lines.filter((l) => PAIRING_LINE.test(l)).length !== 1)
    throw new Error('לא נמצאו שורות הבנאים ב-smart_home_controller.ino');
  return lines
    .flatMap((l, i) => {
      if (i === first) return c.devices.map(deviceLine);
      if (DEVICE_LINE.test(l)) return [];
      return PAIRING_LINE.test(l) ? [pairingLine(c)] : [l];
    })
    .join('\n');
}

export function makeFeatures(source, c) {
  const p = parts(c);
  let out = source;
  for (const [name, on] of [['SC_SHUTTERS', p.shutters], ['SC_REMOTES', p.remotes], ['SC_LIGHTS', p.lights]]) {
    const line = new RegExp(`^#define ${name} [01]$`, 'm');
    if (!line.test(out)) throw new Error(`לא נמצא ${name} ב-Features.h`);
    out = out.replace(line, `#define ${name} ${on ? 1 : 0}`);
  }
  return out;
}

// The configuration that a sketch describes: the start for a board that already runs it.
export function readSketch(source, features) {
  const devices = [];
  let pairingPins = [BOOT_PIN];
  const ints = (s) => s.split(',').map((x) => Number(x.trim()));
  for (const line of source.split('\n')) {
    let m;
    if ((m = line.match(/^static Shutter \w+\((\d+), Relays\{([^}]*)\}(?:, Buttons\{([^}]*)\})?\);/))) {
      const [up, down] = ints(m[2]);
      const b = m[3] ? ints(m[3]) : [];
      devices.push({
        kind: 'shutter', number: Number(m[1]), up, down, buttons: ['none', 'none', 'two', 'three'][b.length],
        btnUp: b[0] ?? null, btnStop: b.length === 3 ? b[1] : null, btnDown: b.length ? b[b.length - 1] : null,
      });
    } else if ((m = line.match(/^static Light \w+\((\d+), Relay\{(\d+)\}(?:, Button\{(\d+)\})?\);/))) {
      devices.push({ kind: 'light', number: Number(m[1]), relay: Number(m[2]), hasButton: Boolean(m[3]), button: m[3] ? Number(m[3]) : null });
    } else if ((m = line.match(/^static Pairing \w+\(([^)]*)\);/))) {
      pairingPins = ints(m[1]);
    }
  }
  const c = { receiver: /^#define SC_REMOTES 1$/m.test(features), devices, pairing: [] };
  const choices = pairingChoices(c, true);
  c.pairing = pairingPins.map((pin) => choices.find((x) => x.pin === pin)?.ref ?? { type: 'pin', pin });
  return c;
}
