import { metadata } from './metadata.mjs';
console.log(import.meta.url.endsWith('/meta.mjs'));
console.log(import.meta.filename.endsWith('meta.mjs'));
console.log(import.meta.dirname.endsWith('modules'));
console.log(import.meta.main, metadata.main);
console.log(Object.getPrototypeOf(import.meta) === null);
const resolve = import.meta.resolve;

const matches = (specifier) => resolve(specifier) === new URL(specifier, import.meta.url).href;

const descriptor = Object.getOwnPropertyDescriptor(import.meta, 'resolve');
console.log(
  resolve.name,
  resolve.length,
  descriptor.enumerable,
  descriptor.writable,
  descriptor.configurable
);
console.log(
  matches('./missing.mjs?query#fragment'),
  matches('./missing/'),
  matches('.'),
  matches('..')
);
console.log(resolve('fs'), resolve('node:test'), resolve('node:unregistered-fixture'));
console.log(resolve('https://example.invalid/a/../asset'), resolve('data:text/plain,only-a-url'));
console.log(
  resolve.call({ url: 'file:///ignored/' }, './dep.mjs', 'file:///ignored/') ===
    new URL('./dep.mjs', import.meta.url).href,
  metadata.resolve('./dep.mjs') === resolve('./dep.mjs'),
  resolve({ toString: () => './missing/' }) === resolve('./missing/')
);
for (const specifier of ['./a%2fb', './%FF', Symbol(), '']) {
  try {
    resolve(specifier);
  } catch (error) {
    console.log(error.name, error.code);
  }
}
