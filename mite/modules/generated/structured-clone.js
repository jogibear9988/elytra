/* Generated from mite/runtime/bootstrap/clone/structured-clone.mjs; edit the ESM source. */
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

// mite/runtime/bootstrap/clone/transfers.mjs
function createTransfers(native, CloneError) {
  const marked = /* @__PURE__ */ new WeakSet();
  const weakAdd = WeakSet.prototype.add.bind(marked);
  const weakHas = WeakSet.prototype.has.bind(marked);
  const apply = Reflect.apply;
  const SetCtor = Set;
  const has = Set.prototype.has;
  const add = Set.prototype.add;
  const each = Set.prototype.forEach;
  const iterator = Symbol.iterator;
  const { isProxy } = native;
  function markAsUntransferable(value) {
    if (isProxy(value)) {
      throw new TypeError("Proxy cannot be marked as untransferable");
    }
    if (typeof value === "object" && value !== null || typeof value === "function") {
      weakAdd(value);
    }
  }
  function isMarkedAsUntransferable(value) {
    return weakHas(value);
  }
  function checkBuffer(value) {
    if (weakHas(value) || !native.canTransferBuffer(value)) {
      throw new CloneError(
        "Transfer requires an unmarked, attached fixed ArrayBuffer",
        "DataCloneError"
      );
    }
  }
  function prepare(value) {
    if (value == null) {
      return void 0;
    }
    const method = value[iterator];
    if (typeof value !== "object" && typeof value !== "function" || typeof method !== "function") {
      throw Object.assign(new TypeError("transferList must be iterable"), {
        code: "ERR_INVALID_ARG_TYPE"
      });
    }
    const buffers = new SetCtor();
    let count = 0;
    for (const buffer of { [iterator]: () => apply(method, value, []) }) {
      if (++count > 65536 || apply(has, buffers, [buffer])) {
        throw new CloneError("Duplicate entry or too many transfer entries", "DataCloneError");
      }
      checkBuffer(buffer);
      apply(add, buffers, [buffer]);
    }
    return count ? buffers : void 0;
  }
  function validate(buffers) {
    if (buffers) {
      apply(each, buffers, [checkBuffer]);
    }
  }
  function finish(buffers) {
    if (buffers) {
      apply(each, buffers, [native.detachTransferBuffer]);
    }
  }
  return { prepare, validate, finish, markAsUntransferable, isMarkedAsUntransferable };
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

// mite/runtime/bootstrap/clone/structured-clone.mjs
function createStructuredClone(host) {
  const { mapEntries, setValues } = createCollectionSnapshots();
  const { describeError, restoreError, restoreCause } = createErrorSnapshots();
  const apply = Reflect.apply;
  const keys = Object.keys;
  const descriptor = Object.getOwnPropertyDescriptor;
  const prototype = Object.getPrototypeOf;
  const define = Object.defineProperty;
  const array = Array.isArray;
  const regexpPrototype = RegExp.prototype;
  const ArrayCtor = Array;
  const ObjectCtor = Object;
  const MapCtor = Map;
  const SetCtor = Set;
  const DateCtor = Date;
  const RegExpCtor = RegExp;
  const BufferCtor = ArrayBuffer;
  const BytesCtor = Uint8Array;
  const TypeErrorCtor = TypeError;
  const Exception = host.DOMException;
  const transfers = createTransfers(host.types, Exception);
  const setHas = Set.prototype.has;
  const uncloneable = /* @__PURE__ */ new WeakSet();
  const weakAdd = WeakSet.prototype.add;
  const weakHas = WeakSet.prototype.has;
  const {
    isProxy,
    isSharedArrayBuffer,
    isArrayBuffer,
    isTypedArray,
    isDataView,
    isOrdinaryObject,
    isCloneableError,
    collectionKind
  } = host.types;
  const mapHas = Map.prototype.has;
  const mapGet = Map.prototype.get;
  const mapSet = Map.prototype.set;
  const setAdd = Set.prototype.add;
  const dateTime = Date.prototype.getTime;
  const regexpSource = descriptor(RegExp.prototype, "source").get;
  const bigintString = BigInt.prototype.toString;
  const bufferSize = descriptor(ArrayBuffer.prototype, "byteLength").get;
  const resizable = descriptor(ArrayBuffer.prototype, "resizable")?.get;
  const bytesSet = Uint8Array.prototype.set;
  const { describeView, restoreView } = createViewSnapshots(isDataView);
  const flags = [];
  for (const [name, flag] of [
    ["hasIndices", "d"],
    ["global", "g"],
    ["ignoreCase", "i"],
    ["multiline", "m"],
    ["dotAll", "s"],
    ["unicode", "u"],
    ["unicodeSets", "v"],
    ["sticky", "y"]
  ]) {
    const getter = descriptor(RegExp.prototype, name)?.get;
    if (getter) {
      flags[flags.length] = [getter, flag];
    }
  }
  const unsupportedGetters = [];
  const unsupportedMethods = [];
  const brandArguments = ["x-mite-structured-clone-brand"];
  const unsupportedPrototypes = [];
  for (const [name, property] of [
    ["Blob", "size"],
    ["File", "name"],
    ["URL", "href"],
    ["URLSearchParams", "size"],
    ["AbortSignal", "aborted"],
    ["AbortController", "signal"],
    ["Request", "url"],
    ["Response", "status"],
    ["ReadableStream", "locked"],
    ["WritableStream", "locked"],
    ["TransformStream", "readable"]
  ]) {
    const ctor = globalThis[name];
    if (typeof ctor !== "function") {
      continue;
    }
    const base = ctor.prototype;
    unsupportedPrototypes[unsupportedPrototypes.length] = base;
    for (let p = base; p; p = prototype(p)) {
      const getter = descriptor(p, property)?.get;
      if (getter) {
        unsupportedGetters[unsupportedGetters.length] = getter;
        break;
      }
    }
  }
  for (const name of ["Headers", "FormData"]) {
    const ctor = globalThis[name];
    if (typeof ctor !== "function") {
      continue;
    }
    unsupportedPrototypes[unsupportedPrototypes.length] = ctor.prototype;
    const method = descriptor(ctor.prototype, "has")?.value;
    if (typeof method === "function") {
      unsupportedMethods[unsupportedMethods.length] = method;
    }
  }
  function fail(message) {
    throw new Exception(message, "DataCloneError");
  }
  function invalid(code, message) {
    const error = new TypeErrorCtor(message);
    define(error, "code", { value: code, configurable: true, writable: true, enumerable: true });
    throw error;
  }
  function brand(method, value, argumentsList = []) {
    try {
      return { value: apply(method, value, argumentsList) };
    } catch {
      return void 0;
    }
  }
  function markAsUncloneable(value) {
    if (value === null || typeof value !== "object" && typeof value !== "function") {
      return;
    }
    if (isProxy(value)) {
      throw new TypeErrorCtor("Cannot mark a Proxy as uncloneable");
    }
    apply(weakAdd, uncloneable, [value]);
  }
  function isMarkedUncloneable(value) {
    return apply(weakHas, uncloneable, [value]);
  }
  function structuredClone(value, options = void 0) {
    if (arguments.length === 0) {
      invalid("ERR_MISSING_ARGS", "A value is required");
    }
    if (options != null && typeof options !== "object" && typeof options !== "function") {
      invalid("ERR_INVALID_ARG_TYPE", "options must be an object");
    }
    const transfer = options?.transfer;
    if (transfer === null) {
      invalid("ERR_INVALID_ARG_TYPE", "transfer must be an iterable object");
    }
    const buffers = transfers.prepare(transfer);
    const pending = [];
    const seen = new MapCtor();
    let nodes = 0;
    let properties = 0;
    let characters = 0;
    let binary = 0;
    function string(value2) {
      characters += value2.length;
      if (characters > 4 * 1024 * 1024) {
        fail("Structured clone string budget exceeded");
      }
      return value2;
    }
    function property(count = 1) {
      if ((properties += count) > 131072) {
        fail("Structured clone property budget exceeded");
      }
    }
    function remember(source, target) {
      apply(mapSet, seen, [source, target]);
      return target;
    }
    function visit(source, depth) {
      if (depth > 128) {
        fail("Structured clone nesting budget exceeded");
      }
      if (typeof source === "string") {
        return string(source);
      }
      if (typeof source === "bigint") {
        string(apply(bigintString, source, []));
        return source;
      }
      if (source === null || typeof source === "undefined" || typeof source === "boolean" || typeof source === "number") {
        return source;
      }
      if (typeof source !== "object" || isProxy(source)) {
        fail("Value cannot be cloned");
      }
      if (isSharedArrayBuffer(source)) {
        fail("Shared memory cloning is not implemented");
      }
      if (apply(mapHas, seen, [source])) {
        return apply(mapGet, seen, [source]);
      }
      if (++nodes > 65536) {
        fail("Structured clone node budget exceeded");
      }
      if (isArrayBuffer(source)) {
        let result3;
        try {
          if (resizable && apply(resizable, source, [])) {
            fail("Resizable buffers are not implemented");
          }
          const length2 = apply(bufferSize, source, []);
          binary += length2;
          if (binary > 1024 * 1024) {
            fail("Structured clone binary budget exceeded");
          }
          result3 = new BufferCtor(length2);
          if (buffers && apply(setHas, buffers, [source])) {
            pending[pending.length] = [source, result3, length2];
          } else {
            const bytes = new BytesCtor(source, 0, length2);
            apply(bytesSet, new BytesCtor(result3), [bytes]);
          }
        } catch {
          fail("ArrayBuffer cannot be cloned");
        }
        return remember(source, result3);
      }
      if (isTypedArray(source) || isDataView(source)) {
        let view;
        try {
          view = describeView(source);
        } catch {
          fail("Detached view cannot be cloned");
        }
        const [name, backing, offset, length2] = view;
        const result3 = restoreView(name, visit(backing, depth + 1), offset, length2);
        if (!result3) {
          fail("Typed array kind is unsupported");
        }
        return remember(source, result3);
      }
      const date = brand(dateTime, source);
      if (date) {
        return remember(source, new DateCtor(date.value));
      }
      const regexp = source === regexpPrototype ? void 0 : brand(regexpSource, source);
      if (regexp) {
        let encoded = "";
        for (let i = 0; i < flags.length; ++i) {
          if (apply(flags[i][0], source, [])) {
            encoded += flags[i][1];
          }
        }
        return remember(source, new RegExpCtor(string(regexp.value), encoded));
      }
      const collection = collectionKind(source);
      if (collection === 1) {
        const result3 = remember(source, new MapCtor());
        const entries = mapEntries(source, property);
        for (let i = 0; i < entries.length; i++) {
          const entry = entries[i];
          apply(mapSet, result3, [visit(entry[0], depth + 1), visit(entry[1], depth + 1)]);
        }
        return result3;
      }
      if (collection === 2) {
        const result3 = remember(source, new SetCtor());
        const values = setValues(source, property);
        for (let i = 0; i < values.length; i++) {
          apply(setAdd, result3, [visit(values[i], depth + 1)]);
        }
        return result3;
      }
      if (isCloneableError(source)) {
        if (isMarkedUncloneable(source)) {
          fail("Object is marked as uncloneable");
        }
        const [name, message, stack, cause] = describeError(source, string);
        const result3 = remember(source, restoreError(name, message, stack));
        if (cause) {
          property();
          restoreCause(result3, visit(cause.value, depth + 1));
        }
        return result3;
      }
      const isArray = array(source);
      if (!isArray && !isOrdinaryObject(source)) {
        fail("Native or host value cannot be cloned");
      }
      if (!isArray) {
        if (isMarkedUncloneable(source)) {
          fail("Object is marked as uncloneable");
        }
        for (let i = 0; i < unsupportedGetters.length; ++i) {
          if (brand(unsupportedGetters[i], source)) {
            fail("Host value cloning is not implemented");
          }
        }
        for (let i = 0; i < unsupportedMethods.length; ++i) {
          if (brand(unsupportedMethods[i], source, brandArguments)) {
            fail("Host value cloning is not implemented");
          }
        }
        let p = prototype(source);
        for (let n = 0; p; ++n) {
          if (n >= 128 || isProxy(p)) {
            fail("Unsupported object prototype chain");
          }
          for (let i = 0; i < unsupportedPrototypes.length; ++i) {
            if (p === unsupportedPrototypes[i]) {
              fail("Host value cloning is not implemented");
            }
          }
          p = prototype(p);
        }
      }
      const length = isArray ? source.length : 0;
      if (length > 65536) {
        fail("Structured clone array budget exceeded");
      }
      const result2 = remember(source, isArray ? new ArrayCtor(length) : new ObjectCtor());
      const names = keys(source);
      if (properties + names.length > 131072) {
        fail("Structured clone property budget exceeded");
      }
      for (let i = 0; i < names.length; ++i) {
        const name = names[i];
        const own = descriptor(source, name);
        if (!own?.enumerable) {
          continue;
        }
        property();
        string(name);
        define(result2, name, {
          value: visit(source[name], depth + 1),
          enumerable: true,
          writable: true,
          configurable: true
        });
      }
      return result2;
    }
    const result = visit(value, 0);
    transfers.validate(buffers);
    for (let i = 0; i < pending.length; i++) {
      const pair = pending[i];
      const bytes = new BytesCtor(pair[0], 0, pair[2]);
      apply(bytesSet, new BytesCtor(pair[1]), [bytes]);
    }
    transfers.finish(buffers);
    return result;
  }
  return { structuredClone, markAsUncloneable, isMarkedUncloneable, transfers };
}
return createStructuredClone;
})()
