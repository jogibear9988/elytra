/* Generated from mite/modules/workers/index.mjs; edit the ESM source. */
(function () {
'use strict';
// mite/runtime/bootstrap/clone/collections.mjs
function createCollectionSnapshots() {
  const apply = Reflect.apply;
  const mapEach = Map.prototype.forEach;
  const setEach = Set.prototype.forEach;
  function mapEntries(source, count) {
    const entries = [];
    apply(mapEach, source, [
      (value, key) => {
        count(2);
        entries[entries.length] = [key, value];
      }
    ]);
    return entries;
  }
  function setValues(source, count) {
    const values = [];
    apply(setEach, source, [
      (value) => {
        count(1);
        values[values.length] = value;
      }
    ]);
    return values;
  }
  return { mapEntries, setValues };
}

// mite/runtime/bootstrap/clone/errors.mjs
function createErrorSnapshots() {
  const descriptor = Object.getOwnPropertyDescriptor;
  const define = Object.defineProperty;
  const hasOwn = Object.hasOwn;
  const types = /* @__PURE__ */ Object.create(null);
  for (const Type of [
    Error,
    EvalError,
    RangeError,
    ReferenceError,
    SyntaxError,
    TypeError,
    URIError
  ]) {
    types[Type.name] = Type;
  }
  function restoreCause(target, value) {
    define(target, "cause", { value, writable: true, configurable: true });
  }
  function describeError(source, string) {
    const sourceName = source.name;
    const name = typeof sourceName === "string" && types[sourceName] ? sourceName : "Error";
    const ownMessage = descriptor(source, "message");
    const message = ownMessage && hasOwn(ownMessage, "value") ? string(`${ownMessage.value}`) : null;
    const sourceStack = source.stack;
    const stack = typeof sourceStack === "string" ? string(sourceStack) : null;
    const cause = descriptor(source, "cause");
    return [name, message, stack, cause && hasOwn(cause, "value") ? cause : void 0];
  }
  function restoreError(name, message, stack) {
    if (typeof name !== "string" || !types[name] || message !== null && typeof message !== "string" || stack !== null && typeof stack !== "string") {
      return void 0;
    }
    const Type = types[name];
    const error = message === null ? new Type() : new Type(message);
    define(error, "stack", {
      value: stack === null ? void 0 : stack,
      writable: true,
      configurable: true
    });
    return error;
  }
  return { describeError, restoreError, restoreCause };
}

// mite/runtime/bootstrap/clone/views.mjs
function createViewSnapshots(isDataView) {
  const descriptor = Object.getOwnPropertyDescriptor;
  const apply = Reflect.apply;
  const typed = Object.getPrototypeOf(Uint8Array.prototype);
  const typedBuffer = descriptor(typed, "buffer").get;
  const typedOffset = descriptor(typed, "byteOffset").get;
  const typedLength = descriptor(typed, "length").get;
  const typedName = descriptor(typed, Symbol.toStringTag).get;
  const viewBuffer = descriptor(DataView.prototype, "buffer").get;
  const viewOffset = descriptor(DataView.prototype, "byteOffset").get;
  const viewLength = descriptor(DataView.prototype, "byteLength").get;
  const constructors = /* @__PURE__ */ Object.create(null);
  for (const name of [
    "DataView",
    "Int8Array",
    "Uint8Array",
    "Uint8ClampedArray",
    "Int16Array",
    "Uint16Array",
    "Int32Array",
    "Uint32Array",
    "Float16Array",
    "Float32Array",
    "Float64Array",
    "BigInt64Array",
    "BigUint64Array"
  ]) {
    if (typeof globalThis[name] === "function") {
      constructors[name] = globalThis[name];
    }
  }
  function describeView(source) {
    if (isDataView(source)) {
      return [
        "DataView",
        apply(viewBuffer, source, []),
        apply(viewOffset, source, []),
        apply(viewLength, source, [])
      ];
    }
    return [
      apply(typedName, source, []),
      apply(typedBuffer, source, []),
      apply(typedOffset, source, []),
      apply(typedLength, source, [])
    ];
  }
  function restoreView(name, backing, offset, length) {
    const Type = constructors[name];
    return Type && new Type(backing, offset, length);
  }
  return { describeView, restoreView };
}

// mite/modules/workers/clone.mjs
function createClone(types, isMarkedUncloneable) {
  const { mapEntries, setValues } = createCollectionSnapshots();
  const { describeError, restoreError, restoreCause } = createErrorSnapshots();
  const { describeView, restoreView } = createViewSnapshots(types.isDataView);
  const apply = Reflect.apply;
  const MapCtor = Map;
  const SetCtor = Set;
  const mapSet = Map.prototype.set;
  const setAdd = Set.prototype.add;
  const setHas = Set.prototype.has;
  const Bytes = Uint8Array;
  const bytesSet = Bytes.prototype.set;
  const bytesView = Object.getPrototypeOf(Bytes.prototype);
  const bytesBuffer = Object.getOwnPropertyDescriptor(bytesView, "buffer").get;
  const bytesOffset = Object.getOwnPropertyDescriptor(bytesView, "byteOffset").get;
  const bytesLength = Object.getOwnPropertyDescriptor(bytesView, "byteLength").get;
  const maxWireBytes = 8 * 1024 * 1024;
  const maxBinaryBytes = 1024 * 1024;
  const headerBytes = 4;
  const version = 2;
  const encoder = new TextEncoder();
  const decoder = new TextDecoder("utf-8", { fatal: true });
  const arrayBufferBytes = Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, "byteLength").get;
  const resizable = Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, "resizable")?.get;
  const keys = Object.keys;
  const isArray = Array.isArray;
  const proto = Object.getPrototypeOf;
  const define = Object.defineProperty;
  function fail(message) {
    throw new DOMException(message, "DataCloneError");
  }
  function encode(value, transferred) {
    const seen = /* @__PURE__ */ new Map();
    const nodes = [];
    const binary = [];
    let properties = 0;
    let characters = 0;
    let binaryBytes = 0;
    function string(value2) {
      characters += value2.length;
      if (characters > 4 * 1024 * 1024) {
        fail("Worker message string budget exceeded");
      }
      return value2;
    }
    function countProperties(count) {
      properties += count;
      if (properties > 131072) {
        fail("Worker message property budget exceeded");
      }
    }
    function visit(value2, depth) {
      if (depth > 128) {
        fail("Worker message nesting budget exceeded");
      }
      if (value2 === null || typeof value2 === "boolean") {
        return value2;
      }
      if (typeof value2 === "string") {
        return string(value2);
      }
      if (typeof value2 === "number") {
        if (Object.is(value2, -0)) {
          return ["n", "-0"];
        }
        return Number.isFinite(value2) ? value2 : ["n", String(value2)];
      }
      if (typeof value2 === "undefined") {
        return ["u"];
      }
      if (typeof value2 === "bigint") {
        return ["i", string(String(value2))];
      }
      if (typeof value2 !== "object" || types.isProxy(value2)) {
        fail("Value cannot be cloned");
      }
      if (types.isSharedArrayBuffer(value2)) {
        fail("Shared memory is not supported by workers");
      }
      if (seen.has(value2)) {
        return ["r", seen.get(value2)];
      }
      if (nodes.length >= 65536) {
        fail("Worker message node budget exceeded");
      }
      const id = nodes.length;
      seen.set(value2, id);
      nodes.push(null);
      const collection = types.collectionKind(value2);
      if (collection === 1) {
        const entries = mapEntries(value2, countProperties);
        for (let i = 0; i < entries.length; i++) {
          const entry = entries[i];
          entries[i] = [visit(entry[0], depth + 1), visit(entry[1], depth + 1)];
        }
        nodes[id] = ["m", entries];
      } else if (collection === 2) {
        const values = setValues(value2, countProperties);
        for (let i = 0; i < values.length; i++) {
          values[i] = visit(values[i], depth + 1);
        }
        nodes[id] = ["s", values];
      } else if (types.isArrayBuffer(value2)) {
        if (resizable && apply(resizable, value2, [])) {
          fail("Resizable worker buffers are unsupported");
        }
        let bytes;
        try {
          bytes = new Bytes(value2, 0, apply(arrayBufferBytes, value2, []));
        } catch {
          fail("Detached worker message buffer");
        }
        const length = apply(bytesLength, bytes, []);
        binaryBytes += length;
        if (binaryBytes > maxBinaryBytes) {
          fail("Worker binary snapshot exceeds 1 MiB");
        }
        binary[binary.length] = transferred && apply(setHas, transferred, [value2]) ? bytes : new Bytes(bytes);
        nodes[id] = ["b", length];
      } else if (types.isTypedArray(value2) || types.isDataView(value2)) {
        let view;
        try {
          view = describeView(value2);
        } catch {
          fail("Detached worker view");
        }
        const [name, backing, offset2, length] = view;
        nodes[id] = ["v", name, visit(backing, depth + 1), offset2, length];
      } else if (types.isCloneableError(value2)) {
        if (isMarkedUncloneable(value2)) {
          fail("Object is marked as uncloneable");
        }
        const [name, message, stack, cause] = describeError(value2, string);
        const error = ["e", name, message, stack];
        if (cause) {
          countProperties(1);
          error[4] = visit(cause.value, depth + 1);
        }
        nodes[id] = error;
      } else {
        const array = isArray(value2);
        if (!array) {
          if (isMarkedUncloneable(value2)) {
            fail("Object is marked as uncloneable");
          }
          if (proto(value2) !== Object.prototype && proto(value2) !== null) {
            fail("This worker clone supports plain objects, arrays, collections and byte buffers");
          }
        }
        const names = keys(value2);
        countProperties(names.length);
        if (array && value2.length > 65536) {
          fail("Worker message property budget exceeded");
        }
        const entries = names.map((name) => [string(name), visit(value2[name], depth + 1)]);
        nodes[id] = [array ? "a" : "o", entries, array ? value2.length : 0];
      }
      return ["r", id];
    }
    const root = visit(value, 0);
    const metadata = encoder.encode(JSON.stringify([version, root, nodes]));
    const metadataLength = apply(bytesLength, metadata, []);
    const wireLength = headerBytes + metadataLength + binaryBytes;
    if (wireLength > maxWireBytes) {
      fail("Worker message exceeds 8 MiB");
    }
    const wire = new Bytes(wireLength);
    for (let i = 0; i < headerBytes; i++) {
      wire[i] = metadataLength >>> 8 * i;
    }
    apply(bytesSet, wire, [metadata, headerBytes]);
    let offset = headerBytes + metadataLength;
    for (let i = 0; i < binary.length; i++) {
      const bytes = binary[i];
      apply(bytesSet, wire, [bytes, offset]);
      offset += apply(bytesLength, bytes, []);
    }
    if (offset !== wireLength) {
      fail("A transferred buffer was detached during serialization");
    }
    return wire;
  }
  function decode(bytes) {
    const wireLength = apply(bytesLength, bytes, []);
    if (wireLength <= headerBytes || wireLength > maxWireBytes) {
      fail("Invalid worker wire length");
    }
    let metadataLength = 0;
    for (let i = 0; i < headerBytes; i++) {
      metadataLength += bytes[i] * 2 ** (8 * i);
    }
    const binaryStart = headerBytes + metadataLength;
    if (metadataLength === 0 || binaryStart > wireLength) {
      fail("Invalid worker metadata length");
    }
    if (wireLength - binaryStart > maxBinaryBytes) {
      fail("Worker binary snapshot exceeds 1 MiB");
    }
    const backing = apply(bytesBuffer, bytes, []);
    const wireOffset = apply(bytesOffset, bytes, []);
    const metadata = new Bytes(backing, wireOffset + headerBytes, metadataLength);
    const [wireVersion, root, nodes] = JSON.parse(decoder.decode(metadata));
    if (wireVersion !== version || !Array.isArray(nodes) || nodes.length > 65536) {
      fail("Invalid worker wire");
    }
    let binaryOffset = binaryStart;
    const objects = nodes.map((node) => {
      if (!Array.isArray(node)) {
        fail("Invalid worker node");
      }
      if (node[0] === "a") {
        if (!Number.isInteger(node[2]) || node[2] < 0 || node[2] > 65536) {
          fail("Invalid worker array");
        }
        return new Array(node[2]);
      }
      if (node[0] === "o") {
        return {};
      }
      if (node[0] === "m") {
        return new MapCtor();
      }
      if (node[0] === "s") {
        return new SetCtor();
      }
      if (node[0] === "v") {
        return null;
      }
      if (node[0] === "e") {
        const error = restoreError(node[1], node[2], node[3]);
        if (!error || node.length !== 4 && node.length !== 5) {
          fail("Invalid worker error");
        }
        return error;
      }
      if (node[0] === "b") {
        const length = node[1];
        if (node.length !== 2 || !Number.isInteger(length) || length < 0 || length > wireLength - binaryOffset) {
          fail("Invalid worker buffer length");
        }
        const source = new Bytes(backing, wireOffset + binaryOffset, length);
        binaryOffset += length;
        return apply(bytesBuffer, new Bytes(source), []);
      }
      fail("Invalid worker type");
    });
    if (binaryOffset !== wireLength) {
      fail("Unexpected worker binary payload");
    }
    function unpack(value) {
      if (!Array.isArray(value)) {
        if (value === null || ["boolean", "number", "string"].includes(typeof value)) {
          return value;
        }
        fail("Invalid worker scalar");
      }
      if (value[0] === "r" && value.length === 2 && Number.isInteger(value[1]) && value[1] >= 0 && value[1] < objects.length) {
        return objects[value[1]];
      }
      if (value[0] === "u" && value.length === 1) {
        return void 0;
      }
      if (value[0] === "i" && value.length === 2 && typeof value[1] === "string") {
        return BigInt(value[1]);
      }
      if (value[0] === "n" && ["-0", "NaN", "Infinity", "-Infinity"].includes(value[1])) {
        return Number(value[1]);
      }
      fail("Invalid worker reference");
    }
    for (let id = 0; id < nodes.length; id++) {
      const node = nodes[id];
      if (node[0] !== "v") {
        continue;
      }
      const [, name, reference, offset, length] = node;
      const backing2 = unpack(reference);
      if (node.length !== 5 || typeof name !== "string" || !types.isArrayBuffer(backing2) || !Number.isInteger(offset) || !Number.isInteger(length) || offset < 0 || length < 0) {
        fail("Invalid worker view");
      }
      let view;
      try {
        view = restoreView(name, backing2, offset, length);
      } catch {
        fail("Invalid worker view bounds");
      }
      if (!view) {
        fail("Unsupported worker view kind");
      }
      objects[id] = view;
    }
    let properties = 0;
    for (let id = 0; id < nodes.length; id++) {
      const node = nodes[id];
      const [kind, entries] = node;
      if (kind === "e" && node.length === 5) {
        if (++properties > 131072) {
          fail("Worker message property budget exceeded");
        }
        restoreCause(objects[id], unpack(node[4]));
        continue;
      }
      if (kind !== "a" && kind !== "o" && kind !== "m" && kind !== "s") {
        continue;
      }
      if (!Array.isArray(entries)) {
        fail("Invalid worker properties");
      }
      properties += entries.length * (kind === "m" ? 2 : 1);
      if (properties > 131072) {
        fail("Worker message property budget exceeded");
      }
      if (kind === "s") {
        for (const value of entries) {
          apply(setAdd, objects[id], [unpack(value)]);
        }
        continue;
      }
      for (const pair of entries) {
        if (!Array.isArray(pair) || pair.length !== 2) {
          fail("Invalid worker property");
        }
        if (kind === "m") {
          apply(mapSet, objects[id], [unpack(pair[0]), unpack(pair[1])]);
          continue;
        }
        if (typeof pair[0] !== "string" || kind === "a" && pair[0] === "length" || Object.hasOwn(objects[id], pair[0])) {
          fail("Invalid worker property");
        }
        define(objects[id], pair[0], {
          value: unpack(pair[1]),
          enumerable: true,
          configurable: true,
          writable: true
        });
      }
    }
    return unpack(root);
  }
  return { encode, decode };
}

// mite/modules/workers/message-port.mjs
function createMessagePorts({
  native,
  EventEmitter,
  tick,
  immediate,
  clone,
  clonePolicy,
  transfers,
  status
}) {
  const capacity = 64;
  const byteCapacity = 16 * 1024 * 1024;
  const ports = /* @__PURE__ */ new WeakMap();
  const referencedPorts = /* @__PURE__ */ new Set();
  const secret = {};
  function portState(port) {
    const state = ports.get(port);
    if (!state) {
      throw Object.assign(new TypeError("Invalid MessagePort receiver"), {
        code: "ERR_INVALID_ARG_TYPE"
      });
    }
    return state;
  }
  function localRef(port, ref) {
    if (ref) {
      if (!referencedPorts.size) {
        native.localPortRef(true);
      }
      referencedPorts.add(port);
    } else if (referencedPorts.delete(port) && !referencedPorts.size) {
      native.localPortRef(false);
    }
  }
  function takeQueued(state) {
    const wire = state.queue.shift();
    state.bytes -= wire.byteLength;
    if (state.dispatchRemaining) {
      state.dispatchRemaining--;
    }
    return wire;
  }
  function receiveMessageOnPort(port) {
    const state = portState(port);
    const wire = state.queue.length ? takeQueued(state) : state.local ? void 0 : native.parentReceive();
    if (state.local && state.peerClosed) {
      state.pump();
    }
    return wire === void 0 ? void 0 : { message: clone.decode(wire) };
  }
  function close(port, state, schedule) {
    state.closed = true;
    state.updateRef();
    schedule(() => {
      state.queue.length = 0;
      state.bytes = 0;
      port.emit("close");
    });
  }
  class MessagePort extends EventEmitter {
    constructor(token, local = false) {
      super();
      if (token !== secret) {
        throw Object.assign(new TypeError("Constructor cannot be called"), {
          code: "ERR_CONSTRUCT_CALL_INVALID"
        });
      }
      clonePolicy.markAsUncloneable(this);
      const state = {
        local,
        peer: null,
        peerClosed: false,
        closed: false,
        queue: [],
        bytes: 0,
        started: false,
        scheduled: false,
        dispatchRemaining: 0,
        explicitRef: null
      };
      ports.set(this, state);
      state.updateRef = () => {
        const referenced = !state.closed && (state.explicitRef ?? this.listenerCount("message") > 0);
        if (local) {
          localRef(this, referenced);
        } else if (!state.closed) {
          native.parentRef(referenced);
        }
      };
      state.pump = () => {
        if (state.scheduled || state.closed || !state.started && !(state.peerClosed && !state.queue.length)) {
          return;
        }
        state.scheduled = true;
        const drain = () => {
          state.scheduled = false;
          state.dispatchRemaining = state.queue.length;
          while (state.dispatchRemaining && !state.closed && state.started) {
            const listeners = this.listenerCount("message");
            if (!listeners && !local) {
              break;
            }
            const wire = takeQueued(state);
            if (listeners) {
              this.emit("message", clone.decode(wire));
            }
          }
          state.dispatchRemaining = 0;
          if (!state.closed && state.peerClosed && !state.queue.length) {
            close(this, state, immediate);
          } else if (local && state.queue.length) {
            state.pump();
          }
        };
        if (local) {
          immediate(drain).unref();
        } else {
          tick(drain);
        }
      };
      state.admit = (wire) => {
        if (state.queue.length >= capacity || state.bytes + wire.byteLength > byteCapacity) {
          return false;
        }
        state.queue.push(wire);
        state.bytes += wire.byteLength;
        return true;
      };
      if (!local) {
        this.on("newListener", (event) => {
          if (event === "message") {
            state.started = true;
            tick(() => {
              state.updateRef();
              state.pump();
            });
          }
        });
        this.on("removeListener", (event) => {
          if (event === "message") {
            state.updateRef();
          }
        });
        native.parentSubscribe((kind, wire) => {
          if (state.closed) {
            return;
          }
          if (kind === "message") {
            if (!state.admit(wire)) {
              this.close();
              this.emit(
                "messageerror",
                Object.assign(new Error("Worker receive queue is full"), {
                  code: "ERR_WORKER_MESSAGING_FAILED"
                })
              );
            } else {
              state.pump();
            }
          } else if (kind === "close") {
            close(this, state, (callback) => callback());
          }
        });
        native.parentRef(false);
      }
    }
    on(event, listener) {
      const result = super.on(event, listener);
      startOnLocalListener(this, event);
      return result;
    }
    addListener(event, listener) {
      return this.on(event, listener);
    }
    prependListener(event, listener) {
      const result = super.prependListener(event, listener);
      startOnLocalListener(this, event);
      return result;
    }
    removeListener(event, listener) {
      const state = portState(this);
      const hadListener = state.local && event === "message" && this.listenerCount(event);
      const result = super.removeListener(event, listener);
      if (hadListener && !this.listenerCount(event)) {
        state.explicitRef = null;
        state.updateRef();
      }
      return result;
    }
    off(event, listener) {
      return this.removeListener(event, listener);
    }
    postMessage(value, transferList) {
      const state = portState(this);
      if (state.closed && !state.local) {
        return;
      }
      if (state.local && !arguments.length) {
        throw Object.assign(new TypeError("A message value is required"), {
          code: "ERR_MISSING_ARGS"
        });
      }
      const buffers = transfers.prepare(transferList);
      const wire = clone.encode(value, buffers);
      transfers.validate(buffers);
      if (state.local) {
        const peer = state.peer && portState(state.peer);
        if (peer && !peer.admit(wire)) {
          status(native.queueFull);
        }
        transfers.finish(buffers);
        peer?.pump();
      } else {
        status(native.parentPost(wire));
        transfers.finish(buffers);
      }
    }
    start() {
      const state = portState(this);
      state.started = true;
      state.pump();
    }
    ref() {
      const state = portState(this);
      state.explicitRef = true;
      state.updateRef();
      return state.local ? void 0 : this;
    }
    unref() {
      const state = portState(this);
      state.explicitRef = false;
      state.updateRef();
      return state.local ? void 0 : this;
    }
    hasRef() {
      const state = portState(this);
      return !state.closed && (state.explicitRef ?? this.listenerCount("message") > 0);
    }
    close() {
      const state = portState(this);
      if (state.closed) {
        return;
      }
      if (!state.local) {
        native.parentClose();
        close(
          this,
          state,
          (notify) => tick(() => {
            native.parentFinishClose();
            notify();
          })
        );
        return;
      }
      const peer = state.peer;
      state.peer = null;
      close(this, state, immediate);
      if (peer) {
        const peerState = portState(peer);
        peerState.peer = null;
        peerState.peerClosed = true;
        peerState.pump();
      }
    }
  }
  function startOnLocalListener(port, event) {
    const state = portState(port);
    if (state.local && event === "message" && port.listenerCount(event) === 1) {
      state.explicitRef = null;
      state.started = true;
      state.updateRef();
      state.pump();
    }
  }
  class MessageChannel {
    constructor() {
      this.port1 = new MessagePort(secret, true);
      this.port2 = new MessagePort(secret, true);
      portState(this.port1).peer = this.port2;
      portState(this.port2).peer = this.port1;
    }
  }
  return {
    MessagePort,
    MessageChannel,
    receiveMessageOnPort,
    parentPort: native.isMainThread ? null : new MessagePort(secret)
  };
}

// mite/modules/workers/index.mjs
function createWorkers(host) {
  const { native, events, types, path, fileURLToPath, URL, process, clonePolicy } = host;
  const { EventEmitter } = events;
  const tick = process.nextTick.bind(process);
  const { transfers } = clonePolicy;
  const clone = createClone(types, clonePolicy.isMarkedUncloneable);
  const startupFrame = native.isMainThread ? void 0 : native.takeStartupData();
  const [initialWorkerData, inheritedEnvironment] = startupFrame === void 0 ? [] : clone.decode(startupFrame);
  const environmentData = new Map(inheritedEnvironment);
  const workers = /* @__PURE__ */ new WeakMap();
  function getEnvironmentData(key) {
    return environmentData.get(key);
  }
  function setEnvironmentData(key, value) {
    if (value === void 0) {
      environmentData.delete(key);
    } else {
      environmentData.set(key, value);
    }
  }
  function unsupported(name) {
    throw Object.assign(new Error(`${name} is not implemented`), {
      code: "ERR_MITE_UNSUPPORTED_API"
    });
  }
  function invalid(message) {
    throw Object.assign(new TypeError(message), { code: "ERR_INVALID_ARG_TYPE" });
  }
  function status(result) {
    if (result !== 0) {
      throw Object.assign(new Error("Worker channel cannot admit this message"), {
        code: result === native.queueFull ? "ERR_WORKER_MESSAGING_FAILED" : "ERR_WORKER_NOT_RUNNING"
      });
    }
  }
  function workerState(value) {
    const state = workers.get(value);
    if (!state) {
      invalid("Invalid Worker receiver");
    }
    return state;
  }
  const { MessagePort, MessageChannel, receiveMessageOnPort, parentPort } = createMessagePorts({
    native,
    EventEmitter,
    tick,
    immediate: host.immediate,
    clone,
    clonePolicy,
    transfers,
    status
  });
  class Worker extends EventEmitter {
    constructor(filename, options = {}) {
      super();
      if (typeof filename !== "string") {
        if (filename instanceof URL) {
          filename = fileURLToPath(filename);
        } else {
          invalid("Worker filename must be a path or file URL");
        }
      }
      if (!filename || filename.includes("\0") || /[\uD800-\uDFFF]/u.test(filename.replace(/[\uD800-\uDBFF][\uDC00-\uDFFF]/gu, ""))) {
        invalid("Worker filename must be valid Unicode without NUL");
      }
      if (!options || typeof options !== "object" || Array.isArray(options)) {
        invalid("Worker options must be an object");
      }
      let name = "";
      let execArgv;
      for (const key of Object.keys(options)) {
        if (key === "workerData" || key === "transferList") {
          continue;
        }
        const value = options[key];
        if (key === "name") {
          if (typeof value !== "string") {
            invalid("Worker name must be a string");
          }
          if (value.includes("\0") || value.length > 256) {
            invalid("Invalid Worker name");
          }
          name = value;
        } else if (key === "execArgv" && Array.isArray(value)) {
          execArgv = [...value];
          for (let i = 0; i < execArgv.length; i++) {
            const flag = execArgv[i];
            if (flag === "--experimental-require-module" || flag === "--no-experimental-require-module") {
              continue;
            }
            if (typeof flag === "string" && (flag.startsWith("--require=") && flag.length > 10 || flag.startsWith("--import=") && flag.length > 9)) {
              continue;
            }
            if (flag === "--require" || flag === "-r" || flag === "--import") {
              const request = execArgv[++i];
              if (typeof request === "string" && request && !request.startsWith("-")) {
                continue;
              }
            }
            unsupported("Worker option execArgv");
          }
        } else {
          unsupported(`Worker option ${key}`);
        }
      }
      if (!path.isAbsolute(filename) && !filename.startsWith("./") && !filename.startsWith("../")) {
        throw Object.assign(
          new TypeError("Worker filename must be absolute or start with ./ or ../"),
          { code: "ERR_WORKER_PATH" }
        );
      }
      const buffers = transfers.prepare(options.transferList);
      const data = options.workerData;
      const startup = data === void 0 && environmentData.size === 0 ? void 0 : clone.encode([data, [...environmentData]], buffers);
      const state = {
        id: 0,
        exited: false,
        code: void 0,
        resolve: null,
        termination: null,
        name
      };
      workers.set(this, state);
      const handleEvent = (kind, value) => {
        if (state.exited) {
          return;
        }
        if (kind === "message") {
          this.emit("message", clone.decode(value));
        } else if (kind === "error") {
          const error = new Error(value.message);
          if (typeof value.name === "string") {
            error.name = value.name;
          }
          if (typeof value.code === "string") {
            error.code = value.code;
          }
          if (typeof value.stack === "string") {
            error.stack = value.stack;
          }
          this.emit("error", error);
        } else if (kind === "online") {
          this.emit("online");
        } else if (kind === "exit") {
          state.exited = true;
          state.code = value;
          if (state.resolve) {
            state.resolve(value);
          }
          this.emit("exit", value);
        }
      };
      const entry = path.resolve(filename);
      transfers.validate(buffers);
      state.id = native.create(entry, name, handleEvent, startup, execArgv);
      transfers.finish(buffers);
    }
    postMessage(value, transferList) {
      const state = workerState(this);
      if (state.exited) {
        return;
      }
      const buffers = transfers.prepare(transferList);
      const wire = clone.encode(value, buffers);
      transfers.validate(buffers);
      status(native.post(state.id, wire));
      transfers.finish(buffers);
    }
    ref() {
      const state = workerState(this);
      if (!state.exited) {
        native.ref(state.id, true);
      }
      return this;
    }
    unref() {
      const state = workerState(this);
      if (!state.exited) {
        native.ref(state.id, false);
      }
      return this;
    }
    terminate() {
      const state = workerState(this);
      if (state.exited) {
        return Promise.resolve(state.code);
      }
      native.ref(state.id, true);
      if (!state.termination) {
        state.termination = new Promise((resolve) => {
          state.resolve = resolve;
        });
        native.terminate(state.id);
      }
      return state.termination;
    }
    get threadId() {
      const state = workerState(this);
      return state.exited ? -1 : state.id;
    }
    get threadName() {
      const state = workerState(this);
      return state.exited ? null : state.name;
    }
  }
  for (const name of ["stdin", "stdout", "stderr", "performance", "resourceLimits"]) {
    Object.defineProperty(Worker.prototype, name, {
      get() {
        workerState(this);
        return unsupported(`Worker.${name}`);
      }
    });
  }
  return {
    Worker,
    MessagePort,
    MessageChannel,
    receiveMessageOnPort,
    markAsUncloneable: clonePolicy.markAsUncloneable,
    markAsUntransferable: transfers.markAsUntransferable,
    isMarkedAsUntransferable: transfers.isMarkedAsUntransferable,
    isMainThread: native.isMainThread,
    isInternalThread: false,
    parentPort,
    workerData: native.isMainThread ? null : initialWorkerData,
    getEnvironmentData,
    setEnvironmentData,
    threadId: native.threadId,
    threadName: native.isMainThread ? "main" : native.name
  };
}
return createWorkers;
})()
