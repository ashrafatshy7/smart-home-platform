// The web server. It compiles code and writes to boards, so only this computer may use it:
// it listens on 127.0.0.1, and refuses requests that another web page makes.
import { createReadStream } from 'node:fs';
import { readFile, stat } from 'node:fs/promises';
import http from 'node:http';
import path from 'node:path';

import { normalize, readSketch, validate } from '../public/model.js';
import { isDeviceId } from './boards.js';
import { SKETCH, firmwareVersion } from './build.js';

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.svg': 'image/svg+xml' };
const MAX_BODY = 64 * 1024;

class HttpError extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

async function readJson(req) {
  if (!req.headers['content-type']?.startsWith('application/json')) throw new HttpError(415, 'נדרש JSON');
  let text = '';
  for await (const chunk of req.setEncoding('utf8')) {
    text += chunk;
    if (text.length > MAX_BODY) throw new HttpError(413, 'גדול מדי');
  }
  try {
    return JSON.parse(text);
  } catch {
    throw new HttpError(400, 'JSON לא תקין');
  }
}

function readConfig(raw) {
  try {
    return normalize(raw);
  } catch (e) {
    throw new HttpError(400, e.message);
  }
}

export function createApp({ store, builder, source, publicDir, listBoards }) {
  const json = (res, status, body) => {
    res.writeHead(status, { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' });
    res.end(JSON.stringify(body));
  };

  async function boards() {
    let connected = [];
    let problem = null;
    try {
      connected = await listBoards();
    } catch (e) {
      problem = e.code === 'ENOENT' ? 'arduino-cli לא מותקן. התקן אותו עם: brew install arduino-cli' : 'arduino-cli לא הצליח לקרוא את חיבורי ה-USB';
    }
    const ids = [...new Set([...connected.map((b) => b.id), ...(await store.ids())])].sort();
    return { boards: ids.map((id) => ({ id, port: connected.find((b) => b.id === id)?.port ?? null })), problem };
  }

  async function api(req, res, url) {
    const [, , what, id, action] = url.pathname.split('/');
    if (req.method === 'GET' && what === 'boards' && !id) return json(res, 200, await boards());
    if (req.method === 'GET' && what === 'project') {
      const ino = await readFile(path.join(source, `${SKETCH}.ino`), 'utf8');
      const features = await readFile(path.join(source, 'Features.h'), 'utf8');
      return json(res, 200, { version: await firmwareVersion(source), sketch: readSketch(ino, features) });
    }
    if (req.method === 'GET' && what === 'events') return events(req, res);
    if (what !== 'boards' || !isDeviceId(id)) throw new HttpError(404, 'לא נמצא');

    if (req.method === 'GET' && !action) return json(res, 200, (await store.load(id)) ?? { config: null, uploaded: null });
    if (req.method === 'PUT' && !action) {
      await store.save(id, { config: readConfig(await readJson(req)) });
      return json(res, 200, { ok: true });
    }
    if (req.method === 'POST' && action === 'build') {
      const body = await readJson(req);
      const config = readConfig(body.config);
      const { errors } = validate(config);
      if (errors.length) throw new HttpError(422, errors[0].text);
      if (builder.busy) throw new HttpError(409, 'כבר רצה פעולה. חכה שתסתיים');
      const upload = body.upload === true;
      // Not awaited: the page follows it through /api/events.
      builder.start({
        id,
        config,
        upload,
        onUploaded: ({ version }) => store.save(id, { uploaded: { at: new Date().toISOString(), version, config } }),
      });
      return json(res, 202, { ok: true });
    }
    throw new HttpError(404, 'לא נמצא');
  }

  function events(req, res) {
    res.writeHead(200, { 'content-type': 'text/event-stream', 'cache-control': 'no-store' });
    const send = (e) => res.write(`data: ${JSON.stringify(e)}\n\n`);
    send({ type: 'reset' });
    builder.events.forEach(send);
    builder.on('event', send);
    req.on('close', () => builder.off('event', send));
  }

  async function file(res, url) {
    const target = path.join(publicDir, path.normalize(decodeURIComponent(url.pathname === '/' ? '/index.html' : url.pathname)));
    const type = TYPES[path.extname(target)];
    const found = type && target.startsWith(publicDir + path.sep) && (await stat(target).catch(() => null));
    if (!found?.isFile()) throw new HttpError(404, 'לא נמצא');
    res.writeHead(200, { 'content-type': `${type}; charset=utf-8`, 'cache-control': 'no-cache' });
    createReadStream(target).pipe(res);
  }

  return http.createServer(async (req, res) => {
    try {
      // The Host check stops another site that points its own name at 127.0.0.1.
      const host = req.headers.host ?? '';
      if (!/^(localhost|127\.0\.0\.1):\d+$/.test(host)) throw new HttpError(403, 'אסור');
      if (req.headers.origin && req.headers.origin !== `http://${host}`) throw new HttpError(403, 'אסור');
      const url = new URL(req.url, `http://${host}`);
      if (url.pathname.startsWith('/api/')) await api(req, res, url);
      else if (req.method === 'GET') await file(res, url);
      else throw new HttpError(404, 'לא נמצא');
    } catch (e) {
      if (!e.status) console.error(e);
      if (!res.headersSent) json(res, e.status ?? 500, { error: e.status ? e.message : 'שגיאה בשרת. הפירוט בטרמינל' });
      else res.end();
    }
  });
}
