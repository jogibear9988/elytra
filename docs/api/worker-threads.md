# node:worker_threads

Status: partial implementation using real native threads and separate LibJS VMs,
heaps, module loaders and libuv loops. The focused Node 24 reference and actual macOS ARM64 Mite lifecycle fixtures pass,
including same-PID isolation, clone ownership, CJS messaging, local process.exit,
error propagation, tight-loop termination and terminate after unref. Fresh native
Linux/Windows acceptance remains open.
There is no Node/V8 runtime or subprocess standing in for a thread.

```js
import { Worker, isMainThread, parentPort, workerData } from 'node:worker_threads';

if (isMainThread) {
  const worker = new Worker(new URL(import.meta.url), {
    name: 'Example',
    workerData: { text: 'hello' }
  });
  worker.once('message', (reply) => console.log(reply));
} else {
  parentPort.postMessage(workerData);
}
```

## Entry points and lifetime

`new Worker(filename[, options])` accepts an absolute path, an explicitly relative
`./` or `../` path, or a file URL. CJS and ESM entries use the same actual module
loader as the CLI. Options include `name`, `workerData`, a loader-only `execArgv`
and a `transferList` of fixed ArrayBuffers. Eval, custom environments,
custom stdio and resource limits explicitly reject. Each VM thread receives
an 8 MiB native stack.
At most 32 workers, including workers awaiting join, may exist process-wide.

The EventEmitter interface supports `online`, `message`, `error` and `exit` events.
`postMessage`, `ref`, `unref` and Promise-returning `terminate` are implemented.
Termination interrupts actual JavaScript execution, wakes the native loop and
joins the owner thread before freeing its handles. This includes entries that
never import worker_threads. Native operations must still complete safely; this
is not a guarantee of immediate cancellation of blocking operating-system work.

Worker `process.pid` remains the process PID. Each worker has an independent
JavaScript global object and environment snapshot; worker environment mutations
stay local, chdir rejects, and process.exit exits only that worker. Nested workers
inherit the creating worker's environment snapshot. CLI process startup and signal
ownership are not repeated on worker threads. Default console/stdout writes use
borrowed process descriptors; custom worker stream routing is unsupported.

`isMainThread`, `threadId`, `threadName`, `parentPort` and `workerData` describe the
actual VM role. `isInternalThread` is false because these are user-created workers.
A worker's `threadId` becomes -1 after exit. `workerData` is `null` in the
main thread and `undefined` in a worker created without startup data.
Supplied startup data is snapshotted during construction using the message
types and limits below. The worker decodes its own copy before running the
entry point. Invalid snapshots throw synchronously in the constructor.

The worker inherits the parent's synchronous ESM require setting by default.
An explicit empty execArgv restores the default enabled setting. The supported
entries are --experimental-require-module, --no-experimental-require-module
and the [require](module.md#startup-require-preloads) and
[import](module.md#startup-import-preloads) preload flags. An
explicit execArgv replaces inherited preloads.

## Worker environment data

Use `setEnvironmentData(key, value)` to store data in the current thread and
`getEnvironmentData(key)` to retrieve it. Passing `undefined` as the value
deletes the entry. This store is separate from the operating-system
environment exposed through `process.env`.

New workers receive a copy of the entries present at construction. The
snapshot uses the same types and limits as `workerData`, including preserving
shared references between environment entries and startup data. Changes in a
child stay local to it and are visible to workers that child creates later.

## Messages and limits

Messages are independent snapshots of plain objects, arrays, strings, numbers,
bigints, fixed-length ArrayBuffers, typed arrays, DataViews, maps, sets and errors.
Cycles and repeated references are preserved within the supported graph.
Typed arrays and DataViews keep their kind, offsets and lengths, including
when several views refer to the same copied backing buffer. Buffer values
arrive as Uint8Arrays. Maps and sets preserve entry order and identity
relationships and arrive as base `Map` and `Set` instances without custom
properties. Shared backing, resizable or detached buffers,
unsupported object kinds and custom plain-object prototypes are rejected.

Errors preserve their standard type, own message, string stack and own cause.
The cause participates in the same graph as the rest of the message, including
cycles and aliases. The copy omits custom properties such as `code`. Error
subclasses with nonstandard names arrive as plain Error objects.

`markAsUncloneable(value)` marks an object by identity in its own JavaScript
realm. Worker messages and `structuredClone()` reject a marked plain object
with `DataCloneError`, including when the object is nested. Marking adds no
visible properties. Primitive values are ignored and Proxies throw `TypeError`.
Marking an array, ArrayBuffer, typed array, DataView, map or set keeps that value
cloneable. Nested objects still follow their own marks.

Limits are depth 128, 65,536 graph nodes, 131,072 properties, 4,194,304 UTF-16 string
code units, one MiB of aggregate binary backing storage and eight MiB encoded
wire per message. The property limit counts each map key and value separately
and each set member once. The encoded frame carries the binary backing stores as
raw bytes alongside the graph metadata. Each native direction queues at most 64
messages and 16 MiB. Queue exhaustion fails explicitly. Native queues own bytes
and each receiving VM materializes its own values.

## ArrayBuffer transfer lists

`new Worker(filename, { workerData, transferList })`,
`worker.postMessage(value, transferList)` and
`port.postMessage(value, transferList)` accept an iterable of distinct,
attached fixed ArrayBuffers. Once a send is admitted, the listed buffers
detach in the sender, including any typed arrays or DataViews that refer
to them. An unreferenced entry also detaches. The receiver has its own
copied backing storage. Serialization failure and queue refusal leave
the buffers attached.

`markAsUntransferable(value)` marks an object by identity in its own realm.
`isMarkedAsUntransferable(value)` reports that mark. Marked ArrayBuffers
remain cloneable and fail with `DataCloneError` when listed for transfer.
Invalid entries, shared buffers, resizable buffers and transfer of the
port objects themselves are unsupported. The global `structuredClone()`
also accepts fixed ArrayBuffer transfers and uses the same marks.

## Local message channels

The global `MessageChannel` and `MessagePort` constructors match their
`node:worker_threads` exports. A Worker's `parentPort` and both ports of a
`new MessageChannel()` are `MessagePort` instances. Direct construction of
a port throws `TypeError`.

A local channel links two ports in the same JavaScript realm. Each
direction delivers snapshots asynchronously in sending order, with
the message types and limits above. When the receiving queue is full,
`postMessage()` throws `ERR_WORKER_MESSAGING_FAILED`. Closing either
end disconnects both and lets the peer drain accepted messages before
its close event.

Local ports and Worker parent ports support EventEmitter message
listeners, `postMessage`, `start`, `close`, `ref`, `unref` and `hasRef`.
A local port starts unreferenced and registering a message listener
references the owner loop. Removing the last listener drops that
reference.

`receiveMessageOnPort(port)` synchronously removes the oldest queued
message from either a local port or a Worker's `parentPort`. It returns
`{ message }` for a received value and `undefined` when the queue is empty.
A synchronous read does not dispatch a `message` event. Accepted messages
remain available to poll until the close event.

Port transfer, shared memory, Atomics coordination, Web-style port events
and advanced Worker profiling remain unsupported. The public baseline is the
[Node 24 worker reference](https://nodejs.org/download/release/v24.15.0/docs/api/worker_threads.html).
