import { defineConfig } from 'vitest/config';

export default defineConfig({
  test: {
    name: 'lynx-types',
    include: ['type-compat/**/*.test.mjs'],
    testTimeout: 60_000,
    typecheck: {},
  },
});
