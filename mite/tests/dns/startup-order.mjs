/** Check launcher state before changing it through either DNS facade. */
import assert from 'node:assert/strict';
import dns from 'node:dns';
import promises from 'node:dns/promises';

const [order, ...flags] = process.argv.slice(2);
assert.deepEqual(process.execArgv, flags);
assert.equal(dns.getDefaultResultOrder(), order);
assert.equal(promises.getDefaultResultOrder(), order);

const options = { all: true };
const observed = await promises.lookup('localhost', options);
const explicit = await promises.lookup('localhost', { ...options, order });
assert.deepEqual(observed, explicit);
const replacement = order === 'ipv4first' ? 'ipv6first' : 'ipv4first';
dns.setDefaultResultOrder(replacement);
assert.equal(promises.getDefaultResultOrder(), replacement);
assert.deepEqual(
  await promises.lookup('localhost', options),
  await promises.lookup('localhost', { ...options, order: replacement })
);
console.log('PASS DNS startup order', order);
