# Mite runtime API

Status: partial Node-style runtime; tested on macOS ARM64 against Node 24.15.0,
with native Linux x64 and Windows x64 passing all 68 enabled runtime suites at
678c85e. [Current support](../status.md) records the runs and scope; later
profiles/SDK changes require their own acceptance.
See the [compatibility matrix](../compatibility/mite-0.1.md) for differences and
[getting started](../getting-started.md) for builds. This is the supported subset,
not a promise that every Node option or overload works.

See the [CLI contract](cli.md), [module concepts](../concepts/modules-and-packages.md)
and [Node migration guide](../migration/from-node.md) for application workflows.

## CLI and modules

```sh
mite app.mjs argument
mite app.cjs argument
mite -e "console.log('hello')"
mite --help
mite --version
```

Script arguments are available in `process.argv`. If a script path has no
matching file, Mite also tries the path with `.js` appended. This applies to
`child_process.fork()`. The original entry argument stays in `process.argv[1]`,
and the resolved file determines the module format and `import.meta.url`.
`.mjs` is ESM, `.cjs` is CommonJS;
`.js` follows package.json type. ESM supports static/dynamic imports, top-level await,
live bindings and JSON imports with `with {type: 'json'}`. Native
[data-URL modules](data-modules.md) support bounded JavaScript/JSON sources,
resolver hooks and independent URL-based cache identity. CommonJS supports require,
module.exports, require.resolve/cache/main and cycles. ESM imports of CommonJS expose
the default/module.exports value and a tested static named-export subset.
CommonJS can require synchronous local ESM graphs. Unsettled top-level await
exits with status 13. See [module details](module.md#synchronous-require-of-es-modules).

Bare packages resolve through node_modules, package exports/imports, self references
and legacy main/index. CommonJS supports NODE_PATH and the startup global
roots. Resolve hooks can supply custom conditions. For implemented built-ins,
`require('fs')` and `require('node:fs')` share exports.
[`syncBuiltinESMExports()`](module.md#syncbuiltinesmexports) refreshes existing
ESM named bindings from that shared object.
The partial [node:module utility API](module.md) includes synchronous resolve hooks,
[load hooks for JavaScript, JSON and data URLs](module.md#loading-sources) and createRequire for ESM-owned
CommonJS loading, findPackageJSON, isBuiltin and a frozen inventory of available builtins.
Global performance and [node:perf_hooks](perf-hooks.md) share native now/timeOrigin;
the broader timeline/observer/profiling APIs remain absent.

## Runtime-specific policy extension

The [mite:policy-watcher extension](policy-watcher.md) offers real read-only macOS
CFPreferences/FSEvents observation. It is independent of Firefly and Node/N-API,
with explicit unavailable-platform errors. It is not a Node builtin. The opt-in
Code-OSS package adapter and actual consumer acceptance are documented separately.

## Globals and process

Available globals include global/globalThis, console, process, Buffer, URL,
URLSearchParams, TextEncoder, TextDecoder, [structuredClone](structured-clone.md), queueMicrotask, setTimeout/setInterval and
clearTimeout/clearInterval. Global fetch/Headers/Request/Response have a partial
[native Fetch contract](fetch.md), including [Blob/File/FormData](blob-formdata.md)
body support. Global Web Crypto supplies native getRandomValues/randomUUID;
subtle algorithms remain unavailable. See [crypto](crypto.md).
Global [WebSocket, MessageEvent and CloseEvent](websocket.md) provide bounded
native WS/WSS clients and EventTarget events; dispatcher/proxy options remain
explicitly unsupported.

- `console.log(...values)`, `console.error(...values)` and `console.warn(...values)`
  convert primitives to strings and join with spaces. Objects/functions use safe
  native class labels without getters, Proxy traps or custom coercion. Native
  Error objects retain safe data name/message and internally captured stacks;
  accessor overrides are skipped. Nested Node inspection and format substitutions
  are not implemented.
  log writes stdout; error/warn write stderr. warn is tested by the actual Code-OSS
  disabled-cache branch and primitive Node differential routing checks.
- `process.argv`, `argv0`, `execPath`, `pid`, `ppid`, `title`, `arch`, `platform`, `version`,
  `versions`, `release`, `env`; `cwd()`, `chdir(path)`, `nextTick(callback, ...args)`,
  `exit(code)` and `exitCode` provide basic process services.
- Identity reports Mite and the pinned LibJS/libuv versions; `versions.node` is absent.
- Native `hrtime`, `hrtime.bigint()`, `uptime()` and `cpuUsage()` have a detailed
  [process contract](process.md), also covering custom events and a restricted
  native signal subset. Lifecycle/rejection events and stdio streams remain
  unfinished; [child_process](child-process.md) has its own partial API.
- `queueMicrotask(callback)` and Promise jobs share a FIFO; nextTick uses its own
  priority queue. Complete Node event-loop phases are not claimed.
- Timer handles support `ref()`, `unref()`, `hasRef()`, `close()`, numeric conversion
  and disposal. `refresh()` remains unsupported. `setImmediate`/`clearImmediate` use
  the native check phase; [timers and immediates](timers.md) documents supported
  handles, ordering, cancellation and module identities.

Unhandled rejections and fatal callbacks exit nonzero. Normal exitCode waits for
referenced work; fatal shutdown may abandon pending native writes.

## Cancellation

[AbortController/AbortSignal](abort.md) and portable event globals are available,
with Promise timeout/immediate, TCP Socket/Server and HTTP request consumers. Other service signal options remain
unsupported unless their individual contracts say otherwise.

## node:fs and node:fs/promises

Supported operation families include whole-file read/write/append, access, stat/lstat,
mkdir/rmdir, unlink, rename, readdir, scalar file-descriptor I/O and synchronization.

| API | Return / use |
| --- | --- |
| `readFile(path[, options], callback)` / `readFileSync(path[, options])` | Buffer by default; string with encoding |
| `writeFile(path, data[, options], callback)` / sync variant | Write data; flags such as `wx` support exclusive creation |
| `appendFile(path, data[, options], callback)` / sync variant | Append file data |
| `stat`, `lstat`, `fstat` and sync variants | Stats; bigint mode where supported |
| `readdir(path[, options], callback)` / sync variant | Names or Dirent records with withFileTypes |
| `access`, `exists`, `mkdir`, `rmdir`, `unlink`, `rename` and sync variants | Basic filesystem operations; exists callback takes one boolean |
| `open` / `openSync`, `close` / `closeSync` | Numeric descriptors |
| `read`, `write` and sync variants | Scalar byte-view/string I/O |
| `ftruncate`, `fsync`, `fdatasync` and sync variants | Descriptor truncation/synchronization |

The promises module supports open, readFile, writeFile, appendFile, access, stat,
lstat, mkdir, rmdir, unlink, rename, readdir and constants. `open()` returns FileHandle
with read/write, stat/truncate, sync/datasync, whole-file I/O, close and async disposal.
Closing waits for active operations. Callback/sync whole-file APIs also accept numeric
descriptors. File URL paths are supported and validated.

Scalar writes pass safe integer positions to native libuv, including negative
integers. Use null/undefined for ordinary cursor-relative writes; distinct negative
values can have platform-specific native behavior. Non-number/fractional write
positions select the cursor; excessive positive positions fail explicitly.
Reads have their own integer/BigInt validation and do not inherit write coercions.
Sync, callback and FileHandle position/data/cursor behavior is compared with Node;
the tested negative-position Windows cases pass at 678c85e.

The Windows adapter now prepares namespaced paths for native operations, retains
the caller's Dirent parentPath and strips the internal namespace prefix from error
path/dest fields. Recursive mkdir returns the first created native namespace path
on Windows. The measured Windows path/error cases pass the native 678c85e gate;
broader platform/permission/namespace edge cases remain unverified.

```js
import {readFile, writeFile} from 'node:fs/promises';
const bytes = await readFile('input.txt');
await writeFile('copy.txt', bytes, {flag: 'wx'});
```

Async writes snapshot input bytes. Whole-file reads are capped at 2 GiB-minus-one.
AbortSignal, flush, vector I/O, filesystem streams/watch, permission/time services
and recursive readdir/rmdir remain unsupported. Check the matrix before using options.

## node:buffer and encodings

`Buffer` is also global. Core construction, allocation, byte views, common string
encodings, copying/filling/searching/comparison, slicing and numeric access are
implemented in part. `SlowBuffer` is exported. Allocation policy uses the same
2 GiB-minus-one limit; uninitialized-memory semantics are intentionally restricted.
Use `Buffer.from(value[, encoding])`, `Buffer.alloc(size)` and `buffer.toString(encoding)`
for ordinary code. The [Buffer reference](buffer.md) lists construction, ownership,
encoding/search and numeric methods. [isUtf8](buffer.md#isutf8input) validates native
ArrayBuffer/TypedArray byte ranges without decoding or replacement. See the matrix and Buffer
differential tests for full measured scope.

`TextEncoder` / `TextDecoder` are globals and util exports. `node:string_decoder`
exports `StringDecoder` for incremental text decoding. The encoding implementations
use existing native codecs plus owned adapters; exact Node error formatting differs.

## Paths, URLs and events

- `node:path`, `node:path/posix`, `node:path/win32`: resolve, normalize, isAbsolute,
  join, relative, dirname, basename, extname, format, parse, toNamespacedPath, sep,
  delimiter, posix and win32. Lexical Windows paths are tested on macOS; native
  Windows drive/current-directory behavior is unverified. matchesGlob is absent.
- `node:url`: URL, URLSearchParams, fileURLToPath, fileURLToPathBuffer, pathToFileURL,
  domainToASCII, domainToUnicode and urlToHttpOptions. Legacy URL parser APIs are absent.
- `node:events`: EventEmitter, synchronous on/once/prepend/removal, event names/counts,
  listener hooks/limits, errorMonitor and cancellable `once(emitter, eventName, { signal })`
  Promise waits. See the [events contract](events.md) for cleanup and measured Node
  differences. Opt-in `captureRejections: true` routes rejected listener results
  through the rejection hook/error event. EventTarget sources and async event
  iterators remain unsupported.
- `node:util` provides TextEncoder/TextDecoder and [promisify](util.md); most other utilities remain absent.

## Streams

`node:stream` uses a pinned readable-stream implementation with native-host Buffer,
process and events adapters. Exports include Stream, Readable, Writable, Duplex,
Transform, PassThrough, pipeline, finished, compose and selected state helpers.
`node:stream/promises` exposes pipeline and finished. Export presence does not imply
all option modes are supported; AbortSignal integration is limited by the host.
Web-standard ReadableStream, WritableStream and TransformStream are available as
globals and through `node:stream/web`; see [Web Streams](web-streams.md) for the
tested byte/pressure/cancellation contract. Readable/Writable/Duplex `toWeb` and
`fromWeb` convert incrementally; see [Node/Web stream bridges](stream.md).

```js
import {Readable, Transform, Writable} from 'node:stream';
import {pipeline} from 'node:stream/promises';
await pipeline(
  Readable.from(['a', 'b']),
  new Transform({transform(chunk, encoding, callback) {
    callback(null, chunk.toString().toUpperCase());
  }}),
  new Writable({write(chunk, encoding, callback) {
    console.log(chunk.toString()); callback();
  }})
);
```

## TCP, DNS and HTTP

- `node:net`: Socket, Server, createServer, connect/createConnection and isIP/isIPv4/
  isIPv6. TCP streams support listening, connecting, data, end/half-close, timeout,
  ref/unref, addresses and selected options. OS hostname lookup/custom lookup and
  partial family retry are available. Socket construction/createConnection and
  Server.listen accept AbortSignal; see the [TCP reference](net.md).
  Local Unix streams now pass macOS differential and unchanged Code-OSS IPC acceptance;
  Windows named-pipe/Linux execution and complete TCP retry parity remain unverified.
- `node:tls`: partial native TLS 1.2/1.3 client streams with certificate/hostname
  validation, custom/default anchors, ALPN and cancellation; see [TLS](tls.md).
  TLS servers and full option parity remain open; global Fetch has a separate
  [partial contract](fetch.md).
- `node:dns` / `node:dns/promises`: lookup, getDefaultResultOrder and
  setDefaultResultOrder, plus ADDRCONFIG/V4MAPPED/ALL flags. Record query APIs are absent.
- `node:http`: createServer, Server, IncomingMessage, ServerResponse, OutgoingMessage,
  METHODS, STATUS_CODES, validateHeaderName, validateHeaderValue and maxHeaderSize.
  Request/response streams, headers, keep-alive and selected timeouts are implemented
  in part. ClientRequest, request and get now provide partial native HTTP/1 client
  streams and non-reusing Agent/globalAgent connection admission; see the
  [HTTP reference](http.md). Client and server Upgrade or CONNECT handoffs
  transfer the native socket and bytes already read. Client pooling remains open. Global [Fetch](fetch.md)
  uses these client streams.
- `node:https`: partial HTTP/1 clients over verified native TLS, sharing HTTP
  request/response classes and real TLS Agents; see the [HTTPS reference](https.md).
  Servers and pooling remain unavailable.

```js
import {createServer} from 'node:http';
createServer((request, response) => {
  response.setHeader('Content-Type', 'text/plain');
  response.end('Hello from Mite');
}).listen(3000, '127.0.0.1');
```

## node:child_process

spawn and ChildProcess provide partial native executable creation with stdin,
stdout/stderr pipes, exit/close/error events, kill/ref/unref, environment/cwd,
inherited/ignored descriptors and selected timeouts/flags. See the
[child-process reference](child-process.md) for signatures, lifecycle and limits.
Callback-based execFile adds bounded stdout/stderr capture, text/binary output,
encoding, failure and timeout handling. The spawn/execFile suites pass native
macOS, Linux and Windows x64; [current support](../status.md) records exact builds.
Shell execution, exec/fork, synchronous APIs, IPC and AbortSignal remain
unsupported. Full Windows process/stdio and error parity remain incomplete.

## node:os

Functions: arch, availableParallelism, endianness, freemem, homedir, hostname, loadavg,
platform, release, tmpdir, totalmem, type, uptime, version, machine, cpus, userInfo,
networkInterfaces, getPriority and setPriority. Constants: EOL, devNull, constants.

CPU/account/interface data are native snapshots. userInfo supports encoding options;
getPriority defaults to the current process. `setPriority(priority)` targets the
current process; `setPriority(pid, priority)` uses the explicit PID. Privileges and
platform rules apply. Constants derive from native SDK/libuv headers. Native
Windows values and behavior still need native validation. The Linux baseline
passes the documented OS tests; unusual environments/failure modes remain open.

## node:crypto

See the [detailed crypto reference](crypto.md) for parameter/error tables,
resource lifetime, executable example and precise compatibility limits.

### randomBytes(size[, callback])

Without callback, return a Buffer of OS-generated random bytes. With callback, return
undefined and call `(error, buffer)`. Zero-size callback runs synchronously; nonempty
work runs off the JS thread and completes after the current Promise checkpoint.
Size is numeric, truncated toward an integer and bounded by 2 GiB-minus-one. Errors
never publish partial output. Nonempty callbacks have undefined as strict receiver,
rather than Node's internal job receiver.

### randomUUID([options])

Return a lowercase UUIDv4 from fresh OS entropy. `disableEntropyCache`, if supplied,
must be boolean; both values obtain fresh entropy because Mite has no UUID cache.

### createHash(algorithm[, options]) and Hash

Create an incremental Transform hash. `Hash(algorithm, options)` is also callable.
The existing native OpenSSL provider is used; unavailable algorithms reject explicitly.
Locally tested families are MD5, SHA1, SHA2, SHA3, BLAKE2 and SHAKE. This list is test
coverage, not a complete inventory or a recommendation of cryptographic algorithms.

| Method | Behavior |
| --- | --- |
| `hash.update(data[, inputEncoding])` | Return this; string or Buffer/typed-array/DataView raw bytes |
| `hash.digest([outputEncoding])` | Buffer by default, string for a recognized encoding; finalize |
| `hash.copy([options])` | Independent snapshot before finalization |
| Stream write/end/pipeline | Emit one digest chunk |

Raw ArrayBuffer input to update rejects; use a view. Ordinary update/digest/copy after
manual digest throws ERR_CRYPTO_HASH_FINALIZED. Unknown digest output labels fall
back to Buffer, matching the tested Node version. Symbol output coercion throws before
finalization. `options.outputLength` controls SHAKE bytes; fixed digests accept only
their natural length. Above Mite's Buffer limit it explicitly rejects. Native contexts
are freed on finalization/collection; secure-heap zeroization/FIPS/audit parity is not
claimed. Ciphers, asymmetric signatures, KeyObject/CryptoKey, KDFs, getHashes and Web Crypto remain absent.

```js
import {createHash} from 'node:crypto';
const original = createHash('sha256').update('prefix');
const first = original.copy().update('one').digest('hex');
const second = original.update('two').digest('hex');
console.log(first, second);
```

### createHmac(algorithm, key[, options]) / Hmac / timingSafeEqual

Create an incremental native OpenSSL HMAC from a string or exact key byte range.
update returns this; digest returns Buffer or encoded text. Later key mutation
cannot change the HMAC. KeyObject/CryptoKey are not implemented. Hmac supports
the tested lazy Transform/pipeline workflows; stream completion finalizes it and
later digest returns empty output. Hmac has no copy method.

timingSafeEqual compares exact equal-length byte ranges using native CRYPTO_memcmp.
Unequal lengths throw ERR_CRYPTO_TIMING_SAFE_EQUAL_LENGTH. Strings are not byte
arguments. Caller logic and argument/type/length handling are outside that property.
See [the detailed signatures/errors/lifetime reference](crypto.md#createhmacalgorithm-key-options-hmac)
and [the ESM signing/verification example](../../examples/mite-cli/hmac.mjs).
