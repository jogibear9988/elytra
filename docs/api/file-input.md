# Native HTML file input

Availability: bounded native Qt file-input adapter wired into Firefly windows;
local macOS Release native-view/helper acceptance. Fresh Linux/Windows and
interactive operating-system sheet acceptance remain unverified.

```html
<input id="source" type="file" accept=".txt,.json" multiple>
<script>
  document.querySelector('#source').addEventListener('change', async event => {
    for (const file of event.target.files) {
      console.log(file.name, await file.text());
    }
  });
</script>
```

The HTML input uses the browser's activation/picker behavior. The native view opens
one nonmodal QFileDialog for the owning window. Production leaves Qt's platform
native-dialog selection enabled. Accept filters support extensions, MIME types and
audio/image/video groups with bounded filter processing; they are advisory and
include an All files option. `multiple` selects the single/existing-files mode.
No main-process dialog or preload binding is required to read selected browser Files.

## Selection and lifecycle

The main process opens each accepted path nonblocking, checks the opened handle is
a regular file and reads a bounded snapshot. Byte-backed SelectedFile IPC messages
carry the chosen basename and bytes to Ladybird's existing FileList/File creation.
Absolute paths are never substituted into the browser filename. The real helper
fixture verifies Unicode names and File.text() content across that IPC boundary.
File contents can change during a native read; this is a bounded byte copy, not an
atomic filesystem snapshot or a lazy file handle.

Selection limits are **16 files**, **4 MiB/file** and **16 MiB combined**. Empty files
are valid. Absolute native paths must be NUL-free and at most 4,096 UTF-8 bytes.
Directories, FIFOs/devices, missing/unreadable files and budget violations refuse
the entire batch; no earlier partial selection is delivered. A native diagnostic
records refusal and the renderer receives cancellation. Cancellation retains an
existing FileList according to the engine's file-input behavior.

Navigation, a new explicit load, helper crash and window close retire the chooser.
Finished callbacks from a cancelled dialog cannot publish a late accepted result.
A concurrent picker request cancels the outstanding request without delivering data.
Destruction drops completion before closing the dialog so it cannot call a dead view.

## Missing capabilities

This does **not** implement Electron's `webUtils.getPathForFile`. The pinned upstream
File/SelectedFile interfaces do not retain the native source path in a File object.
An internal [weak File/document provenance registry](../architecture/0147-native-file-provenance-registry.md)
and checked native input hook now pass local real-engine tests. The subsequent
[one-shot native request guard](../architecture/0148-native-file-request-ownership.md)
also passes in-process Page/File delivery tests. Actual trusted
chooser-to-helper path delivery and a narrowly validated File-object contextBridge
path are still required before the public API can be implemented. Deriving it from File.name, input.value or arbitrary
JavaScript properties would permit spoofing. No such inference is made here.

Directory upload, drag/drop provenance, general main-process dialog APIs, File clone
identity, large files, native file-handle/streaming transfer and measured low-overhead
file transport remain separate work. The picker currently copies complete bounded
file contents through IPC; it is not a zero-copy or performance acceptance result.

## Validation

`check-firefly-file-picker` uses real hidden Qt widget dialogs (native platform
sheets disabled only by an internal C++ test factory). It checks acceptance,
cancellation, stale finish, duplicate requests and destruction. Actual temporary
regular/empty/binary/Unicode files, a FIFO, directory and missing/invalid path cases
exercise exact/overflow count/file/aggregate budgets and basename-only results.

`check-firefly-file-input` uses an actual owned upstream SDK helper and Qt view. Native mouse
events activate a real file input; a hidden Qt dialog accepts a known file. The
result travels through existing SelectedFile IPC and the page checks FileList,
Unicode basename, private parent path absence and a 4 MiB exact-boundary file using
File.text() plus a full byte scan of File.arrayBuffer(), including an embedded NUL. A second request
cancels; navigation dismisses a third pending chooser and the new document has no
selected files. Windows/dialogs have DontShowOnScreen set: the test sends no mouse
or keyboard events to the user's desktop. The BrowserWindow adapter is compiled
and wired to the same chooser; this gate directly exercises the native view path,
not the production-helper/JavaScript application/Designer workflow or interactive OS sheet.

## JavaScript file and directory pickers

Firefly's second Ladybird patch adds `showOpenFilePicker()`,
`showSaveFilePicker()`, and `showDirectoryPicker()`. Call a picker from a
user gesture in an active secure document whose origin matches the top-level
document. A successful selection renews transient user activation. You can use
that activation to call `requestPermission()` on a handle immediately after the
picker resolves. Cancelling rejects the promise with `AbortError`.

File type filters may supply an extension such as `.tar.gz` or a MIME
pattern such as `image/*`. Extensions start with a dot, use at most 16
characters, and contain only ASCII letters, digits, dots, and plus signs.
An extension ending in a dot is invalid. On the November 30 candidate,
MIME-only wildcard filters use the native Qt MIME database even when the
extension list is empty. The save chooser also uses its selected type to
suggest an extension for a filename without one. A `suggestedName` that
already has a matching extension selects that type, including compound
extensions such as `.tar.gz`. Choosing **All files** clears the suggested
extension. Firefly skips `.lnk` and `.local` when choosing a default extension.

The [local text editor example](../examples/file-system-access.md) shows all three
pickers, directory iteration, write permission, and staged saves together.

```js
openButton.addEventListener('click', async () => {
  try {
    const [handle] = await window.showOpenFilePicker({
      types: [{ description: 'JSON', accept: { 'application/json': ['.json'] } }],
    });
    console.log(await (await handle.getFile()).text());
  } catch (error) {
    if (error.name !== 'AbortError') throw error;
  }
});

saveButton.addEventListener('click', async () => {
  try {
    const handle = await window.showSaveFilePicker({ suggestedName: 'export.json' });
    const stream = await handle.createWritable();
    await stream.write(JSON.stringify(data, null, 2));
    await stream.close();
  } catch (error) {
    if (error.name !== 'AbortError') throw error;
  }
});
```

| API | Ladybird `677f1ade2` release candidate |
| --- | --- |
| `showOpenFilePicker()` | One or several files. Filters accept grouped extensions and native MIME mappings. |
| `showSaveFilePicker()` | One destination with optional suggested filename and filters. |
| `showDirectoryPicker()` | Read access by default. Pass `{ mode: 'readwrite' }` to select a folder for editing. |
| `FileSystemDirectoryHandle` | Async iteration with `entries()`, `keys()`, `values()`, and `for await…of`. Use `getFileHandle()` and `getDirectoryHandle()` with `{ create: true }` on writable folders. `removeEntry()` supports recursive removal. `resolve()` returns an array of relative components or `null`. |
| `FileSystemHandle` | Use `isSameEntry()` to compare native entries. `queryPermission()` reports the current state. `requestPermission()` can prompt for read or readwrite access after a user gesture. |
| `FileSystemFileHandle.getFile()` | A snapshot with the file’s modification time and media type when recognized. Large native snapshots use protected file-backed storage. Origin-private files remain subject to the origin quota. A concurrent change can reject the snapshot. |
| `FileSystemFileHandle.createWritable()` | Supports `write()`, `seek()`, `truncate()`, `close()`, `abort()`, and writer-based writes. The default `siloed` mode stages separate writers. Pass `{ mode: 'exclusive' }` for exclusive access. `keepExistingData` prepares a staged copy and charges origin-private copies against the quota. |

For a file opened read-only, call `createWritable()` from a user gesture
to prompt for write permission. The promise rejects with `NotAllowedError`
if the user refuses or a prompt requires a new gesture. A file selected
with `showSaveFilePicker()` already has a write grant.

A directory selected with the default read mode can also request a write
grant. Call `getFileHandle()` or `getDirectoryHandle()` with `{ create: true }`,
or call `removeEntry()`, during a user gesture. If approval is needed, the
browser prompts before changing the directory. Read-only lookups leave the
directory permission unchanged. Workers need an existing write grant.

On the Ladybird refresh candidate, `removeEntry()` and `remove()` reject
with `NoModificationAllowedError` when a writable stream holds the file
or an origin-private synchronous access handle holds a conflicting lock.
Recursive removal checks descendant locks before removing any entries.
On the refresh candidate, `removeEntry()` rejects with `NotFoundError`
when the named child is absent. Looking up a directory with
`getFileHandle()` rejects with `TypeMismatchError`.
A removed native file handle reports `NotFoundError` on subsequent reads.

The browser retains the native paths and grants. Navigation retires grants
and discards staged writes. Closing a writer publishes its staged contents.
If the destination has changed since the writer opened, closing rejects
with `InvalidStateError` and discards the staged changes. Read the current
file before starting a new writer.
If a write fails, the stream releases its staged file so the same handle
can open another writer. A stream that becomes unreachable discards its
staged changes when garbage collected. Use `abort()` to discard them and
release the writer without waiting for garbage collection. A positioned
write past the end fills the gap with zero bytes, including when the
supplied data is empty.
A native file or directory handle passed as `startIn` takes precedence.
On the November 30 candidate, a cloned or restored handle also supplies
a location when its read permission is already granted. If permission
is pending or the entry was removed, the picker uses its usual starting
location. The suggestion itself grants no permissions.
The usual starting location is the most recent directory for a nonempty `id`,
then the named `startIn` location, then the recent directory for the default
picker if no ID was given. The named locations are Desktop, Documents,
Downloads, Music, Pictures, and Videos. A handle to origin-private storage
leaves the usual starting-location rules in effect.

Windows and views in the same browsing session share recent locations for the
same origin. Firefly retains up to 16 picker IDs per origin for the lifetime of
the session. Each picker still requires a user gesture. Write grants are
document-scoped. Recursive removal stays on the selected filesystem and has a
depth and entry limit.

### Querying permission without opening a prompt

A handle supports both `handle.queryPermission({ mode: 'readwrite' })` and
`navigator.permissions.query({ name: 'file-system', handle, mode: 'readwrite' })`.
The first call returns a state string. The second returns a
`PermissionStatus` whose `change` event reflects permission decisions on
that handle. Both default to read access.

```js
const status = await navigator.permissions.query({
  name: 'file-system',
  handle,
  mode: 'readwrite',
});
status.addEventListener('change', () => updateSaveButton(status.state));
updateSaveButton(status.state);
```

### Dragging files and directories into a page

Call `DataTransferItem.getAsFileSystemHandle()` inside the native `drop`
event handler. You can wait for the returned promises after the handler
returns. Items from hover events or script-created data transfers resolve
to `null`.

```js
dropZone.addEventListener('dragover', (event) => event.preventDefault());
dropZone.addEventListener('drop', async (event) => {
  event.preventDefault();
  const pending = Array.from(event.dataTransfer.items, (item) => item.getAsFileSystemHandle());
  for (const handle of await Promise.all(pending)) {
    if (handle) console.log(handle.kind, handle.name);
  }
});
```

Firefly grants read access to the active secure top-level document for
local files and directories dropped on its native view. The browser retains
the paths and sends only item descriptions during hover. A drop can grant
up to 16 entries, with up to 4 MiB per file and 16 MiB total for the
accompanying file snapshots. On the refresh candidate, larger files still
supply a read handle through `getAsFileSystemHandle()`. Call `getFile()` on
that handle to read the file. The legacy `getAsFile()` returns `null` for
a handle-only item, and `DataTransfer.files` omits it. Entries that cannot
be opened safely are skipped. A later drop retires unused tickets.
Handles already returned remain usable until the document closes.

### Origin-private storage

In a secure same-origin window, `await navigator.storage.getDirectory()`
returns the writable root for that origin and browsing profile without a
picker. Persistent profiles keep files across navigation and application
restarts. Named non-persistent sessions keep files until the session closes.
Each origin has its own root. Native picker grants cannot enter the private
backing directory.
The filesystem stores up to 64 MiB and 4,095 entries per origin.
Paths have up to 64 components below the bucket root. A directory move
must keep every descendant within that depth. Both the byte and entry
limits include writable staging files. Opening an existing file or
directory still works at the entry limit. Creating a new entry or
opening a writable stream fails with `QuotaExceededError` until space
is available. Closing or aborting a writable stream releases its staging
entry. `navigator.storage.estimate()` includes file bytes in the origin's
reported storage usage from a Window, dedicated worker, or shared worker.
The updated patch uses the Web IDL `QuotaExceededError` class for both
Promise rejections and synchronous worker errors. When the error response
carries only the failure reason, the exception's `quota` and `requested`
properties are `null`.
[Web IDL quota error](https://webidl.spec.whatwg.org/#quotaexceedederror)

Existing origin-private handles read the new contents after another
handle commits a writable stream. A staged writer whose original file
has since been replaced fails on close. Open a new writer to work from
the current contents.

#### Dedicated workers

A dedicated worker can open the same origin-private directory with
`navigator.storage.getDirectory()`. It can use asynchronous handles or call
`createSyncAccessHandle()` on an origin-private file for positioned reads
and writes. The default synchronous handle holds an exclusive lock. Close
the handle when finished so other writers can open the file.

```js
// In a dedicated worker
const directory = await navigator.storage.getDirectory();
const file = await directory.getFileHandle('data.bin', { create: true });
const access = await file.createSyncAccessHandle();
try {
  access.write(new Uint8Array([1, 2, 3]), { at: 0 });
  access.truncate(3);
  access.flush();
} finally {
  access.close();
}
```

`read()` and `write()` accept buffer sources and return the byte count.
`getSize()` returns the current size. `truncate()` and `flush()` update
the file directly. Explicit offsets are optional. The handle otherwise
uses its current file position. A read past the end returns zero and moves
the position to the end of the file. An unpositioned write then appends.
A positioned write past the end fills the gap with zeros, including when
the buffer is empty. This growth counts toward the origin's storage quota.
Use `{ mode: 'read-only' }` to open a shared read-only handle.
On the refresh candidate, `readwrite-unsafe` also permits handles
that use the same mode. Mixing it with `read-only`, using the
exclusive `readwrite` mode while another handle is open, or opening
a writable stream alongside a synchronous handle to the same file
fails with `NoModificationAllowedError`.

#### Shared workers

A shared worker can use `navigator.storage.getDirectory()`, asynchronous
file and directory handles, and writable streams. It can send a handle
to a same-origin page through its connection port. Calling `self.close()`
releases the worker's grants and discards any uncommitted writes.
`createSyncAccessHandle()` is available in dedicated workers.

On the refresh candidate, idle origin-private handles in windows and
workers keep a locator. The browser reopens it for each operation and
retains a descriptor while a writer, synchronous handle, directory
iterator or snapshot read needs it. Close active handles and streams
when finished.

#### Saving and sharing origin-private handles

Origin-private file and directory handles support `structuredClone()`,
same-origin `postMessage()`, and IndexedDB. The receiving environment
opens a fresh capability on its first filesystem operation. IndexedDB
records on the current Ladybird pin live in the renderer and can survive
same-renderer navigation. Their lifetime ends when the renderer exits.
After restarting the app, call `navigator.storage.getDirectory()` and
reopen the file by name. Reading a removed entry rejects with
`NotFoundError`, including through a handle obtained before removal.
A different origin cannot deserialize the handle.

#### Restoring native picker handles

Handles returned by native pickers can also be cloned or stored in
IndexedDB for the renderer's lifetime. The browser saves the opaque
selection reference in the browsing profile and binds it to the
selecting origin. A restored handle needs permission unless a previous
decision was remembered. In a Window, call `requestPermission()` during a
user gesture to approve reading. Pass `{ mode: 'readwrite' }` to request
editing. Select **Remember this permission** in the browser prompt to keep
that decision for the origin and location. Otherwise the approval applies
to the current document. A same-origin worker can use a handle whose
permission has been remembered. Native paths stay inside the browser.

### Windows support

The Windows provider implements native file and directory selection,
offset reads, directory iteration, handle identity, staged file saves,
and creation and removal within a writable directory.
It opens local drive paths and refuses reparse points and device paths.
Use a save picker or approve write permission for an existing file.
A staged save preserves the original access policy and publishes through a
directory-relative replacement. Windows refuses staged writes for encrypted
files and files with named streams such as Windows security zone metadata.

Select a directory with `{ mode: 'readwrite' }` to create files or folders
and remove entries. Recursive removal stays within that directory's
filesystem, limits traversal, and refuses reparse points and protected
profile storage.

Windows implements origin-private storage, usage reporting, restoration
of origin-private handles, and dedicated-worker synchronous access.
The browser creates a protected per-user backing directory and applies the
same 64 MiB per-origin quota, including staged bytes.

Windows also restores native picker handles from IndexedDB. The browser keeps
each reference in its origin's profile storage and verifies the selected
directory's identity when reopening it. Restored handles prompt for access
unless the user explicitly remembered a read or readwrite decision.

The Windows renderer workflow includes native tests for the picker, staged
writes, directory operations, private storage, and restored grants. A headless
test also checks that WebView sessions isolate private files and remembered
grants and remove temporary profiles on shutdown. The Windows results are
pending. The JavaScript picker fixture runs in the macOS and Linux renderer
gates.

### Ladybird refresh candidate

The macOS ARM64 Release build at Ladybird `677f1ade2` passed the
production picker, staged write, move, remove, worker and native session
fixtures. The worker OPFS gate passed 90 cases. The expanded browser gate
passed 320 of 327 assertions across 26 suites after adding the
maximum-depth check. Two open assertions require Service Workers. The
other five reflect expectations or helper calls in the pinned imported
fixtures.
[Validation details](../PROGRESS.md#preserve-opfs-operations-at-the-supported-path-depth)

The default `siloed` mode allows multiple writers to the same entry.
Each writer starts with a separate stage and publishes it on close.
`exclusive` permits one writer and rejects conflicting opens with
`NoModificationAllowedError`. A malformed structured write command
with a missing `data`, `position`, or `size` rejects with `TypeError`
and discards the stage. [File System Standard write algorithm](https://fs.spec.whatwg.org/#write-a-chunk)

With `keepExistingData: true`, the candidate prepares the staged copy in
one-MiB steps and resolves `createWritable()` after the copy completes.
Native copies can exceed 16 MiB. If the source changes while being copied,
the promise rejects and the unfinished copy is discarded. Origin-private
copies are still charged against the storage quota.

The file-backed snapshot candidate also supports `getFile()` for native
files larger than 16 MiB. The browser snapshots the selected revision in
private temporary storage and gives the window or worker a read-only
descriptor. Large native snapshots can use copy-on-write cloning on
supported macOS and Linux volumes. Other cases copy in bounded steps. A completed `File` remains readable after the original is
replaced or deleted. `slice()` shares the snapshot's backing and
`stream()` reads chunks of at most 256 KiB. A `Blob` or `File` constructed
from a single file-backed part shares that backing and uses the new
constructor's metadata. Passing the `File` to
`FileSystemWritableFileStream.write()` also sends at most 256 KiB at a
time. The candidate's `arrayBuffer()` and `bytes()` allocate one
independent writable buffer for a file-backed snapshot. `text()`
decodes the mapped bytes directly. The `d9e818f874` browser and native
provider probes covered these snapshot paths on macOS ARM64.

`await handle.move(newName)` renames an entry. Use
`await handle.move(directory)` to keep its name, or
`await handle.move(directory, newName)` to rename while moving. For
origin-private storage, both handles must belong to the same bucket.
A native move requires a writable source and a writable destination
directory. To rename in place, keep a write grant to the containing
directory. Moves stay on one filesystem. A directory cannot replace
an existing entry or move into its own subtree.

Use `await handle.remove()` with a write grant to remove the selected
file or an empty directory. Use `await directory.remove({ recursive: true })`
for a populated directory. The provider checks live file locks and
protected profile paths before recursing. A picker-granted file handle
cannot delete a different file that replaces its selected path.
Calling `remove()` on the origin-private root clears that origin's bucket.
The next `navigator.storage.getDirectory()` opens a fresh empty root.
The reset respects open writer locks, including on descendants.

### Remaining compatibility

The candidate's native file-grant provider, drag-and-drop handles and
shared-worker storage have macOS acceptance. Linux and Windows runtime
verification remains open. See the [File System Standard] for the web
contract and the validation results above for this candidate's coverage.

The private-session backend keeps origin-private files and remembered
picker permissions in a protected temporary directory shared by the views
and workers of that session. Normal session closure removes the directory.
An abrupt process exit can leave the temporary files on disk. The native
session backend is tested on macOS. Use [a named
non-persistent session](session.md#named-non-persistent-partitions) to
select it for a window or view.

The pinned Ladybird build cannot yet start a service worker, so
service-worker storage remains unavailable. The compatibility surface is tracked against the
[File System Standard] and the
[File System Access draft](https://wicg.github.io/file-system-access/).

[File System Standard]: https://fs.spec.whatwg.org/#dom-filesystemfilehandle-createwritable
