import { ApiError } from './errors.js';

// Runs at most `max` of the given jobs at a time, the others in order of arrival.
// One that could not start within `waitMs` is refused.
export function limiter(max: number, waitMs: number) {
  let running = 0;
  const waiting = new Set<() => void>();
  return async <T>(job: () => Promise<T>): Promise<T> => {
    if (running < max) running++;
    else {
      await new Promise<void>((resolve, reject) => {
        const start = () => {
          clearTimeout(timer);
          resolve();
        };
        const timer = setTimeout(() => {
          waiting.delete(start);
          reject(new ApiError(503, 'temporarily_unavailable'));
        }, waitMs);
        waiting.add(start);
      });
    }
    try {
      return await job();
    } finally {
      // The next one takes over this place.
      const [next] = waiting;
      if (next) {
        waiting.delete(next);
        next();
      } else running--;
    }
  };
}
