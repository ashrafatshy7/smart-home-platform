import { defineConfig } from 'vitest/config';

// The tests share one database and one broker: one file at a time.
export default defineConfig({
  test: { fileParallelism: false, testTimeout: 20000, hookTimeout: 30000 },
});
