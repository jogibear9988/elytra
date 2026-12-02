/** File logging for the audited Code-OSS spdlog consumer using Mite's native filesystem. */
import { appendFileSync, mkdirSync, renameSync, statSync } from 'node:fs';
import path from 'node:path';

const labels = ['trace', 'debug', 'info', 'warning', 'error', 'critical', 'off'];
const formattedPattern = '%Y-%m-%d %H:%M:%S.%e [%l] %v';
const loggers = new Map();
let defaultLevel = 2;

function logLevel(value) {
  if (!Number.isInteger(value) || value < 0 || value >= labels.length) {
    throw new RangeError('Invalid log level');
  }
  return value;
}

function fileSize(file) {
  try {
    return statSync(file).size;
  } catch (error) {
    if (error.code === 'ENOENT') {
      return 0;
    }
    throw error;
  }
}

function archiveName(file, index) {
  const extension = path.extname(file);
  return file.slice(0, file.length - extension.length) + '.' + index + extension;
}

function rotate(file, count) {
  for (let index = count; index > 0; index--) {
    const source = index === 1 ? file : archiveName(file, index - 1);
    try {
      renameSync(source, archiveName(file, index));
    } catch (error) {
      if (error.code !== 'ENOENT') {
        throw error;
      }
    }
  }
}

function timestamp() {
  const now = new Date();

  const pad = (value, width = 2) => String(value).padStart(width, '0');

  return (
    `${pad(now.getFullYear(), 4)}-${pad(now.getMonth() + 1)}-${pad(now.getDate())} ` +
    `${pad(now.getHours())}:${pad(now.getMinutes())}:${pad(now.getSeconds())}.${pad(now.getMilliseconds(), 3)}`
  );
}

export class Logger {
  #name;
  #file;
  #size;
  #files;
  #level = defaultLevel;
  #formatted = true;
  #dropped = false;

  constructor(type, name, filename, maxBytes, maxFiles) {
    if (type !== 'rotating' && type !== 'rotating_async') {
      throw new Error('Unsupported logger type: ' + type);
    }
    if (typeof name !== 'string' || typeof filename !== 'string' || !filename) {
      throw new TypeError('Expected a logger name and file path');
    }
    if (
      !Number.isSafeInteger(maxBytes) ||
      maxBytes < 1 ||
      !Number.isInteger(maxFiles) ||
      maxFiles < 1 ||
      maxFiles > 64
    ) {
      throw new RangeError('Invalid file rotation limits');
    }
    if (loggers.has(name)) {
      throw new Error('Logger already exists: ' + name);
    }
    this.#name = name;
    this.#file = path.resolve(filename);
    this.#size = maxBytes;
    this.#files = maxFiles;
    mkdirSync(path.dirname(this.#file), { recursive: true });
    appendFileSync(this.#file, '');
    loggers.set(name, this);
  }

  #write(level, message) {
    if (this.#dropped || level < this.#level) {
      return;
    }
    if (typeof message !== 'string') {
      throw new TypeError('Expected a log message string');
    }
    const prefix = this.#formatted ? `${timestamp()} [${labels[level]}] ` : '';
    const line = prefix + message + (process.platform === 'win32' ? '\r\n' : '\n');
    const size = fileSize(this.#file);
    if (size && size + Buffer.byteLength(line) > this.#size) {
      rotate(this.#file, this.#files);
    }
    appendFileSync(this.#file, line);
  }

  trace(message) {
    this.#write(0, message);
  }

  debug(message) {
    this.#write(1, message);
  }

  info(message) {
    this.#write(2, message);
  }

  warn(message) {
    this.#write(3, message);
  }

  error(message) {
    this.#write(4, message);
  }

  critical(message) {
    this.#write(5, message);
  }

  getLevel() {
    return this.#level;
  }

  setLevel(value) {
    this.#level = logLevel(value);
  }

  setPattern(pattern) {
    if (pattern !== formattedPattern) {
      throw new Error('Unsupported logger format pattern');
    }
    this.#formatted = true;
  }

  clearFormatters() {
    this.#formatted = false;
  }

  // Every message is submitted to the filesystem before the call returns.
  flush() {}

  drop() {
    if (!this.#dropped) {
      this.#dropped = true;
      loggers.delete(this.#name);
    }
  }
}

export function setLevel(value) {
  defaultLevel = logLevel(value);
  for (const logger of loggers.values()) {
    logger.setLevel(defaultLevel);
  }
}

export function setFlushOn(value) {
  // Eager writes satisfy all supported flush thresholds.
  logLevel(value);
}

export async function createRotatingLogger(name, filename, maxBytes, maxFiles) {
  return new Logger('rotating', name, filename, maxBytes, maxFiles);
}

export async function createAsyncRotatingLogger(name, filename, maxBytes, maxFiles) {
  return new Logger('rotating_async', name, filename, maxBytes, maxFiles);
}
