/** Explicit implementation boundaries must fail before installing a partial hook. */
import { registerHooks } from 'node:module';

function check(value, label) {
  if (!value) {
    throw new Error(label);
  }
}

let called = false;
try {
  registerHooks({
    resolve() {
      called = true;
    },

    load: 42
  });
  throw new Error('invalid load accepted');
} catch (error) {
  check(error.code === 'ERR_INVALID_ARG_TYPE', 'invalid load refusal');
}
await import('./value.mjs');
check(!called, 'atomic registration refusal');
// data: hook results are supported and covered by the data-modules fixture.
for (const url of [
  'mite:internal/cjs',
  'mite:internal/builtin',
  'mite:internal/host',
  'mite-host:missing',
  'https://example.invalid/x'
]) {
  const hooks = registerHooks({ resolve: () => ({ url, shortCircuit: true }) });
  try {
    await import('private-url');
    throw new Error('unsupported URL accepted');
  } catch (error) {
    check(error.code === 'ERR_UNSUPPORTED_ESM_URL_SCHEME', 'scheme refusal');
  }
  hooks.deregister();
}
const override = registerHooks({
  resolve: () => ({
    url: new URL('./value.mjs', import.meta.url).href,
    format: 'commonjs',
    shortCircuit: true
  })
});
try {
  await import('override');
  throw new Error('format override accepted');
} catch (error) {
  check(error.code === 'ERR_MITE_UNSUPPORTED_API', 'format refusal');
}
override.deregister();
const invalidLoads = [
  [async () => ({ format: 'module', source: '' }), 'ERR_INVALID_RETURN_VALUE'],
  [() => ({ format: 'module', source: '' }), 'ERR_INVALID_RETURN_PROPERTY_VALUE'],
  [() => ({ shortCircuit: true, format: 'commonjs', source: '' }), 'ERR_MITE_UNSUPPORTED_API'],
  [() => ({ shortCircuit: true, format: 'module', source: {} }), 'ERR_INVALID_ARG_TYPE']
];
for (const [index, [load, code]] of invalidLoads.entries()) {
  const registration = registerHooks({ load });
  try {
    await import(`./value.mjs?load-denial=${index}`);
    throw new Error('invalid load result accepted');
  } catch (error) {
    check(error.code === code, 'load result refusal');
  } finally {
    registration.deregister();
  }
}

const dataLimit = registerHooks({
  load() {
    return { shortCircuit: true, format: 'module', source: 'é'.repeat(2 * 1024 * 1024 + 1) };
  }
});
try {
  await import('data:text/javascript,export%20default%208');
  throw new Error('oversize transformed data module accepted');
} catch (error) {
  check(error.code === 'ERR_MITE_DATA_MODULE_LIMIT', 'transformed data budget');
} finally {
  dataLimit.deregister();
}
check(
  (await import('data:text/javascript,export%20default%208')).default === 8,
  'retry after quota'
);

const hooks = Array.from({ length: 64 }, () =>
  registerHooks({
    resolve(s, c, n) {
      return n(s, c);
    }
  })
);
try {
  registerHooks({ resolve() {} });
  throw new Error('limit accepted');
} catch (error) {
  check(error.code === 'ERR_MITE_RESOLVE_HOOK_LIMIT', 'bounded registration');
}

hooks.forEach((h) => h.deregister());

console.log(
  'PASS invalid load and unsupported format/scheme denial, private bridge protection and bounded atomic registration'
);
