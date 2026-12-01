/** Legacy constants use the same platform values as the corresponding public modules. */
import * as legacy from 'node:constants';
import { constants as files } from 'node:fs';
import { constants as os } from 'node:os';
import { builtinModules, createRequire, isBuiltin } from 'node:module';

const require = createRequire(import.meta.url);
const table = legacy.default;

const matches = (name, value) => legacy[name] === value && table[name] === value;

console.log(
  table === require('constants'),
  table === require('node:constants'),
  isBuiltin('node:constants') && builtinModules.includes('constants')
);
console.log(
  matches('O_RDONLY', files.O_RDONLY),
  matches('COPYFILE_EXCL', files.COPYFILE_EXCL),
  matches('ENOENT', os.errno.ENOENT),
  matches('SIGINT', os.signals.SIGINT)
);
console.log(
  Object.isFrozen(table),
  table.hasOwnProperty('O_RDONLY'),
  Object.getOwnPropertyDescriptor(table, 'O_RDONLY').enumerable,
  Reflect.set(table, 'O_RDONLY', 99)
);
