/** Browser-level acceptance for picked files, capability IPC, and real writable streams. */
import { app, BrowserWindow, session, WebContentsView } from 'firefly';
import { readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { checkWorkerWpt, loadWorkerWpt } from './worker-wpt.mjs';

const wptRoot = process.env.ELYTRA_TEST_OPFS_WPT_ROOT;
const workerWpt = wptRoot ? loadWorkerWpt(wptRoot) : undefined;

app.setPath('userData', process.env.ELYTRA_TEST_PROFILE);

const workerSource = `
const check = (value, message) => { if (!value) throw Error(message); };
try {
  const directory = await navigator.storage.getDirectory();
  const initialUsage = (await navigator.storage.estimate()).usage;
  const file = await directory.getFileHandle('worker.txt', { create: true });
  const status = await navigator.permissions.query({ name: 'file-system', handle: file, mode: 'readwrite' });
  check(status instanceof PermissionStatus && status.state === 'granted', 'worker reports its origin-private write grant');
  const access = await file.createSyncAccessHandle();
  check(access instanceof FileSystemSyncAccessHandle, 'sync handle type');
  let lockError;
  try { await file.createWritable(); }
  catch (error) { lockError = error.name; }
  check(lockError === 'NoModificationAllowedError', 'unexpected state for a competing stream: ' + lockError);
  const data = new Uint8Array([120, 119, 111, 114, 107, 101, 114]);
  check(access.write(data.subarray(1), { at: 0 }) === 6, 'sync write respects view offset');
  check(access.getSize() === 6, 'sync size');
  const read = new Uint8Array(8);
  check(access.read(read.subarray(1), { at: 0 }) === 6, 'sync short read');
  check(String.fromCharCode(...read.subarray(1, 7)) === 'worker', 'sync read bytes');
  check(read[0] === 0 && read[7] === 0, 'sync read respects view boundaries');
  check(access.write(new Uint8Array(0), { at: 9 }) === 0, 'empty sync write returns the byte count');
  check(access.getSize() === 9, 'empty positioned sync write grows the file');
  const padding = new Uint8Array([255, 255, 255]);
  check(access.read(padding, { at: 6 }) === 3 && padding.every(value => value === 0), 'sync gap contains zeros');
  let quotaError;
  try { access.write(new Uint8Array(0), { at: 65 * 1024 * 1024 }); }
  catch (error) { quotaError = error.name; }
  check(quotaError === 'QuotaExceededError' && access.getSize() === 9, 'empty sync writes count against quota');
  const chunkSize = 256 * 1024;
  const multiChunk = new Uint8Array(2 * chunkSize);
  multiChunk[0] = 42;
  multiChunk[chunkSize - 1] = 43;
  multiChunk[chunkSize] = 44;
  multiChunk[multiChunk.length - 1] = 31;
  quotaError = undefined;
  try { access.write(multiChunk, { at: 64 * 1024 * 1024 - 384 * 1024 }); }
  catch (error) { quotaError = error.name; }
  check(quotaError === 'QuotaExceededError' && access.getSize() === 9, 'full write is checked before the first chunk');
  check(access.write(multiChunk, { at: 9 }) === multiChunk.length, 'successful multi-chunk write reports all bytes');
  const multiRead = new Uint8Array(multiChunk.length + 2);
  multiRead.fill(255);
  check(
    access.read(multiRead.subarray(1), { at: 9 }) === multiChunk.length,
    'multi-chunk read reports bytes through EOF'
  );
  check(
    multiRead[1] === 42 && multiRead[chunkSize] === 43 &&
      multiRead[chunkSize + 1] === 44 && multiRead[multiChunk.length] === 31,
    'read preserves bytes across the chunk boundary'
  );
  check(
    multiRead[0] === 255 && multiRead[multiRead.length - 1] === 255,
    'multi-chunk read preserves untouched buffer bytes'
  );
  access.truncate(9);
  const nearLimit = new Uint8Array(4096).fill(255);
  check(
    access.read(nearLimit, { at: Number.MAX_SAFE_INTEGER }) === 0 &&
      nearLimit.every(value => value === 255),
    'read at a valid offset beyond EOF leaves the buffer untouched'
  );
  let invalidOffset;
  try { access.read(nearLimit, { at: Number.MAX_SAFE_INTEGER + 1 }); }
  catch (error) { invalidOffset = error.name; }
  check(invalidOffset === 'TypeError', 'read rejects an unsupported starting offset');
  const eofRead = new Uint8Array([255]);
  check(access.read(eofRead, { at: 30 }) === 0 && eofRead[0] === 255, 'past EOF leaves the buffer untouched');
  check(access.write(new Uint8Array([65])) === 1 && access.getSize() === 10, 'a write after a past-EOF read appends at EOF');
  check(access.read(new Uint8Array(0), { at: 40 }) === 0, 'empty reads also clamp the cursor to EOF');
  check(access.write(new Uint8Array([66])) === 1 && access.getSize() === 11, 'a write after an empty read appends at EOF');
  const tail = new Uint8Array(2);
  check(access.read(tail, { at: 9 }) === 2 && String.fromCharCode(...tail) === 'AB', 'positioned reads preserve append order');
  access.truncate(4);
  access.flush();
  access.close();
  access.close();
  let closed = false;
  try { access.getSize(); } catch (error) { closed = error.name === 'InvalidStateError'; }
  check(closed, 'closed sync handle rejects operations');
  const readonly = await file.createSyncAccessHandle({ mode: 'read-only' });
  let denied = false;
  try { readonly.write(data); } catch (error) { denied = error.name === 'NoModificationAllowedError'; }
  check(denied, 'read-only sync handle rejects writes');
  readonly.close();
  check(await (await file.getFile()).text() === 'work', 'async read sees sync commit');
  check((await navigator.storage.estimate()).usage >= initialUsage + 4, 'worker estimate includes private file bytes');
  const prepared = await directory.getFileHandle('worker-prepared.txt', { create: true });
  const offset = 1024 * 1024;
  const seed = await prepared.createWritable();
  await seed.write({ type: 'write', position: offset, data: 'worker copy' });
  await seed.close();
  const staged = await prepared.createWritable({ keepExistingData: true });
  await staged.write('head');
  await staged.close();
  const snapshot = await prepared.getFile();
  check(await snapshot.slice(0, 4).text() === 'head' &&
    await snapshot.slice(offset).text() === 'worker copy', 'worker prepares an existing file in multiple steps');
  await directory.removeEntry(prepared.name);

  const copy = await directory.getFileHandle('worker-copied-blob.txt', { create: true });
  const copied = await copy.createWritable();
  await copied.write(snapshot);
  await copied.close();
  const copySnapshot = await copy.getFile();
  check(copySnapshot.size === snapshot.size && await copySnapshot.slice(offset).text() === 'worker copy',
    'worker can write a file-backed Blob after its source is removed');
  await directory.removeEntry(copy.name);

  if (checkPrivateMove) {
    const parent = await directory.getDirectoryHandle('pending-mutations', { create: true });
    const moved = await parent.getFileHandle('source.txt', { create: true });
    const sourceAlias = await parent.getFileHandle('source.txt');
    const destinationAlias = await parent.getFileHandle('target.txt', { create: true });
    const sibling = await parent.getFileHandle('sibling.txt', { create: true });
    const outcomes = await Promise.allSettled([
      moved.move('target.txt'),
      sourceAlias.createSyncAccessHandle(),
      destinationAlias.createWritable(),
      sibling.createSyncAccessHandle(),
    ]);
    if (outcomes[3].status === 'fulfilled') outcomes[3].value.close();
    check(outcomes[0].status === 'fulfilled' && outcomes[3].status === 'fulfilled',
      'pending move succeeds without blocking its unaffected sibling');
    check(outcomes.slice(1, 3).every(outcome =>
      outcome.status === 'rejected' && outcome.reason.name === 'NoModificationAllowedError'),
      'pending move excludes opens through both source and destination aliases');
    (await destinationAlias.createSyncAccessHandle()).close();

    const childDirectory = await parent.getDirectoryHandle('child', { create: true });
    const child = await childDirectory.getFileHandle('item.txt', { create: true });
    const [removal, competing] = await Promise.allSettled([
      parent.removeEntry('child', { recursive: true }),
      child.createSyncAccessHandle(),
    ]);
    check(removal.status === 'fulfilled' && competing.status === 'rejected' &&
      competing.reason.name === 'NoModificationAllowedError',
      'pending recursive removal excludes opens through descendant handles');
    // Idle aliases outnumber the browser's descriptor budget. A live writer
    // must keep its own grant until publication, even while aliases reopen.
    const liveWriter = await destinationAlias.createWritable({ mode: 'exclusive' });
    const aliases = [];
    for (let index = 0; index < 260; ++index) {
      aliases.push(await parent.getFileHandle('target.txt'));
    }
    await liveWriter.write('still open');
    await liveWriter.close();
    check(await (await aliases[0].getFile()).text() === 'still open' &&
      await aliases.at(-1).isSameEntry(aliases[0]),
      'retained worker aliases reopen after an active writer publishes');
    await directory.removeEntry('pending-mutations', { recursive: true });
  }

  globalThis.retainedAccess = await file.createSyncAccessHandle();
  postMessage({ ok: true });
} catch (error) {
  postMessage({ error: error.name + ': ' + error.message });
}
`;

const cloneWorker = `
self.onmessage = async ({ data }) => {
  try {
    const file = await data.getFileHandle('private.txt');
    const handle = await file.createSyncAccessHandle();
    try {
      const buffer = new Uint8Array(7);
      handle.read(buffer);
      postMessage({ contents: String.fromCharCode(...buffer), file });
    } finally {
      handle.close();
    }
  } catch (error) {
    postMessage({ error: error.name + ': ' + error.message });
  }
};
`;

const sharedStorageWorker = `
let connectionCount = 0;
self.onconnect = ({ ports: [port] }) => {
  const connection = ++connectionCount;
  port.onmessage = async ({ data: command }) => {
    try {
      const directory = await navigator.storage.getDirectory();
      const file = await directory.getFileHandle('shared.txt', { create: true });
      if (command === 'commit') {
        const writer = await file.createWritable();
        await writer.write('shared storage');
        await writer.close();
        port.postMessage({
          connection, file,
          syncExposed: typeof file.createSyncAccessHandle !== 'undefined',
        });
      } else if (command === 'close') {
        const writer = await file.createWritable();
        await writer.write('x'.repeat(4096));
        const stagedUsage = (await navigator.storage.estimate()).usage;
        self.close();
        port.postMessage({ connection, stagedUsage });
      }
    } catch (error) {
      port.postMessage({ error: error.name + ': ' + error.message });
    }
  };
};
`;

const nativeHandleWorker = `
self.onmessage = async ({ data: handle }) => {
  try {
    postMessage({ contents: await (await handle.getFile()).text() });
  } catch (error) {
    postMessage({ error: error.name + ': ' + error.message });
  }
};
`;

const storageCode = `
function openDatabase() {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open('file-system-handle-fixture', 1);
    request.onupgradeneeded = () => request.result.createObjectStore('handles');
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}

async function persistHandle(handle, key = 'private') {
  const database = await openDatabase();
  try {
    await new Promise((resolve, reject) => {
      const transaction = database.transaction('handles', 'readwrite');
      transaction.objectStore('handles').put(handle, key);
      transaction.oncomplete = resolve;
      transaction.onerror = () => reject(transaction.error);
      transaction.onabort = () => reject(transaction.error);
    });
  } finally {
    database.close();
  }
}

async function restoreHandle(key = 'private') {
  const database = await openDatabase();
  try {
    return await new Promise((resolve, reject) => {
      const request = database.transaction('handles').objectStore('handles').get(key);
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => reject(request.error);
    });
  } finally {
    database.close();
  }
}
`;

const source = `<!doctype html><title>LOADING</title>
<button style="position:absolute;left:20px;top:20px;width:240px;height:50px">Pick</button>
<script type="module">
${storageCode}
const check = (value, message) => { if (!value) throw Error(message); };
let selected;
let rememberedNative;
let selectedDirectory;
let restoredReadStatus;
let selectedWriteStatus;
const operations = [
  async () => {
    for (const suffix of ['.foo_bar', '.foo-bar']) {
      let rejected = false;
      try { await showOpenFilePicker({ types: [{ accept: { 'text/plain': [suffix] } }] }); }
      catch (error) { rejected = error.name === 'TypeError'; }
      check(rejected, 'picker rejects unsupported suffix characters');
    }
    const pending = showOpenFilePicker({
      types: [
        { description: 'Text', accept: { 'text/plain': ['.txt'] } },
        { description: 'Images', accept: { 'image/*': [] } },
      ],
      excludeAcceptAllOption: true,
      startIn: 'documents',
    });
    let activationExpired = false;
    const expiry = setInterval(() => {
      if (!navigator.userActivation.isActive) activationExpired = true;
    }, 50);
    let handle;
    try {
      [handle] = await pending;
    } finally {
      clearInterval(expiry);
    }
    check(activationExpired, 'activation expires while selection is pending');
    check(navigator.userActivation.isActive, 'successful selection renews activation');
    check(handle instanceof FileSystemFileHandle && handle.kind === 'file', 'open handle type');
    const file = await handle.getFile();
    check(handle.name === 'selected.txt' && await file.text() === 'original', 'selected file bytes');
    check(file.lastModified === 1700000000000 && file.type === 'text/plain', 'selected file metadata');
    check(await handle.queryPermission() === 'granted', 'selected read permission');
    check(await handle.queryPermission({ mode: 'readwrite' }) === 'prompt', 'read grant can request write');
    selected = handle;
    selectedWriteStatus = await navigator.permissions.query({ name: 'file-system', handle, mode: 'readwrite' });
    check(selectedWriteStatus instanceof PermissionStatus
      && selectedWriteStatus.name === 'file-system'
      && selectedWriteStatus.state === 'prompt', 'Permissions API exposes the write status');
    check((await navigator.permissions.query({ name: 'file-system', handle })).state === 'granted',
      'Permissions API defaults to read access');
    for (const descriptor of [
      { name: 'file-system' },
      { name: 'file-system', handle: Object.create(FileSystemFileHandle.prototype) },
      { name: 'file-system', handle, mode: 'write' },
    ]) {
      let refused = false;
      try { await navigator.permissions.query(descriptor); }
      catch (error) { refused = error.name === 'TypeError'; }
      check(refused, 'Permissions API validates file-system descriptors');
    }
    rememberedNative = structuredClone(selected);
    check(rememberedNative instanceof FileSystemFileHandle, 'native clone file prototype');
    check(await rememberedNative.isSameEntry(selected), 'native clone identity');
    check(await rememberedNative.queryPermission() === 'prompt', 'native clone needs read permission');
    restoredReadStatus = await navigator.permissions.query({ name: 'file-system', handle: rememberedNative });
    check(restoredReadStatus.state === 'prompt', 'Permissions API preserves the native clone permission boundary');
    let deniedClone = false;
    try { await rememberedNative.getFile(); }
    catch (error) { deniedClone = error.name === 'NotAllowedError'; }
    check(deniedClone, 'native clone cannot read before permission');
    await persistHandle(rememberedNative, 'native');
    // No second input event: the selection itself authorizes this permission prompt.
    const changed = new Promise((resolve) => {
      restoredReadStatus.onchange = () => resolve(restoredReadStatus.state);
    });
    const permission = await rememberedNative.requestPermission();
    check(permission === 'granted' && await changed === 'granted', 'Permissions API observes the native read decision');
    check(selectedWriteStatus.state === 'prompt', 'read approval leaves the separate write status pending');
    check(await (await rememberedNative.getFile()).text() === 'original', 'restored read sees selected file');
    check(await rememberedNative.queryPermission({ mode: 'readwrite' }) === 'prompt', 'read approval does not grant write');
    let denied = false;
    try { await selected.createWritable(); } catch (error) { denied = error.name === 'NotAllowedError'; }
    check(denied, 'implicit permission request requires a gesture');
  },
  async () => {
    const recipient = new Worker('/native-handle-worker.js', { type: 'module' });
    const observed = await new Promise((resolve, reject) => {
      recipient.onmessage = ({ data }) => resolve(data);
      recipient.onmessageerror = () => reject(Error('worker could not decode the native handle'));
      recipient.onerror = (event) => reject(Error(event.message || 'native handle worker failed'));
      recipient.postMessage(rememberedNative);
    }).finally(() => recipient.terminate());
    check(observed.contents === 'original', observed.error || 'worker reads native file with remembered permission');
  },
  async () => {
    const directory = await showDirectoryPicker({ mode: 'readwrite', id: 'fixtures', startIn: selected });
    check(directory instanceof FileSystemDirectoryHandle && directory.kind === 'directory', 'directory handle type');
    const child = await directory.getFileHandle('selected.txt');
    check(await (await child.getFile()).text() === 'original', 'directory relative lookup');
    check(await child.isSameEntry(selected), 'independently acquired handles identify one file');
    check((await directory.resolve(selected)).join('/') === 'selected.txt', 'resolve independent child');
    check((await directory.resolve(directory)).length === 0, 'resolve self');
    check(await directory.queryPermission({ mode: 'readwrite' }) === 'granted', 'writable folder permission');
    const nested = await directory.getDirectoryHandle('new-folder', { create: true });
    const created = await nested.getFileHandle('new.txt', { create: true });
    check((await directory.resolve(created)).join('/') === 'new-folder/new.txt', 'resolve nested file');
    check(await nested.resolve(selected) === null, 'resolve unrelated file');
    const stream = await created.createWritable();
    await stream.write('child bytes');
    await stream.close();
    check(await (await created.getFile()).text() === 'child bytes', 'child inherits write grant');
    let count = 0;
    for await (const [name, entry] of directory) {
      check(name === entry.name, 'directory iterator pairs');
      count += 1;
    }
    check(count === 2, 'directory iterator reaches end');
    for await (const name of directory.keys()) {
      check(typeof name === 'string', 'directory keys');
      break;
    }
    for await (const entry of directory.values()) {
      check(entry instanceof FileSystemHandle, 'directory values');
      break;
    }
    let refusedNonEmpty = false;
    try { await directory.removeEntry('new-folder'); }
    catch (error) { refusedNonEmpty = error.name === 'InvalidModificationError'; }
    check(refusedNonEmpty, 'non-empty directory requires recursive removal');
    await directory.removeEntry('new-folder', { recursive: true });
    let missing = false;
    try { await directory.getDirectoryHandle('new-folder'); }
    catch (error) { missing = error.name === 'NotFoundError'; }
    check(missing, 'recursive removal');
    selectedDirectory = directory;
  },
  async () => {
    const handle = await showSaveFilePicker({
      suggestedName: 'result',
      startIn: selectedDirectory,
      id: 'fixtures',
      types: [{ description: 'Text files', accept: { 'text/plain': ['.txt'] } }],
    });
    check(handle.name === 'result.txt', 'save name');
    const refreshedFileSystem = new URL(location.href).searchParams.has('check-direct-removal');
    let stream = await handle.createWritable(refreshedFileSystem ? { mode: 'exclusive' } : {});
    if (refreshedFileSystem) {
      let conflict = false;
      try {
        const second = await handle.createWritable();
        await second.abort();
      } catch (error) {
        conflict = error.name === 'NoModificationAllowedError';
      }
      check(conflict, 'a picker-granted exclusive stream blocks another writer');
    }
    check(stream instanceof FileSystemWritableFileStream && stream instanceof WritableStream, 'writable stream type');
    await stream.write('hello world');
    await stream.seek(6);
    await stream.write(new Blob(['Elytra']));
    await stream.truncate(9);
    check(await (await handle.getFile()).text() === '', 'atomic close boundary');
    await stream.close();
    check(await (await handle.getFile()).text() === 'hello Ely', 'close commits bytes');
    stream = await handle.createWritable({ keepExistingData: true });
    const writer = stream.getWriter();
    await writer.write({ type: 'write', position: 8, data: new Uint8Array([121, 116, 114, 97]) });
    await writer.close();
    stream = await handle.createWritable();
    await new ReadableStream({
      start(controller) {
        controller.enqueue('hello Elytra');
        controller.close();
      },
    }).pipeTo(stream);
    stream = await handle.createWritable();
    await stream.write('discard');
    await stream.abort();
    check(await (await handle.getFile()).text() === 'hello Elytra', 'abort retains committed bytes');
    const invalidChunks = [
      [{ type: 'seek', position: null }, 'null seek'],
      [{ type: 'truncate' }, 'missing truncate size'],
      [{ type: 'write' }, 'missing write data'],
    ];
    if (new URL(location.href).searchParams.has('check-null-write')) {
      invalidChunks.push([null, 'null write chunk']);
    }
    for (const [chunk, message] of invalidChunks) {
      const failed = await handle.createWritable();
      await failed.write('uncommitted');
      const writer = failed.getWriter();
      let refused = false;
      try { await writer.write(chunk); } catch (error) { refused = error.name === 'TypeError'; }
      check(refused, message + ' rejects');
      let stillErrored = false;
      try { await writer.write('after error'); } catch (error) { stillErrored = error.name === 'TypeError'; }
      check(stillErrored, 'a later write rejects after ' + message);
      writer.releaseLock();
      check(await (await handle.getFile()).text() === 'hello Elytra', 'invalid command leaves committed bytes intact');
    }
    // Reopen immediately after the final errored stream as well.
    const afterError = await handle.createWritable({ keepExistingData: true });
    await afterError.close();

    if (refreshedFileSystem) {
      const firstStage = await handle.createWritable({ mode: 'siloed' });
      const secondStage = await handle.createWritable();
      await firstStage.write('first close');
      await secondStage.write('hello Elytra');
      check(await (await handle.getFile()).text() === 'hello Elytra', 'siloed writes are staged independently');
      await firstStage.close();
      check(await (await handle.getFile()).text() === 'first close', 'first siloed close publishes its own data');
      await secondStage.close();
      check(await (await handle.getFile()).text() === 'hello Elytra', 'last siloed close publishes its own data');
    }
  },
  async () => {
    const changed = new Promise((resolve) => {
      selectedWriteStatus.addEventListener('change', () => resolve(selectedWriteStatus.state), { once: true });
    });
    const stream = await selected.createWritable();
    check(await changed === 'granted', 'Permissions API observes the implicit write approval');
    await stream.write('modified with permission');
    await stream.close();
    if (new URL(location.href).searchParams.has('check-direct-removal')) {
      check(await selected.isSameEntry(rememberedNative), 'the saved file retains its clone identity');
      check(await (await rememberedNative.getFile()).text() === 'modified with permission',
        'a read-only clone sees another handle publish the file');
    }
  },
  async () => {
    let cancelled = false;
    const fresh = structuredClone(rememberedNative);
    try { await showOpenFilePicker({ id: 'restored-hint', startIn: fresh }); }
    catch (error) { cancelled = error.name === 'AbortError'; }
    check(cancelled, 'cancel rejects');
    check(!navigator.userActivation.isActive, 'cancelling does not renew activation');
  },
  async () => {
    const status = await navigator.permissions.query({
      name: 'file-system', handle: rememberedNative, mode: 'readwrite',
    });
    check(status.state === 'prompt', 'restored read grant still needs write approval');
    const changed = new Promise((resolve) => {
      status.addEventListener('change', () => resolve(status.state), { once: true });
    });
    let denied = false;
    try { await rememberedNative.createWritable(); } catch (error) { denied = error.name === 'NotAllowedError'; }
    check(denied && await changed === 'denied', 'Permissions API observes the implicit write denial');
    check((await navigator.permissions.query({ name: 'file-system', handle: rememberedNative })).state === 'granted',
      'denied write access leaves the approved read status granted');
  },
  async () => {
    const directory = await showDirectoryPicker();
    const status = await navigator.permissions.query({
      name: 'file-system', handle: directory, mode: 'readwrite',
    });
    check(status.state === 'prompt', 'directory picker defaults to read access');
    check(await directory.getFileHandle('selected.txt'), 'existing child lookup needs only read access');
    check(status.state === 'prompt', 'reading a child does not promote permission');
    let invalid = false;
    try { await directory.getFileHandle('../bad.txt', { create: true }); }
    catch (error) { invalid = error.name === 'TypeError'; }
    check(invalid && navigator.userActivation.isActive, 'invalid child does not start a permission prompt');
    const changed = new Promise((resolve) => {
      status.addEventListener('change', () => resolve(status.state), { once: true });
    });
    const file = await directory.getFileHandle('directory-prompt.txt', { create: true });
    check(await changed === 'granted', 'creating a child requests directory write permission');
    check(await file.queryPermission({ mode: 'readwrite' }) === 'granted', 'child inherits the write grant');
    await directory.getDirectoryHandle('directory-prompt-folder', { create: true });
  },
  async () => {
    const directory = await showDirectoryPicker();
    const status = await navigator.permissions.query({
      name: 'file-system', handle: directory, mode: 'readwrite',
    });
    const changed = new Promise((resolve) => {
      status.addEventListener('change', () => resolve(status.state), { once: true });
    });
    let denied = false;
    try { await directory.removeEntry('directory-prompt.txt'); }
    catch (error) { denied = error.name === 'NotAllowedError'; }
    check(denied && await changed === 'denied', 'declining a removal leaves a denied write grant');
    check(await directory.getFileHandle('directory-prompt.txt'), 'declined removal leaves the file');
  },
  async () => {
    const directory = await showDirectoryPicker();
    const status = await navigator.permissions.query({
      name: 'file-system', handle: directory, mode: 'readwrite',
    });
    check(status.state === 'prompt', 'new selection starts with a read grant');
    const changed = new Promise((resolve) => {
      status.addEventListener('change', () => resolve(status.state), { once: true });
    });
    await directory.removeEntry('directory-prompt.txt');
    check(await changed === 'granted', 'removing an entry may independently request write permission');
    let missing = false;
    try { await directory.getFileHandle('directory-prompt.txt'); }
    catch (error) { missing = error.name === 'NotFoundError'; }
    check(missing, 'approved removal deletes the file');
    await directory.removeEntry('directory-prompt-folder');
  },
];
async function checkSelectedDirectory(directoryHandle, privateRoot) {
  if (new URL(location.href).searchParams.has('check-native-removal')) {
    const large = await directoryHandle.getFileHandle('prepare-large.txt', { create: true });
    const initial = await large.createWritable();
    await initial.write('original prefix');
    const originalSize = 17 * 1024 * 1024;
    await initial.write({ type: 'write', position: originalSize - 3, data: 'end' });
    await initial.close();
    const original = await large.getFile();
    check(original instanceof File && original.size === originalSize
      && original.name === 'prepare-large.txt' && original.type === 'text/plain',
      'large file snapshot reports the captured metadata');
    const copied = await large.createWritable({ keepExistingData: true });
    await copied.seek('original prefix'.length);
    await copied.write(' retained');
    await copied.truncate('original prefix retained'.length);
    await copied.close();
    check(await (await large.getFile()).text() === 'original prefix retained',
      'preparation preserves native originals larger than sixteen MiB');
    await directoryHandle.removeEntry(large.name);
    check(await original.slice(0, 'original prefix'.length).text() === 'original prefix'
      && await original.slice(-3).text() === 'end',
      'large file stays readable after the source is replaced and removed');
    {
      const fromBuffer = new Uint8Array(await original.arrayBuffer());
      const fromBytes = await original.bytes();
      check(fromBuffer.byteLength === originalSize && fromBytes.byteLength === originalSize
        && new TextDecoder().decode(fromBytes.subarray(-3)) === 'end',
        'both materializers return the full file-backed snapshot');
      fromBuffer[0] = 0;
      check(fromBytes[0] !== 0, 'each result owns an independent writable buffer');
      fromBytes[originalSize - 1] = 0;
      check(await original.slice(-3).text() === 'end',
        'modifying materialized bytes leaves the mapped file unchanged');
    }
    const view = original.slice(0, original.size - 1);
    check(view.size === original.size - 1, 'a slice keeps the requested range');
    const reader = view.stream().getReader();
    const firstChunk = await reader.read();
    check(!firstChunk.done && firstChunk.value.byteLength <= 256 * 1024
      && new TextDecoder().decode(firstChunk.value.subarray(0, 'original prefix'.length)) === 'original prefix',
      'file-backed stream reads a bounded chunk from the retained snapshot');
    await reader.cancel();
    const byob = original.stream().getReader({ mode: 'byob' });
    const firstBytes = await byob.read(new Uint8Array('original prefix'.length));
    check(!firstBytes.done && new TextDecoder().decode(firstBytes.value) === 'original prefix',
      'file-backed stream supports BYOB requests');
    await byob.cancel();

    const wrappedBlob = new Blob([original], {
      type: 'APPLICATION/OCTET-STREAM', endings: 'native',
    });
    const wrappedFile = new File([original], 'renamed.bin', {
      type: 'TEXT/PLAIN', lastModified: 12345,
    });
    check(wrappedBlob.type === 'application/octet-stream' && wrappedFile.type === 'text/plain'
      && wrappedFile.name === 'renamed.bin' && wrappedFile.lastModified === 12345,
      'the constructors preserve their own normalized metadata');
    for (const wrapped of [wrappedBlob, wrappedFile]) {
      check(wrapped.size === originalSize && await wrapped.slice(-3).text() === 'end',
        'the constructor retains the complete snapshot after the source is removed');
      const wrappedReader = wrapped.stream().getReader();
      const chunk = await wrappedReader.read();
      check(!chunk.done && chunk.value.byteLength <= 256 * 1024,
        'a single file-backed constructor part keeps the bounded snapshot stream');
      await wrappedReader.cancel();
    }

    const mirror = await directoryHandle.getFileHandle('snapshot-copy.txt', { create: true });
    const mirrorWriter = await mirror.createWritable();
    await mirrorWriter.write({ type: 'write', position: 2, data: original });
    await mirrorWriter.close();
    const mirrorSnapshot = await mirror.getFile();
    check(mirrorSnapshot.size === originalSize + 2
      && (await mirrorSnapshot.slice(0, 2).bytes()).every(byte => byte === 0)
      && await mirrorSnapshot.slice(2, 2 + 'original prefix'.length).text() === 'original prefix'
      && await mirrorSnapshot.slice(-3).text() === 'end',
      'a positioned Blob write retains both ends of a large file-backed snapshot');
    await directoryHandle.removeEntry(mirror.name);

    const directory = await directoryHandle.getDirectoryHandle('native-remove-directory', { create: true });
    const target = await directory.getFileHandle('remove.txt', { create: true });
    const alias = await directory.getFileHandle('remove.txt');
    const neighbor = await directory.getFileHandle('neighbor.txt', { create: true });
    const writer = await target.createWritable();
    let locked;
    try {
      await target.remove();
    } catch (error) {
      locked = error.name === 'NoModificationAllowedError';
    } finally {
      await writer.abort();
    }
    check(locked, 'native removal respects an active writable stream');

    await target.remove();
    let aliasMissing;
    try {
      await alias.getFile();
    } catch (error) {
      aliasMissing = error.name === 'NotFoundError';
    }
    check(aliasMissing && (await neighbor.getFile()).name === 'neighbor.txt',
      'direct removal retires aliases and preserves siblings');
    await directory.remove({ recursive: true });
    let directoryMissing;
    try {
      await directoryHandle.getDirectoryHandle(directory.name);
    } catch (error) {
      directoryMissing = error.name === 'NotFoundError';
    }
    check(directoryMissing, 'direct recursive removal unlinks a picked directory');

    for (const root of [directoryHandle, privateRoot]) {
      const tree = await root.getDirectoryHandle('named-remove-tree', { create: true });
      const file = await tree.getFileHandle('locked.txt', { create: true });
      await tree.getFileHandle('neighbor.txt', { create: true });
      const staged = await file.createWritable();
      try {
        for (const remove of [
          () => tree.removeEntry(file.name),
          () => root.removeEntry(tree.name, { recursive: true }),
        ]) {
          let refused;
          try {
            await remove();
          } catch (error) {
            refused = error.name === 'NoModificationAllowedError';
          }
          check(refused, 'removeEntry honors active writer locks');
        }
        check((await tree.getFileHandle('neighbor.txt')).name === 'neighbor.txt',
          'a refused recursive removeEntry preserves neighboring files');
      } finally {
        await staged.abort();
      }
      await tree.removeEntry(file.name);
      let fileMissing;
      try {
        await file.getFile();
      } catch (error) {
        fileMissing = error.name === 'NotFoundError';
      }
      check(fileMissing, 'removeEntry invalidates the removed file handle');
      await root.removeEntry(tree.name, { recursive: true });
    }
  }

  if (new URL(location.href).searchParams.has('check-native-move')) {
    const file = await directoryHandle.getFileHandle('native-move-source.txt', { create: true });
    const destination = await directoryHandle.getDirectoryHandle('native-move-destination', { create: true });
    const writer = await file.createWritable();
    await writer.write('picked file contents');
    await writer.close();
    await file.move(destination);
    check((await destination.resolve(file)).join('/') === 'native-move-source.txt', 'picked move updates location');
    await file.move('native-renamed.txt');
    const renamed = await destination.getFileHandle('native-renamed.txt');
    check(file.name === renamed.name && await file.isSameEntry(renamed), 'picked move updates the live file handle');
    check(await (await renamed.getFile()).text() === 'picked file contents', 'picked move preserves bytes');
    const destinationParent = await directoryHandle.getDirectoryHandle('native-moved-directories', { create: true });
    await destination.move(destinationParent, 'relocated');
    check(destination.name === 'relocated', 'picked directory move updates the handle name');
    const nested = await destination.getFileHandle('native-renamed.txt');
    check(await (await nested.getFile()).text() === 'picked file contents', 'picked directory move preserves descendants');
    check((await destinationParent.resolve(nested)).join('/') === 'relocated/native-renamed.txt',
      'resolve uses the new directory location');
    await directoryHandle.removeEntry(destinationParent.name, { recursive: true });
  }
}

let step = 0;
let phase = 'opening origin-private storage';
try {
  check(isSecureContext, 'secure fixture origin');
  const geolocation = await navigator.permissions.query({ name: 'geolocation' });
  check(geolocation instanceof PermissionStatus && geolocation.name === 'geolocation',
    'existing origin permissions still return a PermissionStatus');
  const initialUsage = (await navigator.storage.estimate()).usage;
  const privateRoot = await navigator.storage.getDirectory();
  check(privateRoot instanceof FileSystemDirectoryHandle && privateRoot.name === '', 'origin-private root');
  const privateFile = await privateRoot.getFileHandle('private.txt', { create: true });
  const privateAlias = await privateRoot.getFileHandle('private.txt');
  phase = 'committing an origin-private write';
  const privateStream = await privateFile.createWritable();
  await privateStream.write('private contents');
  await privateStream.close();
  check(await privateAlias.isSameEntry(privateFile), 'retained alias preserves entry identity after close');
  check((await privateRoot.resolve(privateAlias)).join('/') === 'private.txt', 'retained alias resolves by locator');
  phase = 'requesting a snapshot through an origin-private alias';
  const aliasSnapshot = await privateAlias.getFile();
  phase = 'reading the alias snapshot';
  check(await aliasSnapshot.text() === 'private contents', 'retained alias reads committed contents');
  check((await navigator.storage.estimate()).usage >= initialUsage + 'private contents'.length,
    'Window estimate includes private file bytes');
  phase = 'checking origin-private quota and reopen';
  let quota = false;
  const large = await privateFile.createWritable();
  try { await large.truncate(65 * 1024 * 1024); }
  catch (error) { quota = error.name === 'QuotaExceededError'; }
  check(quota, 'origin-private quota');
  const recheck = await privateFile.createWritable({ keepExistingData: true });
  await recheck.close();
  check(await (await privateFile.getFile()).text() === 'private contents', 'quota failure retains file');

  phase = 'checking sparse origin-private writes';
  const sparseFile = await privateRoot.getFileHandle('sparse.bin', { create: true });
  const sparseStream = await sparseFile.createWritable();
  await sparseStream.write('A');
  await sparseStream.write({ type: 'write', position: 4, data: new Uint8Array(0) });
  await sparseStream.seek(1);
  await sparseStream.write('');
  await sparseStream.close();
  const sparseBytes = new Uint8Array(await (await sparseFile.getFile()).arrayBuffer());
  check(sparseBytes.join(',') === '65,0,0,0', 'empty write pads a gap without truncating existing bytes');
  const sparseOverflow = await sparseFile.createWritable();
  await sparseOverflow.seek(65 * 1024 * 1024);
  let sparseQuota = false;
  try { await sparseOverflow.write(''); } catch (error) { sparseQuota = error.name === 'QuotaExceededError'; }
  check(sparseQuota, 'quota applies to an empty write beyond end of file');
  await privateRoot.removeEntry('sparse.bin');

  phase = 'checking a large origin-private snapshot';
  const largeFile = await privateRoot.getFileHandle('large.bin', { create: true });
  const lastByte = 16 * 1024 * 1024;
  const initialLargeWriter = await largeFile.createWritable();
  await initialLargeWriter.write({ type: 'write', position: lastByte, data: 'A' });
  await initialLargeWriter.close();
  const largeWriter = await largeFile.createWritable({ keepExistingData: true });
  await largeWriter.write({ type: 'write', position: lastByte - 1, data: 'B' });
  await largeWriter.close();
  const largeSnapshot = await largeFile.getFile();
  check(largeSnapshot.size === lastByte + 1
      && await largeSnapshot.slice(lastByte - 1).text() === 'BA',
    'private snapshots and staged copies can exceed the native file limit');
  await privateRoot.removeEntry('large.bin');

  phase = 'cloning and moving origin-private handles';
  const cloned = structuredClone({ file: privateFile, repeat: privateFile, root: privateRoot });
  check(cloned.file === cloned.repeat, 'clone retains reference identity');
  check(cloned.file instanceof FileSystemFileHandle, 'clone retains file prototype');
  check(cloned.root instanceof FileSystemDirectoryHandle, 'clone retains directory prototype');
  check(cloned.file !== privateFile && await cloned.file.isSameEntry(privateFile), 'clone points to original file');
  check((await cloned.root.resolve(cloned.file)).join('/') === 'private.txt', 'clone resolves within cloned directory');
  check(await (await cloned.file.getFile()).text() === 'private contents', 'clone reads existing file');
  const fresh = structuredClone(privateFile);
  const [snapshot, permission] = await Promise.all([fresh.getFile(), fresh.queryPermission()]);
  check(await snapshot.text() === 'private contents' && permission === 'granted', 'concurrent first use of cloned handle');
  const removedFile = await privateRoot.getFileHandle('removed.txt', { create: true });
  const removed = structuredClone(removedFile);
  await privateRoot.removeEntry('removed.txt');
  let missingFromClone = false;
  try { await removed.getFile(); } catch (error) { missingFromClone = error.name === 'NotFoundError'; }
  check(missingFromClone, 'clone reports a removed private entry');
  let missingFromExisting = false;
  try { await removedFile.getFile(); } catch (error) { missingFromExisting = error.name === 'NotFoundError'; }
  check(missingFromExisting, 'existing handle reports a removed private entry');

  if (new URL(location.href).searchParams.has('check-direct-removal')) {
    const directDirectory = await privateRoot.getDirectoryHandle('remove-by-handle', { create: true });
    const directFile = await directDirectory.getFileHandle('file.txt', { create: true });
    const exclusive = await directFile.createWritable({ mode: 'exclusive' });
    const sameFile = await directDirectory.getFileHandle(directFile.name);
    let locked;
    try {
      const concurrent = await sameFile.createWritable();
      await concurrent.abort();
    } catch (error) {
      locked = error.name === 'NoModificationAllowedError';
    } finally {
      await exclusive.abort();
    }
    check(locked, 'an exclusive private writable stream blocks another file handle');
    await directFile.remove();
    let directFileMissing = false;
    try {
      await directDirectory.getFileHandle(directFile.name);
    } catch (error) {
      directFileMissing = error.name === 'NotFoundError';
    }
    check(directFileMissing, 'direct removal unlinks the selected private file');

    await directDirectory.getFileHandle('other.txt', { create: true });
    await directDirectory.remove({ recursive: true });
    const formerDirectory = await privateRoot.getDirectoryHandle('replaced-kind', { create: true });
    await privateRoot.removeEntry(formerDirectory.name);
    const replacementFile = await privateRoot.getFileHandle(formerDirectory.name, { create: true });
    check(!await formerDirectory.isSameEntry(replacementFile) &&
      !await replacementFile.isSameEntry(formerDirectory),
      'handles of different kinds are unequal even when a path has been replaced');
    await replacementFile.remove();

    const protectedDirectory = await privateRoot.getDirectoryHandle('nonrecursive-lock', { create: true });
    const protectedFile = await protectedDirectory.getFileHandle('held.txt', { create: true });
    const heldWriter = await protectedFile.createWritable();
    let removalError;
    try { await privateRoot.removeEntry(protectedDirectory.name); }
    catch (error) { removalError = error.name; }
    await heldWriter.close();
    check(removalError === 'NoModificationAllowedError', 'nonrecursive removal checks descendant locks');
    removalError = undefined;
    try { await privateRoot.removeEntry(protectedDirectory.name); }
    catch (error) { removalError = error.name; }
    check(removalError === 'InvalidModificationError', 'unlocked nonempty directory still requires recursion');
    await privateRoot.removeEntry(protectedDirectory.name, { recursive: true });

    const remaining = [];
    for await (const name of privateRoot.keys()) remaining.push(name);
    check(!remaining.includes(directDirectory.name), 'direct recursive removal unlinks the private directory');
  }

  if (new URL(location.href).searchParams.has('check-private-move')) {
    const file = await privateRoot.getFileHandle('move-source.txt', { create: true });
    const destination = await privateRoot.getDirectoryHandle('move-destination', { create: true });
    const writer = await file.createWritable();
    await writer.write('portable file move');
    await writer.close();

    await file.move(destination);
    check((await destination.resolve(file)).join('/') === 'move-source.txt', 'move keeps the name');
    await destination.getFileHandle('replacement.txt', { create: true });
    await file.move(destination, 'replacement.txt');
    check(file.name === 'replacement.txt', 'move updates the live name');
    check(await (await file.getFile()).text() === 'portable file move', 'move replaces the destination bytes');

    await file.move('renamed.txt');
    const restored = structuredClone(file);
    check(restored.name === 'renamed.txt' && await restored.isSameEntry(file), 'serialized move uses the new locator');
    check(await (await restored.getFile()).text() === 'portable file move', 'the moved handle reopens after cloning');
    const parentDirectory = await privateRoot.getDirectoryHandle('move-parent', { create: true });
    const nested = await destination.getDirectoryHandle('nested', { create: true });
    let refusedOwnDescendant = false;
    try {
      await destination.move(nested);
    } catch (error) {
      refusedOwnDescendant = error.name === 'InvalidModificationError';
    }
    check(refusedOwnDescendant, 'a private directory cannot move into itself');
    await destination.move(parentDirectory, 'relocated');
    check(destination.name === 'relocated', 'the moved directory handle exposes its new name');
    const nestedFile = await destination.getFileHandle('renamed.txt');
    check(await (await nestedFile.getFile()).text() === 'portable file move', 'the directory move preserves descendants');
    check((await parentDirectory.resolve(nestedFile)).join('/') === 'relocated/renamed.txt',
      'resolve follows the directory to its new location');
    const liveWriter = await nestedFile.createWritable({ mode: 'exclusive' });
    const aliases = [];
    for (let index = 0; index < 260; ++index) {
      aliases.push(await destination.getFileHandle(nestedFile.name));
    }
    await liveWriter.write('still open in the window');
    await liveWriter.close();
    check(await (await aliases[0].getFile()).text() === 'still open in the window' &&
      await aliases.at(-1).isSameEntry(aliases[0]),
      'retained window aliases reopen after an active writer publishes');

    const moveTarget = await destination.getFileHandle('next.txt', { create: true });
    const [moving, competing] = await Promise.allSettled([
      nestedFile.move('next.txt'),
      moveTarget.createWritable(),
    ]);
    if (competing.status === 'fulfilled') await competing.value.abort();
    check(moving.status === 'fulfilled' && competing.status === 'rejected' &&
      competing.reason.name === 'NoModificationAllowedError',
      'a pending window move excludes an open through an existing destination handle');
    const afterMove = await moveTarget.createWritable();
    await afterMove.abort();
    await privateRoot.removeEntry(parentDirectory.name, { recursive: true });
  }

  const oldDirectory = await privateRoot.getDirectoryHandle('recreated', { create: true });
  await privateRoot.removeEntry('recreated');
  const currentDirectory = await privateRoot.getDirectoryHandle('recreated', { create: true });
  const entry = await oldDirectory.getFileHandle('created.txt', { create: true });
  const names = [];
  for await (const name of currentDirectory.keys()) names.push(name);
  check(names.join(',') === entry.name, 'retained directory handle creates in the current directory');
  await oldDirectory.removeEntry(entry.name);
  await privateRoot.removeEntry('recreated');
  await persistHandle(cloned.file);

  phase = 'passing a cloned handle to a worker';
  const clone = new Worker('/clone-worker.js', { type: 'module' });
  const clonedInWorker = await new Promise((resolve, reject) => {
    clone.onmessage = ({ data }) => resolve(data);
    clone.onmessageerror = () => reject(Error('cloned worker returned an unreadable handle'));
    clone.onerror = (event) => reject(Error(event.message || 'clone worker failed'));
    clone.postMessage(cloned.root);
  }).finally(() => clone.terminate());
  check(clonedInWorker.contents === 'private', clonedInWorker.error || 'worker reads cloned handle');
  check(await clonedInWorker.file.isSameEntry(privateFile), 'worker returns a same-origin file handle');

  phase = 'checking the cross-origin handle boundary';
  const targetOrigin = new URL(location.href).searchParams.get('clone-origin');
  const frame = document.createElement('iframe');
  frame.hidden = true;
  frame.src = targetOrigin + '/clone-boundary';
  const loaded = new Promise((resolve) => frame.addEventListener('load', resolve, { once: true }));
  document.body.appendChild(frame);
  await loaded;
  const rejected = new Promise((resolve) => {
    const receive = (event) => {
      if (event.origin === targetOrigin && event.source === frame.contentWindow) {
        window.removeEventListener('message', receive);
        resolve(event.data);
      }
    };
    window.addEventListener('message', receive);
  });
  frame.contentWindow.postMessage(cloned.file, targetOrigin);
  check(await rejected === 'clone-blocked', 'different origin cannot deserialize a private file handle');
  frame.remove();



  check(typeof FileSystemFileHandle.prototype.createSyncAccessHandle === 'undefined', 'sync API hidden in Window');
  phase = 'checking synchronous file access in a dedicated worker';
  const worker = new Worker('/worker.js', { type: 'module' });
  const outcome = await new Promise((resolve, reject) => {
    worker.onmessage = (event) => resolve(event.data);
    worker.onerror = (event) => reject(Error(event.message || 'filesystem worker failed'));
  }).finally(() => worker.terminate());
  check(outcome.ok, outcome.error);
  const fromWorker = await privateRoot.getFileHandle('worker.txt');
  check(await (await fromWorker.getFile()).text() === 'work', 'worker and Window share origin storage');

  let afterTermination;
  for (let attempt = 0; attempt < 50; ++attempt) {
    try {
      afterTermination = await fromWorker.createWritable({ keepExistingData: true });
      break;
    } catch (error) {
      if (error.name !== 'NoModificationAllowedError') throw error;
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
  }
  check(afterTermination, 'terminating the worker releases its retained sync lock');
  await afterTermination.abort();

  phase = 'checking shared-worker storage';
  async function requestSharedStorage(worker, command) {
    try {
      const result = await new Promise((resolve, reject) => {
        worker.onerror = (event) => reject(Error(event.message || 'shared worker failed'));
        worker.port.onmessage = ({ data }) => resolve(data);
        worker.port.onmessageerror = () => reject(Error('shared worker returned an unreadable handle'));
        worker.port.postMessage(command);
      });
      if (result.error) throw Error(result.error);
      return result;
    } finally {
      worker.port.close();
    }
  }

  const sharedOptions = { name: 'file-access' };
  const shared = new SharedWorker('/shared-storage-worker.js', sharedOptions);
  const { file: sharedFile, connection, syncExposed } = await requestSharedStorage(shared, 'commit');
  check(connection === 1 && !syncExposed, 'shared worker has async file handles and no sync API');
  const windowSharedFile = await privateRoot.getFileHandle('shared.txt');
  check(await sharedFile.isSameEntry(windowSharedFile), 'shared worker cloned a same-origin handle');
  check(await (await windowSharedFile.getFile()).text() === 'shared storage', 'Window reads shared worker write');

  const sharedPeer = new SharedWorker('/shared-storage-worker.js', sharedOptions);
  const closedShared = await requestSharedStorage(sharedPeer, 'close');
  check(closedShared.connection === 2, 'second port reuses the same shared worker');
  check((await navigator.storage.estimate()).usage + 4096 === closedShared.stagedUsage,
    'shared worker close releases the staged bytes');
  check(await (await windowSharedFile.getFile()).text() === 'shared storage',
    'shared worker close preserves the committed file');

  const chunks = [];
  const plain = new WritableStream({ write: (chunk) => chunks.push(chunk) });
  const writer = new WritableStreamDefaultWriter(plain);
  await writer.write('base stream');
  await writer.close();
  check(chunks.join() === 'base stream', 'ordinary WritableStream still writes');

  for (const picker of [showOpenFilePicker, showDirectoryPicker, showSaveFilePicker]) {
    let rejected = false;
    try { await picker(); } catch (error) { rejected = error.name === 'SecurityError'; }
    check(rejected, 'no activation rejects');
  }
  const synthetic = new DataTransfer();
  const syntheticItem = synthetic.items.add(new File(['script'], 'synthetic.txt'));
  check(await syntheticItem.getAsFileSystemHandle() === null, 'script-created files have no native capability');
  await new Promise((resolve, reject) => {
    let hovered;
    document.addEventListener('dragover', (event) => {
      if (!event.dataTransfer.types.includes('Files'))
        return;
      event.preventDefault();
      event.dataTransfer.dropEffect = 'copy';
      hovered ??= event.dataTransfer.items[0]?.getAsFileSystemHandle();
    });
    document.addEventListener('drop', async (event) => {
      event.preventDefault();
      try {
        const [fileItem, directoryItem, largeItem] = event.dataTransfer.items;
        let pendingLarge;
        if (new URL(location.href).searchParams.has('check-large-drop')) {
          check(largeItem?.kind === 'file' && largeItem.getAsFile() === null,
            'large drop advertises a file handle without an eager File snapshot');
          check(event.dataTransfer.files.length === 1,
            'legacy files contain the small file but no placeholder for the large one');
          pendingLarge = largeItem.getAsFileSystemHandle();
        }
        const snapshot = fileItem.getAsFile();
        check(directoryItem.getAsFile() === null, 'a directory is represented by a handle');
        const [file, directory, anotherFile] = await Promise.all([
          fileItem.getAsFileSystemHandle(),
          directoryItem.getAsFileSystemHandle(),
          fileItem.getAsFileSystemHandle(),
        ]);
        check(event.isTrusted, 'native drop is trusted');
        check(await hovered === null, 'hover cannot mint handles');
        if (pendingLarge) {
          const large = await pendingLarge;
          check(large instanceof FileSystemFileHandle && large.name === 'large-drop.bin',
            'large native drop gives the selected file handle');
          const file = await large.getFile();
          check(file.size === 17 * 1024 * 1024 + 4 && await file.slice(-4).text() === 'tail',
            'large dropped file loads its full contents on demand');
        }
        check(file instanceof FileSystemFileHandle && file.name === 'selected.txt', 'dropped file handle');
        check(directory instanceof FileSystemDirectoryHandle, 'dropped directory handle');
        check(await file.isSameEntry(anotherFile), 'independent handle redemption');
        check(await (await file.getFile()).text() === 'original', 'dropped file reads native bytes');
        check(await snapshot.text() === 'original', 'legacy drop snapshot keeps its bytes');
        check(await file.queryPermission({ mode: 'readwrite' }) === 'prompt', 'drop grants read only');
        check(await (await directory.getFileHandle('selected.txt')).isSameEntry(file),
          'dropped directory can open its child');
        check(await fileItem.getAsFileSystemHandle() === null, 'drop item is inactive after event dispatch');
        resolve();
      } catch (error) {
        reject(error);
      }
    }, { once: true });
    document.title = 'DROP_READY';
  });

  const button = document.querySelector('button');
  button.onclick = async () => {
    button.disabled = true;
    try {
      phase = 'running native picker operation ' + step;
      await operations[step++]();
      if (step === operations.length) {
        phase = 'checking the native selected directory';
        await checkSelectedDirectory(selectedDirectory, privateRoot);
        document.title = 'PASS_FILE_ACCESS_IPC';
      } else {
        document.title = 'PICKER_READY_' + step;
      }
      button.disabled = false;
    } catch (error) {
      document.title = 'FAIL: ' + phase + ': ' + error.name + ': ' + error.message;
    }
  };
  document.title = 'PICKER_READY_0';
} catch (error) {
  document.title = 'FAIL: ' + phase + ': ' + error.name + ': ' + error.message;
}
</script>`;

const reloaded = (isolated = false) => `<!doctype html><title>CHECKING</title><script type="module">
${storageCode}
function check(value, message) {
  if (!value) throw Error(message);
}
try {
  const directory = await navigator.storage.getDirectory();
  const file = await directory.getFileHandle('private.txt');
  check(!${isolated}, 'another origin opened a private file');
  const stored = await restoreHandle();
  const native = await restoreHandle('native');
  check(stored instanceof FileSystemFileHandle, 'private handle did not deserialize');
  check(await stored.isSameEntry(file), 'private handle points to a different file');
  check(await (await stored.getFile()).text() === 'private contents', 'restored private contents differ');
  check(native instanceof FileSystemFileHandle, 'native handle did not deserialize');
  check(native.name === 'selected.txt', 'restored native handle name differs');
  const read = await native.queryPermission();
  check(read === 'granted', 'restored native read permission is ' + read);
  const write = await native.queryPermission({ mode: 'readwrite' });
  check(write === 'prompt', 'restored native write permission is ' + write);
  check(await (await native.getFile()).text() === 'modified with permission', 'restored native contents differ');
  document.title = 'PASS_RELOAD';
} catch (error) {
  document.title = ${isolated} && error.name === 'NotFoundError'
    ? 'PASS_ISOLATED' : 'FAIL:' + error.name + ': ' + error.message;
}
</script>`;

const reopenedProfileWorker = `
self.onmessage = async ({ data: cloned }) => {
  try {
    const directory = await navigator.storage.getDirectory();
    const file = await directory.getFileHandle('private.txt');
    if (!await file.isSameEntry(cloned)) throw Error('worker and window did not resolve the same entry');
    const sync = await file.createSyncAccessHandle();
    try {
      const expected = 'private contents after restart';
      const buffer = new Uint8Array(expected.length);
      if (sync.read(buffer) !== buffer.length || new TextDecoder().decode(buffer) !== expected) {
        throw Error('the worker did not read the previous profile bytes');
      }
      const suffix = new TextEncoder().encode(' from worker');
      if (sync.write(suffix) !== suffix.length) throw Error('the worker did not write the suffix');
      sync.flush();
    } finally {
      sync.close();
    }
    postMessage({ ok: true });
  } catch (error) {
    postMessage({ error: error.name + ': ' + error.message });
  }
};
`;

// IndexedDB on this Ladybird pin lives in the renderer. The profile on
// disk carries the origin-private files across application launches.
const reopenedProfile = `<!doctype html><title>CHECKING</title><script type="module">
try {
  const root = await navigator.storage.getDirectory();
  const handle = await root.getFileHandle('private.txt');
  const original = await handle.getFile();
  if (await original.text() !== 'private contents') throw Error('stored bytes differ');
  const writer = await handle.createWritable({ keepExistingData: true });
  await writer.seek(original.size);
  await writer.write(' after restart');
  await writer.close();
  if (await (await handle.getFile()).text() !== 'private contents after restart') {
    throw Error('reopened file did not accept a write');
  }
  const worker = new Worker('/reopen-profile-worker.js', { type: 'module' });
  try {
    const result = await new Promise((resolve, reject) => {
      worker.onmessage = ({ data }) => resolve(data);
      worker.onmessageerror = () => reject(Error('the worker could not decode the restored file handle'));
      worker.onerror = (event) => reject(Error(event.message || 'restart worker failed'));
      worker.postMessage(handle);
    });
    if (!result.ok) throw Error(result.error);
  } finally {
    worker.terminate();
  }
  if (await (await handle.getFile()).text() !== 'private contents after restart from worker') {
    throw Error('the window did not see the worker write');
  }
  document.title = 'PASS_REOPENED_PROFILE';
} catch (error) {
  document.title = 'FAIL:' + error.name + ': ' + error.message;
}
</script>`;

const otherOrigin = createServer((request, response) => {
  response.setHeader('content-type', 'text/html');
  response.setHeader('connection', 'close');
  if (request.url === '/clone-boundary') {
    response.end(`<!doctype html><script>
      onmessage = () => parent.postMessage('clone-escaped', '*');
      onmessageerror = () => parent.postMessage('clone-blocked', '*');
    </script>`);
    return;
  }
  response.end(reloaded(true));
});

const partitionPage = `<!doctype html><title>LOADING</title><button style="width:180px;height:70px">Pick</button>
<script type="module">
const channel = new BroadcastChannel('session-boundary');
const mode = new URL(location.href).searchParams.get('mode');
function fail(message) {
  document.title = 'FAIL:' + message;
}
try {
  const root = await navigator.storage.getDirectory();
  if (mode.startsWith('picker-')) {
    document.querySelector('button').onclick = async () => {
      try {
        const options = { id: 'project' };
        if (mode === 'picker-recall') options.startIn = 'documents';
        if (mode === 'picker-private') options.startIn = structuredClone(root);
        const [file] = await showOpenFilePicker(options);
        if (mode !== 'picker-seed' || file.name !== 'selected.txt') throw Error('unexpected file selection');
        document.title = 'PICKER_CHECKED';
      } catch (error) {
        if (mode !== 'picker-seed' && error.name === 'AbortError') {
          document.title = 'PICKER_CHECKED';
        } else {
          fail(error.name + ': ' + error.message);
        }
      }
    };
    document.title = 'PICKER_READY_' + mode;
  } else if (mode === 'watch') {
    channel.onmessage = () => fail('cross-partition BroadcastChannel delivery');
    setInterval(() => {
      if (document.cookie.includes('partitionFixture=alpha')) fail('cross-partition cookie');
    }, 10);
    document.title = 'WATCHING';
  } else if (mode === 'listen') {
    channel.onmessage = (event) => {
      document.title = event.data === 'alpha' ? 'MESSAGE' : 'FAIL:unexpected message';
    };
    document.title = 'LISTENING';
  } else if (mode === 'write') {
    const file = await root.getFileHandle('partition.txt', { create: true });
    const stream = await file.createWritable();
    await stream.write('alpha');
    await stream.close();
    const before = (await navigator.storage.estimate()).usage;
    async function abandonWrite() {
      const abandoned = await file.createWritable();
      await abandoned.write('discard this staged write');
      if ((await navigator.storage.estimate()).usage <= before) throw Error('missing staged bytes');
    }
    await abandonWrite();
    await internals.gcAsync();
    let reopened;
    for (let attempt = 0; attempt < 20; ++attempt) {
      try { reopened = await file.createWritable({ mode: 'exclusive' }); }
      catch (error) {
        if (error.name !== 'InvalidStateError' && error.name !== 'NoModificationAllowedError') throw error;
        await new Promise(resolve => setTimeout(resolve, 10));
        continue;
      }
      break;
    }
    if (!reopened) throw Error('an unreachable writable stream left its file locked');
    await reopened.abort();
    if ((await navigator.storage.estimate()).usage !== before || await (await file.getFile()).text() !== 'alpha') {
      throw Error('abandoning a writable stream failed to discard the staged bytes');
    }
    localStorage.setItem('partitionFixture', 'alpha');
    document.cookie = 'partitionFixture=alpha; Path=/';
    channel.postMessage('alpha');
    document.title = 'WRITTEN';
  } else {
    let text = 'empty';
    try {
      const file = await root.getFileHandle('partition.txt');
      text = await (await file.getFile()).text();
    } catch (error) {
      if (error.name !== 'NotFoundError') throw error;
    }
    const local = localStorage.getItem('partitionFixture');
    const cookie = document.cookie.includes('partitionFixture=alpha');
    document.title = text === 'alpha' && local === 'alpha' && cookie
      ? 'SHARED' : text === 'empty' && local === null && !cookie
        ? 'ISOLATED' : 'FAIL:inconsistent partition storage';
  }
} catch (error) {
  fail(error.name + ': ' + error.message);
}
</script>`;

const partitionWindows = [];

async function checkPartitions(base) {
  const alpha = session.fromPartition('alpha');
  const beta = session.fromPartition('beta');
  if (
    alpha === beta ||
    alpha !== session.fromPartition('alpha') ||
    alpha.isPersistent() ||
    alpha.getStoragePath() !== null
  ) {
    throw Error('Unexpected named session identity');
  }

  function open(webPreferences) {
    const window = new BrowserWindow({ show: false, webPreferences });
    partitionWindows.push(window);
    return window;
  }

  const writer = open({ partition: 'alpha' });
  const receiver = open({ session: alpha, partition: 'beta' });
  const watcher = open({ partition: 'beta' });
  const ordinary = open({});
  if (
    writer.webContents.session !== alpha ||
    receiver.webContents.session !== alpha ||
    watcher.webContents.session !== beta ||
    ordinary.webContents.session !== session.defaultSession
  ) {
    throw Error('BrowserWindow selected the wrong public session');
  }

  async function waitForTitle(window, expected) {
    for (let index = 0; index < 500; ++index) {
      const title = window.webContents.getTitle();
      if (title === expected) {
        return;
      }
      if (title.startsWith('FAIL:')) {
        throw Error(title);
      }
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
    throw Error(`Expected ${expected}, got ${window.webContents.getTitle()}`);
  }

  async function run(window, mode, expected) {
    await window.loadURL(`${base}/partition?mode=${mode}`);
    await waitForTitle(window, expected);
  }

  await run(receiver, 'listen', 'LISTENING');
  await run(watcher, 'watch', 'WATCHING');
  await run(writer, 'write', 'WRITTEN');
  await waitForTitle(receiver, 'MESSAGE');
  await run(receiver, 'read', 'SHARED');
  await run(ordinary, 'read', 'ISOLATED');
  const child = new WebContentsView({ webPreferences: { session: alpha } });
  ordinary.contentView.addChildView(child);
  if (child.webContents.session !== alpha) {
    throw Error('Child view lost its partition on attachment');
  }
  await child.webContents.loadURL(`${base}/partition?mode=read`);
  await waitForTitle(child, 'SHARED');
  child.webContents.close();
  if (watcher.webContents.getTitle() !== 'WATCHING') {
    throw Error(watcher.webContents.getTitle());
  }
  await run(watcher, 'read', 'ISOLATED');
  await run(writer, 'picker-seed', 'PICKER_CHECKED');
  await run(receiver, 'picker-recall', 'PICKER_CHECKED');
  await run(receiver, 'picker-private', 'PICKER_CHECKED');
  await run(watcher, 'picker-other', 'PICKER_CHECKED');
  for (const window of partitionWindows) {
    window.destroy();
  }
}

const server = createServer((request, response) => {
  response.setHeader('connection', 'close');
  const wpt = workerWpt?.routes.get(request.url);
  if (wpt !== undefined) {
    response.setHeader(
      'content-type',
      request.url.endsWith('.html') ? 'text/html' : 'text/javascript'
    );
    response.end(wpt);
    return;
  }
  if (request.url?.startsWith('/partition?')) {
    response.setHeader('content-type', 'text/html');
    response.end(partitionPage);
    return;
  }
  if (request.url === '/shared-storage-worker.js') {
    response.setHeader('content-type', 'text/javascript');
    response.end(sharedStorageWorker);
    return;
  }
  if (request.url === '/native-handle-worker.js') {
    response.setHeader('content-type', 'text/javascript');
    response.end(nativeHandleWorker);
    return;
  }
  if (request.url === '/worker.js' || request.url === '/clone-worker.js') {
    response.setHeader('content-type', 'text/javascript');
    const checkPrivateMove = Boolean(process.env.ELYTRA_TEST_PRIVATE_MOVE);
    response.end(
      request.url === '/worker.js'
        ? `const checkPrivateMove = ${checkPrivateMove};\n${workerSource}`
        : cloneWorker
    );
    return;
  }
  if (request.url === '/reopen-profile-worker.js') {
    response.setHeader('content-type', 'text/javascript');
    response.end(reopenedProfileWorker);
    return;
  }
  if (request.url === '/reopen-profile') {
    response.setHeader('content-type', 'text/html');
    response.end(reopenedProfile);
    return;
  }
  if (request.url?.split('?')[0] !== '/' && request.url !== '/reload') {
    response.writeHead(404).end();
    return;
  }
  response.setHeader('content-type', 'text/html');
  response.end(request.url === '/reload' ? reloaded() : source);
});

function listen(httpServer, port) {
  return new Promise((resolve, reject) => {
    httpServer.once('error', reject);

    httpServer.listen(port, '127.0.0.1', () => {
      httpServer.removeListener('error', reject);
      resolve();
    });
  });
}

async function expectStorageTitle(window, url, expected) {
  await window.loadURL(url);
  for (let i = 0; i < 500; ++i) {
    const observed = window.webContents.getTitle();
    if (observed === expected) {
      return;
    }
    if (observed.startsWith('FAIL:')) {
      throw Error(observed);
    }
    await new Promise((resolve) => setTimeout(resolve, 20));
  }
  throw Error(`Storage check expected ${expected}, got ${window.webContents.getTitle()}`);
}

let window;
try {
  await app.whenReady();
  await listen(server, Number(process.env.ELYTRA_TEST_RESTORE_PORT || 0));
  const base = `http://127.0.0.1:${server.address().port}`;
  if (process.env.ELYTRA_TEST_RESTORE_PORT) {
    window = new BrowserWindow({ show: false });
    await expectStorageTitle(window, `${base}/reopen-profile`, 'PASS_REOPENED_PROFILE');
    console.log('PASS File System Access profile restore');
  } else {
    await listen(otherOrigin, 0);
    const origin = `http://127.0.0.1:${otherOrigin.address().port}`;
    window = new BrowserWindow({ width: 640, height: 400 });
    const directRemoval = process.env.ELYTRA_TEST_DIRECT_REMOVAL ? '&check-direct-removal' : '';
    const privateMove = process.env.ELYTRA_TEST_PRIVATE_MOVE ? '&check-private-move' : '';
    const nativeMove = process.env.ELYTRA_TEST_NATIVE_MOVE ? '&check-native-move' : '';
    const nativeRemoval = process.env.ELYTRA_TEST_NATIVE_REMOVAL ? '&check-native-removal' : '';
    const largeDrop = process.env.ELYTRA_TEST_LARGE_DROP ? '&check-large-drop' : '';
    const nullWrite = process.env.ELYTRA_TEST_NULL_WRITE ? '&check-null-write' : '';
    await window.loadURL(
      `${base}/?clone-origin=${origin}${directRemoval}${privateMove}${nativeMove}${nativeRemoval}${largeDrop}${nullWrite}`
    );
    // The test controller enables the GC hook before acknowledging the picker suite.
    const expectedTitle = process.env.ELYTRA_TEST_RECORD_PORT
      ? 'PASS_FILE_ACCESS_IPC'
      : 'PASS_FILE_ACCESS_PROBE_READY';
    let title;
    for (let i = 0; i < 1000; i++) {
      title = window.webContents.getTitle();
      if (title === expectedTitle || title.startsWith('FAIL:')) {
        break;
      }
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
    if (title !== expectedTitle) {
      throw Error(`Unexpected title ${title}`);
    }
    if (readFileSync(process.env.ELYTRA_TEST_SAVE_FILE, 'utf8') !== 'hello Elytra') {
      throw Error('Saved bytes on disk did not match renderer readback');
    }
    if (readFileSync(process.env.ELYTRA_TEST_OPEN_FILE, 'utf8') !== 'modified with permission') {
      throw Error('Permission escalation did not authorize the selected file write');
    }

    await expectStorageTitle(window, `${base}/reload`, 'PASS_RELOAD');
    await expectStorageTitle(window, `${origin}/`, 'PASS_ISOLATED');
    await checkPartitions(base);
    if (workerWpt) {
      await checkWorkerWpt(base, workerWpt.count);
    }
    await new Promise((resolve) => otherOrigin.close(resolve));
    if (process.env.ELYTRA_TEST_RECORD_PORT) {
      writeFileSync(process.env.ELYTRA_TEST_RECORD_PORT, String(server.address().port));
    }
    console.log(
      'PASS File System Access WebIDL, native pickers, permission changes and named partition isolation'
    );
  }
  window.destroy();
  await new Promise((resolve) => server.close(resolve));
  app.quit();
} catch (error) {
  console.error(error);
  window?.destroy();
  for (const partitionWindow of partitionWindows) {
    if (!partitionWindow.isDestroyed()) {
      partitionWindow.destroy();
    }
  }
  server.close();
  otherOrigin.close();
  app.exit(1);
}
