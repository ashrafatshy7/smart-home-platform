// Handles what the controllers report. One controller's reports are never handled at
// the same time, so an old "online" cannot end up over a newer "offline". Different
// controllers do not wait for each other, up to `limit` of them at once: the rest of
// the database connections stay free for the phones.
import type { Report } from './bus.js';

type Waiting = { status?: Report; state?: Report };

export class ReportQueue {
  // By device. Every report is complete, so only the newest of each kind has to wait:
  // the queue cannot grow beyond the number of devices.
  private readonly waiting = new Map<string, Waiting>();
  private readonly busy = new Set<string>();
  private idle: (() => void)[] = [];

  constructor(
    private readonly limit: number,
    private readonly handle: (r: Report) => Promise<void>,
  ) {}

  add(r: Report) {
    const w = this.waiting.get(r.deviceId) ?? {};
    this.waiting.set(r.deviceId, w);
    if (!('rev' in r)) w.status = r;
    else if (!w.state || !('rev' in w.state) || r.rev >= w.state.rev) w.state = r;
    this.next();
  }

  // Resolves when everything was handled.
  async drained() {
    if (this.busy.size || this.waiting.size) await new Promise<void>((r) => this.idle.push(r));
  }

  private next() {
    for (const [id, w] of this.waiting) {
      if (this.busy.size >= this.limit) return;
      if (this.busy.has(id)) continue;
      this.waiting.delete(id);
      this.busy.add(id);
      void this.run(id, w);
    }
    if (!this.busy.size) for (const done of this.idle.splice(0)) done();
  }

  private async run(id: string, w: Waiting) {
    for (const r of [w.status, w.state]) {
      if (!r) continue;
      try {
        await this.handle(r);
      } catch (e) {
        console.error('mqtt message:', (e as Error).message);
      }
    }
    this.busy.delete(id);
    this.next();
  }
}
