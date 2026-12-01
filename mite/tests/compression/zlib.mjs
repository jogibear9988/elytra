/** Differential streaming/flush acceptance; external peers additionally verify wire formats. */
import * as zlib from 'node:zlib';
import { createRequire } from 'node:module';
const require = createRequire(import.meta.url);

const check = (condition, message) => {
  if (!condition) {
    throw Error(message);
  }
};

check(require('zlib').createDeflateRaw === zlib.createDeflateRaw, 'CJS/ESM identity');
const { crc32 } = zlib;
const digits = Uint8Array.from(Buffer.from('x123456789y'));
check(require('zlib').crc32 === crc32, 'CRC-32 CJS/ESM identity');
check(crc32('123456789') === 0xcbf43926, 'CRC-32 standard check value');
check(crc32('é') === 235179326 && crc32('\ud800') === 2339517385, 'UTF-8 conversion');
const slice = digits.subarray(1, 10);
for (const name of ['buffer', 'byteOffset', 'byteLength']) {
  Object.defineProperty(slice, name, {
    get() {
      throw Error('CRC-32 must use native view slots');
    }
  });
}
check(crc32(slice) === 0xcbf43926, 'sliced view with shadowed properties');
check(crc32(new DataView(digits.buffer, 1, 9)) === 0xcbf43926, 'DataView range');
check(crc32(new Uint16Array(digits.buffer, 2, 4)) === crc32('23456789'), 'raw element bytes');
check(crc32('56789', crc32('1234')) === 0xcbf43926, 'rolling CRC-32');
check(crc32('', 0xffffffff) === 0xffffffff, 'empty input keeps the seed');
const detached = new Uint8Array([0]);
structuredClone(detached.buffer, { transfer: [detached.buffer] });
check(crc32(detached, 13) === 13, 'detached view is empty');
const resizable = new ArrayBuffer(12, { maxByteLength: 16 });
new Uint8Array(resizable).set(digits);
const bounded = new DataView(resizable, 1, 9);
check(crc32(bounded) === 0xcbf43926, 'resizable view reads its live range');
resizable.resize(1);
check(crc32(bounded, 13) === 13, 'out-of-bounds view is empty');
if (typeof SharedArrayBuffer === 'function') {
  const view = new Uint8Array(new SharedArrayBuffer(1048580));
  view.set(digits, view.length - digits.length);
  check(crc32(view) === crc32(Uint8Array.from(view)), 'shared range across native chunks');
}
for (const [data, seed, Type, code] of [
  [digits.buffer, 0, TypeError, 'ERR_INVALID_ARG_TYPE'],
  [new Proxy(digits, {}), 0, TypeError, 'ERR_INVALID_ARG_TYPE'],
  [digits, null, TypeError, 'ERR_INVALID_ARG_TYPE'],
  [digits, 1n, TypeError, 'ERR_INVALID_ARG_TYPE'],
  ...[-1, 2 ** 32, 0.5, NaN, Infinity].map((seed) => [digits, seed, RangeError, 'ERR_OUT_OF_RANGE'])
]) {
  let failure;
  try {
    crc32(data, seed);
  } catch (error) {
    failure = error;
  }
  check(failure instanceof Type && failure.code === code, 'CRC-32 input validation ' + code);
}

const payload = Buffer.from('héllo\0😀'.repeat(32000));

const collect = (stream) =>
  new Promise((resolve, reject) => {
    const chunks = [];

    stream.on('data', (chunk) => chunks.push(chunk));

    stream.once('error', reject);

    stream.once('end', () => resolve(Buffer.concat(chunks)));
  });

for (const [compress, expand] of [
  ['DeflateRaw', 'InflateRaw'],
  ['Deflate', 'Inflate'],
  ['Gzip', 'Gunzip']
]) {
  const compressed = zlib[compress[0].toLowerCase() + compress.slice(1) + 'Sync'](payload, {
    chunkSize: 64
  });
  const decoded = zlib[expand[0].toLowerCase() + expand.slice(1) + 'Sync'](compressed, {
    chunkSize: 64
  });
  check(decoded.equals(payload), compress + ' sync');
  const encoder = zlib['create' + compress]({ chunkSize: 64, readableHighWaterMark: 128 });
  const wire = collect(encoder);
  encoder.write(payload.subarray(0, 3));
  encoder.write(payload.subarray(3, 1000));
  encoder.end(payload.subarray(1000));
  const decoder = zlib['create' + expand]({ chunkSize: 64 });
  const result = collect(decoder);
  const bytes = await wire;
  for (let i = 0; i < bytes.length; i += 13) {
    decoder.write(bytes.subarray(i, i + 13));
  }
  decoder.end();
  check((await result).equals(payload), compress + ' fragmented stream');
  const asyncResult = await new Promise((resolve, reject) =>
    zlib[compress[0].toLowerCase() + compress.slice(1)](payload, (e, r) =>
      e ? reject(e) : resolve(r)
    )
  );
  check(
    zlib[expand[0].toLowerCase() + expand.slice(1) + 'Sync'](asyncResult).equals(payload),
    'async ' + compress
  );
}
// RFC7692-style context takeover: remove/reinsert the sync-flush trailer per message.
const deflater = zlib.createDeflateRaw({ windowBits: 15 });
const inflater = zlib.createInflateRaw({ windowBits: 15 });
let encoded = [];
let decoded = [];

deflater.on('data', (c) => encoded.push(c));

inflater.on('data', (c) => decoded.push(c));

for (const text of ['abc'.repeat(4000), 'abc'.repeat(7000), 'Unicode ä 😀'.repeat(300)]) {
  deflater.write(Buffer.from(text));
  await new Promise((resolve, reject) => {
    deflater.once('error', reject);
    deflater.flush(zlib.constants.Z_SYNC_FLUSH, resolve);
  });
  const wire = Buffer.concat(encoded);
  encoded = [];
  check(wire.subarray(-4).equals(Buffer.from([0, 0, 255, 255])), 'sync flush trailer');
  inflater.write(wire.subarray(0, -4));
  inflater.write(Buffer.from([0, 0, 255, 255]));
  await new Promise((resolve, reject) => {
    inflater.once('error', reject);
    inflater.flush(resolve);
  });
  check(Buffer.concat(decoded).toString() === text, 'context takeover');
  decoded = [];
}
deflater.close();
inflater.close();
const gzip = zlib.gzipSync('one');
check(
  zlib.gunzipSync(Buffer.concat([gzip, zlib.gzipSync('two'), Buffer.alloc(8)])).toString() ===
    'onetwo',
  'gzip members/padding'
);
for (const [bytes, expected] of [
  [Buffer.from([1, 2, 3]), 'Z_DATA_ERROR'],
  [gzip.subarray(0, -2), 'Z_BUF_ERROR']
]) {
  let error;
  try {
    zlib.gunzipSync(bytes);
  } catch (e) {
    error = e;
  }
  check(error?.code === expected, 'corrupt/truncated ' + expected);
}
let tooLarge;
try {
  zlib.gunzipSync(zlib.gzipSync(payload), { maxOutputLength: 8 });
} catch (e) {
  tooLarge = e;
}
check(tooLarge?.code === 'ERR_BUFFER_TOO_LARGE', 'output limit');
console.log(
  'PASS zlib sync/async/stream formats, fragments, context takeover, members/checksum/truncation and output cap'
);
const badCRC = Buffer.from(gzip);
badCRC[badCRC.length - 8] ^= 128;
let checksum;
try {
  zlib.gunzipSync(badCRC);
} catch (error) {
  checksum = error;
}
check(checksum?.code === 'Z_DATA_ERROR', 'gzip checksum refusal');
let callbacks = 0;
await new Promise((resolve) =>
  zlib.gunzip(zlib.gzipSync(payload), { maxOutputLength: 8 }, (error) => {
    callbacks++;
    check(error?.code === 'ERR_BUFFER_TOO_LARGE', 'async output cap');
    resolve();
  })
);
check(callbacks === 1, 'async failure callback once');
for (const [encode, decode] of [
  ['gzipSync', 'gunzipSync'],
  ['deflateSync', 'inflateSync'],
  ['deflateRawSync', 'inflateRawSync']
]) {
  check(zlib[decode](zlib[encode](Buffer.alloc(0))).length === 0, 'empty ' + encode);
}
