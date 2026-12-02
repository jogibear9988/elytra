/** Parcel's subscription binding backed by Mite's native recursive filesystem watcher. */
import { watch } from 'node:fs';
import { lstat, readFile, readdir, realpath, writeFile } from 'node:fs/promises';
import path from 'node:path';

const subscriptions = new Map();
const maxEntries = 200000;
const maxPending = 4096;
const maxDepth = 128;

function within(root, candidate) {
  const relative = path.relative(root, candidate);
  return relative !== '..' && !relative.startsWith('..' + path.sep) && !path.isAbsolute(relative);
}

function ignores(root, options) {
  const paths = options.ignorePaths ?? [];
  const rules = (options.ignoreGlobs ?? []).map((source) => new RegExp(source));
  return (candidate) =>
    paths.some((item) => within(item, candidate)) ||
    rules.some((rule) => rule.test(path.relative(root, candidate).split(path.sep).join('/')));
}

async function entry(candidate) {
  try {
    const stat = await lstat(candidate);
    return {
      directory: stat.isDirectory(),
      fingerprint: [stat.dev, stat.ino, stat.mode, stat.size, stat.mtimeMs, stat.ctimeMs].join(':')
    };
  } catch (error) {
    if (error.code === 'ENOENT' || error.code === 'ENOTDIR') {
      return undefined;
    }
    throw error;
  }
}

async function collect(root, ignore, entries, depth = 0) {
  if (depth > maxDepth || entries.size >= maxEntries) {
    throw Error('Workspace watcher inventory exceeds its limit');
  }
  if (ignore(root)) {
    return;
  }
  const stat = await entry(root);
  if (!stat) {
    return;
  }
  entries.set(root, stat);
  if (!stat.directory) {
    return;
  }
  let children;
  try {
    children = await readdir(root);
  } catch (error) {
    if (error.code === 'ENOENT' || error.code === 'ENOTDIR') {
      entries.delete(root);
      return;
    }
    throw error;
  }
  for (const child of children) {
    await collect(path.join(root, child), ignore, entries, depth + 1);
  }
}

function reconcile(previous, next, events) {
  for (const [file, stat] of previous) {
    const current = next.get(file);
    if (!current) {
      events.push({ path: file, type: 'delete' });
    } else if (current.fingerprint !== stat.fingerprint) {
      events.push({ path: file, type: 'update' });
    }
  }
  for (const file of next.keys()) {
    if (!previous.has(file)) {
      events.push({ path: file, type: 'create' });
    }
  }
}

function supportedBackend(options) {
  const expected = process.platform === 'win32' ? 'windows' : 'fs-events';
  if (
    !['darwin', 'win32'].includes(process.platform) ||
    (options.backend && options.backend !== expected)
  ) {
    const error = Error('Native recursive workspace watches are unavailable for this backend');
    error.code = 'ERR_MITE_UNSUPPORTED_API';
    throw error;
  }
}

export async function subscribe(root, callback, options) {
  supportedBackend(options);
  let entries = new Map();
  let active = true;
  let initialized = false;
  let running = false;
  let timer;
  let failure;
  const pending = new Set();
  const ignore = ignores(root, options);
  const physicalRoot = await realpath(root);

  function close() {
    active = false;
    clearTimeout(timer);
    watcher.close();
    pending.clear();
    if (subscriptions.get(root)?.get(callback) === close) {
      subscriptions.get(root).delete(callback);
      if (subscriptions.get(root).size === 0) {
        subscriptions.delete(root);
      }
    }
  }

  function fail(error) {
    if (!active) {
      return;
    }
    failure = error;
    close();
    if (initialized) {
      callback(error, []);
    }
  }

  function schedule() {
    if (active && initialized && !running && timer === undefined && pending.size) {
      timer = setTimeout(flush, 30);
    }
  }

  async function flush() {
    timer = undefined;
    running = true;
    const queue = [...pending];
    pending.clear();
    const events = [];
    try {
      for (const file of queue) {
        if (!active) {
          return;
        }

        // Skip children whose directory vanished or was replaced by a symlink.
        const parent = await realpath(path.dirname(file)).catch((error) => {
          if (error.code === 'ENOENT' || error.code === 'ENOTDIR') {
            return undefined;
          }
          throw error;
        });
        const next = new Map();
        if (file === root || (parent && within(physicalRoot, parent))) {
          await collect(file, ignore, next);
        }

        const previous = new Map();
        const old = entries.get(file);
        if (old?.directory) {
          for (const [candidate, stat] of entries) {
            if (within(file, candidate)) {
              previous.set(candidate, stat);
              entries.delete(candidate);
            }
          }
        } else if (old) {
          previous.set(file, old);
          entries.delete(file);
        }

        if (entries.size + next.size > maxEntries) {
          throw Error('Workspace watcher inventory exceeds its limit');
        }
        for (const [candidate, stat] of next) {
          entries.set(candidate, stat);
        }
        reconcile(previous, next, events);
      }
    } catch (error) {
      fail(error);
    } finally {
      running = false;
      schedule();
    }
    if (active && events.length) {
      callback(null, events);
    }
  }

  const watcher = watch(root, { recursive: true }, (_kind, name) => {
    if (!active) {
      return;
    }
    if (!name || pending.size >= maxPending) {
      pending.clear();
      pending.add(root);
    } else if (!pending.has(root)) {
      const file = path.resolve(root, name);
      if (within(root, file) && !ignore(file)) {
        pending.add(file);
      }
    }
    schedule();
  });
  watcher.on('error', fail);
  try {
    await collect(root, ignore, entries);
    if (failure) {
      throw failure;
    }
    if (!entries.get(root)?.directory) {
      throw Error('Workspace watcher root is not a directory');
    }
    const current = subscriptions.get(root) ?? new Map();
    current.get(callback)?.();
    current.set(callback, close);
    subscriptions.set(root, current);
    initialized = true;
    schedule();
  } catch (error) {
    close();
    throw error;
  }
}

export async function unsubscribe(root, callback) {
  subscriptions.get(root)?.get(callback)?.();
}

export async function writeSnapshot(root, filename, options) {
  const entries = new Map();
  await collect(root, ignores(root, options), entries);
  await writeFile(filename, JSON.stringify([...entries]));
  return filename;
}

export async function getEventsSince(root, filename, options) {
  const previous = new Map(JSON.parse(await readFile(filename, 'utf8')));
  if (previous.size > maxEntries || [...previous.keys()].some((file) => !within(root, file))) {
    throw Error('Invalid workspace watcher snapshot');
  }
  const next = new Map();
  await collect(root, ignores(root, options), next);
  const events = [];
  reconcile(previous, next, events);
  return events;
}
