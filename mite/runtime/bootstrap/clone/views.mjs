/** Read actual view slots and construct the matching built-in view in the target realm. */
export default function createViewSnapshots(isDataView) {
  const descriptor = Object.getOwnPropertyDescriptor;
  const apply = Reflect.apply;
  const typed = Object.getPrototypeOf(Uint8Array.prototype);
  const typedBuffer = descriptor(typed, 'buffer').get;
  const typedOffset = descriptor(typed, 'byteOffset').get;
  const typedLength = descriptor(typed, 'length').get;
  const typedName = descriptor(typed, Symbol.toStringTag).get;
  const viewBuffer = descriptor(DataView.prototype, 'buffer').get;
  const viewOffset = descriptor(DataView.prototype, 'byteOffset').get;
  const viewLength = descriptor(DataView.prototype, 'byteLength').get;
  const constructors = Object.create(null);
  for (const name of [
    'DataView',
    'Int8Array',
    'Uint8Array',
    'Uint8ClampedArray',
    'Int16Array',
    'Uint16Array',
    'Int32Array',
    'Uint32Array',
    'Float16Array',
    'Float32Array',
    'Float64Array',
    'BigInt64Array',
    'BigUint64Array'
  ]) {
    if (typeof globalThis[name] === 'function') {
      constructors[name] = globalThis[name];
    }
  }

  function describeView(source) {
    if (isDataView(source)) {
      return [
        'DataView',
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
