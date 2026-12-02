/** Verify real log bytes, rotation and the package's named ESM imports. */
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, readdirSync, rmdirSync, unlinkSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

const api = await import(
  process.argv[2] ? pathToFileURL(process.argv[2]).href : '../code_oss/spdlog-runtime.mjs'
);
const root = mkdtempSync(join(tmpdir(), 'mite-spdlog-'));
const folder = join(root, 'logs');
const file = join(folder, 'workspace.log');
const eol = process.platform === 'win32' ? '\r\n' : '\n';
try {
  api.setFlushOn(0);
  const logger = await api.createAsyncRotatingLogger('workspace', file, 2 * (4 + eol.length), 2);
  logger.clearFormatters();
  logger.trace('filtered');
  logger.info('eins');
  logger.warn('zwei');
  logger.error('drei');
  logger.critical('vier');
  logger.flush();
  assert.equal(readFileSync(file, 'utf8'), ['drei', 'vier', ''].join(eol));
  assert.deepEqual(readdirSync(folder).sort(), ['workspace.1.log', 'workspace.log']);
  assert.equal(
    readFileSync(join(folder, 'workspace.1.log'), 'utf8'),
    ['eins', 'zwei', ''].join(eol)
  );
  logger.error('fünf');
  logger.info('sechs');
  logger.warn('sieben');
  assert.deepEqual(readdirSync(folder).sort(), [
    'workspace.1.log',
    'workspace.2.log',
    'workspace.log'
  ]);
  assert.equal(readFileSync(file, 'utf8'), 'sieben' + eol);
  logger.drop();
  logger.error('dropped');
  assert.equal(readFileSync(file, 'utf8'), 'sieben' + eol);

  api.setLevel(3);
  const formatted = join(folder, 'formatted.log');
  const next = await api.createRotatingLogger('workspace', formatted, 1024, 1);
  next.setPattern('%Y-%m-%d %H:%M:%S.%e [%l] %v');
  assert.equal(next.getLevel(), 3);
  next.info('filtered');
  next.warn('Grüße');
  assert.match(
    readFileSync(formatted, 'utf8'),
    /^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3} \[warning\] Grüße\r?\n$/
  );
  next.drop();

  assert.throws(() => api.setFlushOn(10), RangeError);

  console.log('PASS Code-OSS log file bytes, filtering, bounded rotation and logger disposal');
} finally {
  if (readdirSync(root).includes('logs')) {
    for (const entry of readdirSync(folder)) {
      unlinkSync(join(folder, entry));
    }
    rmdirSync(folder);
  }
  rmdirSync(root);
}
