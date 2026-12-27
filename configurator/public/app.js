import {
  BOOT_PIN, PINS, caution, deviceLine, deviceName, emptyConfig, hasShutters, nextNumber, pairingChoices,
  pairingLine, parseRefKey, partnerOf, parts, pinOwners, pinsOf, refKey, refPin, validate,
} from './model.js';

const $ = (id) => document.getElementById(id);
const state = {
  boards: [], id: null, config: null, uploaded: null, project: null,
  tried: false,  // a build was asked for: show also what was not filled in yet
  job: null,     // { id, upload, at, phase, percent, end, lines }
};
const copy = (x) => JSON.parse(JSON.stringify(x));
const escape = (s) => String(s).replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);
const gpio = (pin) => `<span class="gpio">GPIO ${pin}</span>`;

async function call(method, url, body) {
  const res = await fetch(url, body === undefined ? { method } : { method, headers: { 'content-type': 'application/json' }, body: JSON.stringify(body) });
  const data = await res.json();
  if (!res.ok) throw new Error(data.error);
  return data;
}

function showProblem(text) {
  $('problem').hidden = !text;
  $('problem').textContent = text ?? '';
}

// ------------------------------------------------------------ boards

async function loadBoards() {
  try {
    const { boards, problem } = await call('GET', '/api/boards');
    showProblem(problem);
    const changed = JSON.stringify(boards) !== JSON.stringify(state.boards);
    state.boards = boards;
    if (!state.id) {
      const first = boards.find((b) => b.port) ?? boards[0];
      if (first) return await select(first.id);
    }
    if (changed) {
      renderBoards();
      renderBar();
      if (!state.id) renderMain();
    }
  } catch {
    showProblem('אין קשר עם השרת. ודא ש-npm start רץ בתיקיית configurator');
  }
}

async function select(id) {
  await flush();
  const board = await call('GET', `/api/boards/${id}`);
  Object.assign(state, { id, config: board.config, uploaded: board.uploaded, tried: false });
  render();
}

const current = () => state.boards.find((b) => b.id === state.id);

function renderBoards() {
  $('boards').innerHTML = state.boards
    .map((b) => `<button data-board="${b.id}" aria-pressed="${b.id === state.id}">
      <span class="dot ${b.port ? 'on' : ''}"></span><span class="id">${b.id}</span>
      <span class="small muted">${b.port ? 'מחובר' : 'לא מחובר'}</span></button>`)
    .join('');
}

// ------------------------------------------------------------ saving

let timer = null;
let saving = Promise.resolve();
function changed() {
  render();
  $('saved').textContent = 'שומר…';
  clearTimeout(timer);
  timer = setTimeout(flush, 400);
}

function flush() {
  if (!timer) return saving;
  clearTimeout(timer);
  timer = null;
  const { id, config } = state;
  const body = copy(config);
  saving = saving
    .then(() => call('PUT', `/api/boards/${id}`, body))
    .then(() => ($('saved').textContent = 'נשמר'))
    .catch((e) => {
      $('saved').textContent = '';
      showProblem(`ההגדרה לא נשמרה: ${e.message}`);
    });
  return saving;
}
addEventListener('beforeunload', (e) => {
  if (timer) {
    flush();
    e.preventDefault();
  }
});

// ------------------------------------------------------------ the form

function note(checked, key, empty) {
  const error = checked.errors.find((e) => e.key === key);
  if (error && (!empty || state.tried)) return { bad: true, text: error.text };
  const warning = checked.warnings.find((w) => w.key === key);
  return warning ? { bad: false, text: warning.text.split(': ').slice(1).join(': ') } : null;
}

const noteHtml = (n, id) => (n ? `<p class="field-note ${n.bad ? 'bad' : ''}" id="${id}">${escape(n.text)}</p>` : '');

function pinSelect({ key, label, pin, use, owners, checked }) {
  const n = note(checked, key, pin === null);
  const options = PINS.map((p) => {
    const other = owners.get(p)?.find((o) => o.key !== key);
    const text = other ? `GPIO ${p} · ${other.owner}, ${other.label}` : `GPIO ${p}${caution(p, use) ? ' · זהירות' : ''}`;
    return `<option value="${p}" ${p === pin ? 'selected' : ''} ${other && p !== pin ? 'disabled' : ''}>${text}</option>`;
  });
  return `<div class="field"><span id="l-${key}">${label}</span>
    <select data-key="${key}" aria-labelledby="l-${key}" ${n ? `aria-describedby="n-${key}"` : ''} ${n?.bad ? 'aria-invalid="true"' : ''}>
      <option value="" ${pin === null ? 'selected' : ''} disabled>בחר פין</option>${options.join('')}
    </select>${noteHtml(n, `n-${key}`)}</div>`;
}

const segments = (name, value, options) => `<span class="segments" role="radiogroup">${options
  .map(([v, text]) => `<label><input type="radio" name="${name}" data-key="${name}" value="${v}" ${v === value ? 'checked' : ''}>${text}</label>`)
  .join('')}</span>`;

function deviceHtml(d, i, count, owners, checked) {
  const name = deviceName(d);
  const numberNote = note(checked, `${i}.number`, false);
  const buttons = d.kind === 'shutter'
    ? segments(`${i}.buttons`, d.buttons, [['three', 'UP, STOP, DOWN'], ['two', 'UP, DOWN'], ['none', 'בלי כפתורים']])
    : `<label class="check"><input type="checkbox" data-key="${i}.hasButton" ${d.hasButton ? 'checked' : ''}>כפתור קיר</label>`;
  return `<li class="device" data-index="${i}">
    <div class="device-head">
      <span class="grip" title="גרור כדי לשנות סדר" aria-hidden="true">⋮⋮</span>
      <h3>${name}</h3>
      <label class="small muted">מספר <input type="number" min="1" max="22" data-key="${i}.number" value="${d.number}" ${numberNote ? 'aria-invalid="true"' : ''}></label>
      <button class="icon" data-move="${i}" data-by="-1" ${i ? '' : 'disabled'} aria-label="הזז את ${name} למעלה" title="למעלה">↑</button>
      <button class="icon" data-move="${i}" data-by="1" ${i < count - 1 ? '' : 'disabled'} aria-label="הזז את ${name} למטה" title="למטה">↓</button>
      <button class="icon" data-remove="${i}" aria-label="הסר את ${name}" title="הסר">✕</button>
    </div>
    ${noteHtml(numberNote, `n-${i}.number`)}
    <div class="row" style="margin-top: 12px">${buttons}</div>
    <div class="fields">${pinsOf(d).map((p) => pinSelect({ key: `${i}.${p.field}`, label: p.label, pin: p.pin, use: p.use, owners, checked })).join('')}</div>
  </li>`;
}

function pairingHtml(c, owners, checked) {
  const two = c.pairing.length === 2;
  const choices = pairingChoices(c, two);
  const select = (ref, i) => {
    const key = `pairing.${i}`;
    const n = note(checked, key, !ref || (ref.type === 'pin' && ref.pin === null));
    const known = choices.some((x) => refKey(x.ref) === refKey(ref));
    const other = refKey(c.pairing[1 - i]);
    const existing = choices.map((x) => {
      const k = refKey(x.ref);
      return `<option value="${k}" ${k === refKey(ref) ? 'selected' : ''} ${k === other ? 'disabled' : ''}>${x.label}${x.pin === null ? '' : ` (GPIO ${x.pin})`}</option>`;
    });
    const free = PINS.filter((p) => p !== BOOT_PIN && !owners.get(p)?.some((o) => o.key !== key))
      .map((p) => `<option value="pin:${p}" ${refKey(ref) === `pin:${p}` ? 'selected' : ''}>GPIO ${p}${caution(p, 'button') ? ' · זהירות' : ''}</option>`);
    return `<div class="field"><span id="l-${key}">${two ? `כפתור ${i + 1}` : 'הכפתור'}</span>
      <select data-key="${key}" aria-labelledby="l-${key}" ${n?.bad ? 'aria-invalid="true"' : ''}>
        ${known || ref?.type === 'pin' ? '' : '<option value="" selected disabled>בחר כפתור</option>'}
        <optgroup label="כפתורים קיימים">${existing.join('')}</optgroup>
        <optgroup label="כפתור נפרד בפין פנוי">${free.join('')}</optgroup>
      </select>${noteHtml(n, `n-${key}`)}</div>`;
  };
  return `<section><h2>כפתורי חיבור (pairing)</h2>
    <p class="muted">לחיצה של 5 שניות פותחת EZ mode, ולחיצה של 10 שניות פותחת AP mode. כפתור קיים ממשיך לעבוד כרגיל.</p>
    <div class="panel">${segments('pairing.count', two ? '2' : '1', [['1', 'כפתור אחד'], ['2', 'שני כפתורים יחד']])}
      <div class="fields" style="grid-template-columns: repeat(auto-fill, minmax(min(300px, 100%), 1fr))">${c.pairing.map(select).join('')}</div>
    </div></section>`;
}

// ESP32-C6-DevKitC-1, headers J1 and J3, from Espressif's user guide.
const LEFT = ['3V3', 'RST', 4, 5, 6, 7, 0, 1, 8, 10, 11, 2, 3, '5V', 'G', 'NC'];
const RIGHT = ['G', 16, 17, 15, 23, 22, 21, 20, 19, 18, 9, 'G', 13, 12, 'G', 'NC'];

function boardHtml(owners) {
  const pad = (p) => {
    const own = owners.get(p);
    const kind = !own ? '' : own.length > 1 ? 'clash' : own[0].use === 'board' ? 'own' : 'used';
    return `<span class="pad ${kind}">${p}</span>`;
  };
  const label = (p, side) => {
    const own = owners.get(p);
    const text = own ? own.map((o) => (o.use === 'board' ? o.label : `${o.owner}, ${o.label.replace(/^כפתור (?=[A-Z])/, '')}`)).join(' / ') : p === 12 || p === 13 ? 'USB' : '';
    return `<span class="label ${side}" title="${text}">${text}</span>`;
  };
  return `<div class="board"><span></span><span class="chip">ESP32-C6</span><span></span>${LEFT.map(
    (l, i) => `${label(l, 'left')}${pad(l)}<span class="body"></span>${pad(RIGHT[i])}${label(RIGHT[i], 'right')}`,
  ).join('')}<span></span><span class="usb">USB</span><span></span></div>`;
}

function codeOf(c) {
  const p = parts(c);
  const line = (name, on) => `#define ${name} ${on ? 1 : 0}`;
  return [
    line('SC_SHUTTERS', p.shutters), line('SC_REMOTES', p.remotes), line('SC_LIGHTS', p.lights), '',
    ...c.devices.map(deviceLine), pairingLine(c),
  ].join('\n').replaceAll('null', '?');
}

function renderMain() {
  const main = $('main');
  if (!state.id) {
    main.innerHTML = `<div class="wide panel"><h2>אין בקר מחובר</h2>
      <p class="muted">חבר בקר ESP32-C6 בכבל USB לשקע שמסומן USB (לא UART). הוא יופיע כאן תוך כמה שניות.</p></div>`;
    return;
  }
  const c = state.config;
  if (!c) {
    const sketch = state.project.sketch;
    main.innerHTML = `<div class="wide panel"><h2>עוד אין הגדרה לבקר <span class="id">${state.id}</span></h2>
      <p class="muted">האפליקציה לא יכולה לקרוא מהבקר מה מוגדר בו. אם הוא כבר עובד עם השורות שבפרויקט, התחל מהן כדי לשמור על מספרי המכשירים.</p>
      <pre>${escape([...sketch.devices.map(deviceLine), pairingLine(sketch)].join('\n'))}</pre>
      <div class="row" style="margin-top: 16px"><button class="primary" data-start="sketch">התחל מהשורות שבפרויקט</button>
      <button data-start="empty">התחל מבקר ריק</button></div></div>`;
    return;
  }
  // Drawn again from the start on every change; the focus stays where it was.
  const active = document.activeElement;
  const focus = active?.dataset?.key && { key: active.dataset.key, value: active.type === 'radio' ? active.value : null };
  const owners = pinOwners(c);
  const checked = validate(c);
  const full = nextNumber(c, state.uploaded?.config) === null;
  main.innerHTML = `<div>
    <section><h2>תריסים ותאורות</h2>
      <p class="muted">הסדר כאן הוא הסדר באפליקציה ובשרת. המספר הוא הזהות של המכשיר: אל תשנה אותו במכשיר שכבר עובד.</p>
      <ol class="devices">${c.devices.map((d, i) => deviceHtml(d, i, c.devices.length, owners, checked)).join('')}</ol>
      <div class="row"><button data-add="shutter" ${full ? 'disabled' : ''}>+ תריס</button><button data-add="light" ${full ? 'disabled' : ''}>+ תאורה</button></div>
    </section>
    ${hasShutters(c) ? `<section><h2>שלטים של התריסים</h2><div class="panel">
      <label class="check"><input type="checkbox" data-key="receiver" ${c.receiver ? 'checked' : ''}>
      <span>יש מקלט 433 MHz לשלטים המקוריים</span></label>
      <p class="small muted">${c.receiver ? `המקלט מחובר ל-${gpio(2)}.` : `בלי מקלט, ${gpio(2)} פנוי וקוד השלטים לא נכנס לבקר.`}</p></div></section>` : ''}
    ${pairingHtml(c, owners, checked)}
  </div>
  <aside><section><h2>חיווט</h2><p class="small muted">ESP32-C6-DevKitC-1, מבט מלפנים</p>${boardHtml(owners)}</section>
    <section><h2>הקוד שנוצר</h2><pre>${escape(codeOf(c))}</pre></section></aside>`;
  if (focus) {
    const all = [...main.querySelectorAll('[data-key]')].filter((e) => e.dataset.key === focus.key);
    (all.find((e) => focus.value === null || e.value === focus.value) ?? all[0])?.focus();
  }
}

// ------------------------------------------------------------ build and upload

const megabytes = (n) => `${(n / 1e6).toFixed(2)}MB`;

function jobHtml(job) {
  const id = `<span class="id">${job.id}</span>`;
  if (job.end?.ok) return `<span class="good">${job.upload ? `גרסה ${job.end.version} הועלתה ל-${id}` : `הקומפילציה של ${id} הצליחה`}</span>${job.end.size ? ` <span class="muted">(${megabytes(job.end.size)})</span>` : ''}`;
  if (job.end) return `<span class="bad">${id}: ${escape(job.end.reason)}</span>`;
  const seconds = Math.round((Date.now() - job.at) / 1000);
  return job.phase === 'upload'
    ? `מעלה ל-${id}. אל תנתק את הכבל<progress max="100" ${job.percent === undefined ? '' : `value="${job.percent}"`}></progress>`
    : `מקמפל עבור ${id} (${seconds} שניות)<progress></progress>`;
}

function renderBar() {
  const bar = $('bar');
  const { config: c, job } = state;
  bar.hidden = !c && !job;
  if (bar.hidden) return;
  const running = job && !job.end;
  const errors = c ? validate(c).errors : [];
  const port = current()?.port;
  let status = '';
  if (errors.length) status = `<p><button class="link" data-goto="${errors[0].key}">${escape(errors[0].text)}</button>${errors.length > 1 ? ` <span class="muted">ועוד ${errors.length - 1}</span>` : ''}</p>`;
  else if (c && !port) status = '<p class="muted">הבקר לא מחובר, אז אפשר רק לקמפל.</p>';
  else if (c && !job) status = '<p class="muted">ההגדרה תקינה.</p>';
  const open = bar.querySelector('details')?.open;
  bar.innerHTML = `<div class="bar"><div class="state">${job ? `<div role="status">${jobHtml(job)}</div>` : ''}${running ? '' : status}</div>
    ${job ? `<details ${open ? 'open' : ''}><summary>יומן</summary></details>` : ''}
    ${c ? `<button data-build="compile" ${running ? 'disabled' : ''}>קמפל בלבד</button>
    <button class="primary" data-build="upload" ${running || !port ? 'disabled' : ''}>קמפל והעלה</button>` : ''}</div>
    ${job ? '<div class="bar" id="logbox" hidden><pre id="log" style="flex: 1; margin: 0"></pre></div>' : ''}`;
  if (job) {
    const details = bar.querySelector('details');
    const show = () => {
      $('logbox').hidden = !details.open;
      $('log').textContent = job.lines.join('\n') || 'עוד אין פלט';
      $('log').scrollTop = $('log').scrollHeight;
    };
    details.addEventListener('toggle', show);
    show();
  }
}

function goTo(key) {
  const target = [...document.querySelectorAll('[data-key]')].find((e) => e.dataset.key === key);
  target?.scrollIntoView({ block: 'center' });
  target?.focus();
}

async function build(upload) {
  const { errors } = validate(state.config);
  if (errors.length) {
    state.tried = true;
    render();
    return goTo(errors[0].key);
  }
  if (upload && !(await confirmUpload())) return;
  try {
    await flush();
    await call('POST', `/api/boards/${state.id}/build`, { config: state.config, upload });
    showProblem(null);
  } catch (e) {
    showProblem(e.message);
  }
}

// What changes on the board, before it is written.
function changesOf(c, uploaded) {
  if (!uploaded) return ['זו ההעלאה הראשונה מכאן, ולא ידוע מה יש על הבקר עכשיו. ודא שהפינים והמספרים תואמים לחיווט שלו.'];
  const out = [];
  const before = parts(uploaded.config);
  const now = parts(c);
  for (const [part, name] of [['shutters', 'התריסים'], ['remotes', 'השלטים'], ['lights', 'התאורות']])
    if (before[part] && !now[part]) out.push(`הקוד של ${name} יוסר, וההגדרות שלהם על הבקר יימחקו.`);
  const relays = (config) => new Map(config.devices.map((d) => [d.number, `${d.kind} ${pinsOf(d).filter((p) => p.use === 'relay').map((p) => p.pin)}`]));
  const old = relays(uploaded.config);
  const fresh = relays(c);
  for (const d of uploaded.config.devices) if (!fresh.has(d.number)) out.push(`${deviceName(d)} יוסר.`);
  for (const d of c.devices) if (old.has(d.number) && old.get(d.number) !== fresh.get(d.number)) out.push(`הממסרים של ${deviceName(d)} משתנים.`);
  return out;
}

function confirmUpload() {
  const dialog = $('confirm');
  const c = state.config;
  const changes = changesOf(c, state.uploaded);
  dialog.innerHTML = `<h2>להעלות לבקר <span class="id">${state.id}</span>?</h2>
    <p>הקושחה שעל הבקר תוחלף, והוא יופעל מחדש. ה-Wi-Fi והחיבור לאפליקציה נשמרים.</p>
    <pre>${escape([...c.devices.map(deviceLine), pairingLine(c)].join('\n'))}</pre>
    ${changes.length ? `<div class="notice"><ul>${changes.map((x) => `<li>${escape(x)}</li>`).join('')}</ul></div>
    <p class="small">מומלץ שהמנועים והתאורות יהיו מנותקים מהחשמל עד שתראה שכל ממסר עובד נכון.</p>` : ''}
    <form method="dialog" class="row"><button value="no" autofocus>ביטול</button><button class="primary" value="yes">קמפל והעלה</button></form>`;
  dialog.returnValue = 'no';
  dialog.showModal();
  return new Promise((resolve) => dialog.addEventListener('close', () => resolve(dialog.returnValue === 'yes'), { once: true }));
}

function listen() {
  new EventSource('/api/events').onmessage = async ({ data }) => {
    const e = JSON.parse(data);
    if (e.type === 'reset') state.job = null;
    else if (e.type === 'start') state.job = { ...e, lines: [] };
    else if (e.type === 'phase') Object.assign(state.job, { phase: e.phase, percent: undefined });
    else if (e.type === 'progress') state.job.percent = e.percent;
    else if (e.type === 'line') state.job.lines.push(e.text);
    else if (e.type === 'end') {
      state.job.end = e;
      if (e.ok && e.upload && e.id === state.id) state.uploaded = (await call('GET', `/api/boards/${e.id}`)).uploaded;
    }
    renderBar();
  };
}

// ------------------------------------------------------------ events

function render() {
  renderBoards();
  renderMain();
  renderBar();
}

function moveDevice(from, to) {
  const [d] = state.config.devices.splice(from, 1);
  state.config.devices.splice(to, 0, d);
  changed();
}

function addDevice(kind) {
  const c = state.config;
  const number = nextNumber(c, state.uploaded?.config);
  c.devices.push(kind === 'light'
    ? { kind, number, relay: null, hasButton: true, button: null }
    : { kind, number, up: null, down: null, buttons: 'three', btnUp: null, btnStop: null, btnDown: null });
  changed();
  goTo(`${c.devices.length - 1}.${kind === 'light' ? 'relay' : 'up'}`);
}

document.addEventListener('click', (e) => {
  const b = e.target.closest('button');
  if (!b) return;
  const { board, move, by, remove, add, start, build: what, goto } = b.dataset;
  if (board) select(board).catch((x) => showProblem(x.message));
  else if (move) {
    moveDevice(Number(move), Number(move) + Number(by));
    document.querySelector(`[data-move="${Number(move) + Number(by)}"][data-by="${by}"]`)?.focus();
  } else if (remove) {
    state.config.devices.splice(Number(remove), 1);
    changed();
  } else if (add) addDevice(add);
  else if (start) {
    state.config = start === 'sketch' ? copy(state.project.sketch) : emptyConfig();
    changed();
  } else if (what) build(what === 'upload');
  else if (goto) {
    state.tried = true;
    renderMain();
    goTo(goto);
  }
});

document.addEventListener('change', (e) => {
  const { key } = e.target.dataset;
  if (!key) return;
  const c = state.config;
  const { value } = e.target;
  if (key === 'receiver') c.receiver = e.target.checked;
  else if (key === 'pairing.count') c.pairing = value === '2' ? [c.pairing[0], null] : [partnerOf(c.pairing[0]) ? null : c.pairing[0]];
  else if (key.startsWith('pairing.')) {
    const i = Number(key.split('.')[1]);
    const before = partnerOf(c.pairing[i]);
    c.pairing[i] = parseRefKey(value);
    const partner = partnerOf(c.pairing[i]);
    if (partner) c.pairing[1 - i] = partner;
    else if (before) c.pairing[1 - i] = null;  // UP or DOWN alone is not possible
  } else {
    const [i, field] = key.split('.');
    const d = c.devices[i];
    if (field === 'number') {
      const number = Number.parseInt(value, 10) || 0;
      // The pairing button goes with its device.
      const clash = c.devices.some((x) => x !== d && x.number === d.number);
      if (!clash) for (const r of c.pairing) if (r?.number === d.number) r.number = number;
      d.number = number;
    } else if (field === 'hasButton') d.hasButton = e.target.checked;
    else if (field === 'buttons') d.buttons = value;
    else d[field] = Number(value);
  }
  changed();
});

// Dragging by the grip, with a mouse or a finger. Escape gives up.
let drag = null;  // { from, over }
function markDrag() {
  document.querySelectorAll('.device').forEach((d, i) => {
    d.classList.toggle('dragging', i === drag?.from);
    d.classList.toggle('over', i === drag?.over && i !== drag.from);
  });
}
const endDrag = () => {
  drag = null;
  markDrag();
};
document.addEventListener('pointerdown', (e) => {
  const grip = e.target.closest?.('.grip');
  if (!grip || e.button !== 0) return;
  e.preventDefault();
  const from = Number(grip.closest('.device').dataset.index);
  drag = { from, over: from };
  markDrag();
});
document.addEventListener('pointermove', (e) => {
  if (!drag) return;
  const over = document.elementFromPoint(e.clientX, e.clientY)?.closest('.device');
  drag.over = over ? Number(over.dataset.index) : drag.from;
  markDrag();
});
document.addEventListener('pointerup', () => {
  if (!drag) return;
  const { from, over } = drag;
  endDrag();
  if (from !== over) moveDevice(from, over);
});
document.addEventListener('pointercancel', endDrag);
document.addEventListener('keydown', (e) => e.key === 'Escape' && endDrag());

setInterval(() => {
  const running = state.job && !state.job.end;
  if (running && state.job.phase === 'compile') renderBar();
  if (!running && !document.hidden && Date.now() % 5000 < 1000) loadBoards();
}, 1000);

try {
  state.project = await call('GET', '/api/project');
  listen();
  await loadBoards();
  render();
} catch (e) {
  showProblem(e.message);
}
