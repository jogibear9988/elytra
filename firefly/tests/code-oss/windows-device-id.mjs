/** Exercise the unchanged package and the exact caller allowed by the sample launcher. */
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { getDeviceId } from '@vscode/deviceid';
const require = createRequire(import.meta.url);
const storage = require('@vscode/deviceid/dist/storage.js');

const first = await getDeviceId();
assert.match(first, /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
assert.equal(await getDeviceId(), first);
assert.equal(await storage.getDeviceId(), first);

assert.throws(() => require('./decoy.cjs'), { code: 'ERR_MITE_UNSUPPORTED_NATIVE_ADDON' });

const replacement = 'registry-ä-🚀';
await storage.setDeviceId(replacement);
await assert.rejects(storage.setDeviceId('x'.repeat(16383)), /String too long/);
await assert.rejects(storage.setDeviceId('🚀'.repeat(4096)), /String too long/);
await assert.rejects(storage.setDeviceId(1), TypeError);
assert.equal(await getDeviceId(), replacement);
console.log('PASS original Code-OSS package, scoped native request and stored device ID');
