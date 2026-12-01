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
  const apply = Reflect.apply;
  const keys = Object.keys;
  const descriptor = Object.getOwnPropertyDescriptor;
  const prototype = Object.getPrototypeOf;
  const define = Object.defineProperty;
  const array = Array.isArray;
  const iteratorSymbol = Symbol.iterator;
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
  const ErrorCtor = Error;
  const Exception = host.DOMException;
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
    const transfer = options == null ? void 0 : options.transfer;
    if (transfer !== void 0) {
      const iteratorMethod = transfer == null ? void 0 : transfer[iteratorSymbol];
      if (transfer === null || typeof transfer !== "object" && typeof transfer !== "function" || typeof iteratorMethod !== "function") {
        invalid("ERR_INVALID_ARG_TYPE", "transfer must be an iterable object");
      }
      const iterator = apply(iteratorMethod, transfer, []);
      const next = iterator.next;
      const first = apply(next, iterator, []);
      if (first === null || typeof first !== "object") {
        invalid("ERR_INVALID_ARG_TYPE", "Invalid transfer iterator result");
      }
      if (!first.done) {
        const error = new ErrorCtor("structuredClone transfer is not implemented");
        define(error, "code", {
          value: "ERR_MITE_UNSUPPORTED_API",
          configurable: true,
          writable: true,
          enumerable: true
        });
        throw error;
      }
    }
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
        let result2;
        try {
          if (resizable && apply(resizable, source, [])) {
            fail("Resizable buffers are not implemented");
          }
          const length2 = apply(bufferSize, source, []);
          binary += length2;
          if (binary > 1024 * 1024) {
            fail("Structured clone binary budget exceeded");
          }
          const bytes = new BytesCtor(source, 0, length2);
          result2 = new BufferCtor(length2);
          apply(bytesSet, new BytesCtor(result2), [bytes]);
        } catch {
          fail("ArrayBuffer cannot be cloned");
        }
        return remember(source, result2);
      }
      if (isTypedArray(source) || isDataView(source)) {
        let view;
        try {
          view = describeView(source);
        } catch {
          fail("Detached view cannot be cloned");
        }
        const [name, backing, offset, length2] = view;
        const result2 = restoreView(name, visit(backing, depth + 1), offset, length2);
        if (!result2) {
          fail("Typed array kind is unsupported");
        }
        return remember(source, result2);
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
        const result2 = remember(source, new MapCtor());
        const entries = mapEntries(source, property);
        for (let i = 0; i < entries.length; i++) {
          const entry = entries[i];
          apply(mapSet, result2, [visit(entry[0], depth + 1), visit(entry[1], depth + 1)]);
        }
        return result2;
      }
      if (collection === 2) {
        const result2 = remember(source, new SetCtor());
        const values = setValues(source, property);
        for (let i = 0; i < values.length; i++) {
          apply(setAdd, result2, [visit(values[i], depth + 1)]);
        }
        return result2;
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
      const result = remember(source, isArray ? new ArrayCtor(length) : new ObjectCtor());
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
        define(result, name, {
          value: visit(source[name], depth + 1),
          enumerable: true,
          writable: true,
          configurable: true
        });
      }
      return result;
    }
    return visit(value, 0);
  }
  return { structuredClone, markAsUncloneable, isMarkedUncloneable };
}
return createStructuredClone;
})()
