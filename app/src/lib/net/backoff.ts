const MAX_BACKOFF_MS = 30000;

// 1 s, 2 s, 4 s ... capped at 30 s.
export function backoffMs(attempt: number): number {
  return Math.min(MAX_BACKOFF_MS, 1000 * 2 ** Math.min(Math.max(attempt, 0), 5));
}

// The same, up to half shorter or longer by chance. For the server: after an outage
// not all phones should come back in the same moment.
export function spreadBackoffMs(attempt: number): number {
  return Math.round(backoffMs(attempt) * (0.5 + Math.random()));
}
