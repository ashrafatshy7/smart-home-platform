// Live updates to the phones: wss://…/v1/live. The first message must be
// {"type":"auth","token":"<access token>"}; after that the server only sends.
import type { IncomingMessage, Server } from 'node:http';
import { type WebSocket, WebSocketServer } from 'ws';
import { z } from 'zod';

import type { Identity } from '../auth/auth.service.js';

const AUTH_TIMEOUT_MS = 5000;
const PING_MS = 30_000;
const hello = z.object({ type: z.literal('auth'), token: z.string().max(2000) });

type Phone = { ws: WebSocket; userId: string; sessionId: string };

export type Update = { deviceId: string; online: boolean; state: unknown };

export class LiveGateway {
  private readonly wss = new WebSocketServer({ noServer: true, maxPayload: 4096 });
  private readonly phones = new Map<string, Set<Phone>>(); // by user
  private readonly silent = new WeakSet<WebSocket>(); // has not answered the last ping
  private readonly timer = setInterval(() => this.ping(), PING_MS);

  // `verify` throws unless the token is valid.
  attach(server: Server, verify: (token: string) => Promise<Identity>, allowed: (req: IncomingMessage) => boolean) {
    server.on('upgrade', (req, socket, head) => {
      if (req.url !== '/v1/live' || !allowed(req)) return void socket.end('HTTP/1.1 404 Not Found\r\n\r\n');
      this.wss.handleUpgrade(req, socket, head, (ws) => this.accept(ws, verify));
    });
  }

  stop() {
    clearInterval(this.timer);
    for (const ws of this.wss.clients) ws.terminate();
  }

  // Ends live connections of a user: all, or those of the chosen sessions.
  drop(userId: string, which: (sessionId: string) => boolean = () => true) {
    for (const p of this.phones.get(userId) ?? []) if (which(p.sessionId)) this.end(p.ws);
  }

  private end(ws: WebSocket) {
    ws.close(4401, 'unauthorized');
  }

  private accept(ws: WebSocket, verify: (token: string) => Promise<Identity>) {
    let timer = setTimeout(() => this.end(ws), AUTH_TIMEOUT_MS);
    ws.on('close', () => clearTimeout(timer));
    ws.on('error', () => ws.terminate());
    ws.on('pong', () => this.silent.delete(ws));
    ws.once('message', async (data) => {
      // It spoke in time. When many phones come back at once the answer may take longer:
      // sending them away would only make them ask again.
      clearTimeout(timer);
      try {
        const id = await verify(hello.parse(JSON.parse(data.toString())).token);
        if (ws.readyState !== ws.OPEN) return;
        // The connection does not outlive its token: the app comes back with a new one.
        timer = setTimeout(() => this.end(ws), Math.max(0, id.expiresAt - Date.now()));
        this.add({ ws, userId: id.userId, sessionId: id.sessionId });
        ws.send(JSON.stringify({ type: 'ready' }));
      } catch {
        this.end(ws);
      }
    });
  }

  private add(p: Phone) {
    const set = this.phones.get(p.userId) ?? new Set();
    this.phones.set(p.userId, set.add(p));
    p.ws.on('close', () => {
      set.delete(p);
      if (!set.size && this.phones.get(p.userId) === set) this.phones.delete(p.userId);
    });
  }

  // The state of one device, to every phone of its owner.
  send(userId: string, u: Update) {
    this.broadcast(userId, { type: 'state', ...u });
  }

  // Devices or rooms were added, changed or removed: the phones read the lists again.
  changed(userId: string) {
    this.broadcast(userId, { type: 'changed' });
  }

  private broadcast(userId: string, message: object) {
    const text = JSON.stringify(message);
    for (const { ws } of this.phones.get(userId) ?? []) if (ws.readyState === ws.OPEN) ws.send(text);
  }

  // Finds phones that went away without a word, and lets the phones find out the same
  // about the server (an app does not see the protocol's own pings).
  private ping() {
    for (const userId of this.phones.keys()) this.broadcast(userId, { type: 'ping' });
    for (const ws of this.wss.clients) {
      if (this.silent.has(ws)) ws.terminate();
      else {
        this.silent.add(ws);
        ws.ping();
      }
    }
  }
}
