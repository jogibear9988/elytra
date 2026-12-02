/** Workbench-style Error.prepareStackTrace receives real engine error frames. */
import assert from 'node:assert/strict';

function createError() {
  return new Error('ordinary');
}

const original = Error.prepareStackTrace;
const limit = Error.stackTraceLimit;
try {
  const cached = new Error('cached before installing the hook');
  const cachedValue = cached.stack;
  const error = createError();
  const inner = new Error('nested default trace');
  let formatting = 0;

  Error.prepareStackTrace = (actual, frames) => {
    formatting++;
    assert.equal(actual, error);
    assert.equal(typeof inner.stack, 'string');
    return { frames };
  };

  assert.equal(formatting, 0);
  assert.equal(cached.stack, cachedValue);
  const captured = error.stack;
  assert.equal(formatting, 1);
  assert.equal(error.stack, captured);
  const call = captured.frames.find((value) => value.getFunctionName() === 'createError');
  assert.ok(call);
  assert.ok(call.getFileName().endsWith('ordinary.mjs'));
  assert.ok(call.getLineNumber() > 0);
  assert.match(call.toString(), /createError/);
  error.stack = 'assigned';
  assert.equal(error.stack, 'assigned');
  console.log(
    'PASS ordinary Error lazily formats real construction frames and caches arbitrary results'
  );

  const sentinel = new Error('prepare hook failed');
  let engineError;
  try {
    Object.defineProperty(null, 'property', { value: 1 });
  } catch (error) {
    engineError = error;
  }
  assert.ok(engineError instanceof TypeError);

  Error.prepareStackTrace = () => {
    throw sentinel;
  };

  assert.throws(
    () => engineError.stack,
    (error) => error === sentinel
  );

  Error.prepareStackTrace = (actual, frames) => ({ actual, frames });

  const retry = engineError.stack;
  assert.equal(retry.actual, engineError);
  assert.ok(retry.frames.some((value) => value.getFileName()?.endsWith('ordinary.mjs')));

  Error.stackTraceLimit = 0;
  const empty = new Error('no frames').stack;
  assert.deepEqual(empty.frames, []);
  Error.stackTraceLimit = undefined;
  assert.equal(new Error('capture disabled').stack, undefined);
  console.log('PASS native thrown Error formatter retry, zero-frame capture and disabled stacks');
} finally {
  Error.prepareStackTrace = original;
  Error.stackTraceLimit = limit;
}
