/** Bounded independent-heap message snapshots. Never move JavaScript objects between VMs. */
import createCollectionSnapshots from '../../runtime/bootstrap/clone/collections.mjs';
import createViewSnapshots from '../../runtime/bootstrap/clone/views.mjs';

export default function createClone(types, isMarkedUncloneable) {
  const { mapEntries, setValues } = createCollectionSnapshots();
  const { describeView, restoreView } = createViewSnapshots(types.isDataView);
  const apply = Reflect.apply;
  const MapCtor = Map;
  const SetCtor = Set;
  const mapSet = Map.prototype.set;
  const setAdd = Set.prototype.add;

  const encoder = new TextEncoder();
  const decoder = new TextDecoder('utf-8', { fatal: true });
  const arrayBufferBytes = Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, 'byteLength').get;
  const resizable = Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, 'resizable')?.get;
  const keys = Object.keys;
  const isArray = Array.isArray;
  const proto = Object.getPrototypeOf;
  const define = Object.defineProperty;

  function fail(message) {
    throw new DOMException(message, 'DataCloneError');
  }

  function encode(value) {
    const seen = new Map();
    const nodes = [];
    let properties = 0;
    let characters = 0;
    let binaryBytes = 0;

    function string(value) {
      characters += value.length;
      if (characters > 4 * 1024 * 1024) {
        fail('Worker message string budget exceeded');
      }
      return value;
    }

    function countProperties(count) {
      properties += count;
      if (properties > 131072) {
        fail('Worker message property budget exceeded');
      }
    }

    function visit(value, depth) {
      if (depth > 128) {
        fail('Worker message nesting budget exceeded');
      }
      if (value === null || typeof value === 'boolean') {
        return value;
      }
      if (typeof value === 'string') {
        return string(value);
      }
      if (typeof value === 'number') {
        if (Object.is(value, -0)) {
          return ['n', '-0'];
        }
        return Number.isFinite(value) ? value : ['n', String(value)];
      }
      if (typeof value === 'undefined') {
        return ['u'];
      }
      if (typeof value === 'bigint') {
        return ['i', string(String(value))];
      }
      if (typeof value !== 'object' || types.isProxy(value)) {
        fail('Value cannot be cloned');
      }
      if (types.isSharedArrayBuffer(value)) {
        fail('Shared memory is not supported by workers');
      }
      if (seen.has(value)) {
        return ['r', seen.get(value)];
      }
      if (nodes.length >= 65536) {
        fail('Worker message node budget exceeded');
      }
      const id = nodes.length;
      seen.set(value, id);
      nodes.push(null);
      const collection = types.collectionKind(value);
      if (collection === 1) {
        const entries = mapEntries(value, countProperties);
        for (let i = 0; i < entries.length; i++) {
          const entry = entries[i];
          entries[i] = [visit(entry[0], depth + 1), visit(entry[1], depth + 1)];
        }
        nodes[id] = ['m', entries];
      } else if (collection === 2) {
        const values = setValues(value, countProperties);
        for (let i = 0; i < values.length; i++) {
          values[i] = visit(values[i], depth + 1);
        }
        nodes[id] = ['s', values];
      } else if (types.isArrayBuffer(value)) {
        if (resizable && apply(resizable, value, [])) {
          fail('Resizable worker buffers are unsupported');
        }
        let bytes;
        try {
          bytes = new Uint8Array(value, 0, apply(arrayBufferBytes, value, []));
        } catch {
          fail('Detached worker message buffer');
        }
        binaryBytes += bytes.byteLength;
        if (binaryBytes > 1024 * 1024) {
          fail('Worker binary snapshot exceeds 1 MiB');
        }
        nodes[id] = ['b', Array.from(bytes)];
      } else if (types.isTypedArray(value) || types.isDataView(value)) {
        let view;
        try {
          view = describeView(value);
        } catch {
          fail('Detached worker view');
        }
        const [name, backing, offset, length] = view;
        nodes[id] = ['v', name, visit(backing, depth + 1), offset, length];
      } else {
        const array = isArray(value);
        if (!array) {
          if (isMarkedUncloneable(value)) {
            fail('Object is marked as uncloneable');
          }
          if (proto(value) !== Object.prototype && proto(value) !== null) {
            fail('This worker clone supports plain objects, arrays, collections and byte buffers');
          }
        }
        const names = keys(value);
        countProperties(names.length);
        if (array && value.length > 65536) {
          fail('Worker message property budget exceeded');
        }
        const entries = names.map((name) => [string(name), visit(value[name], depth + 1)]);
        nodes[id] = [array ? 'a' : 'o', entries, array ? value.length : 0];
      }
      return ['r', id];
    }

    const root = visit(value, 0);
    const bytes = encoder.encode(JSON.stringify([1, root, nodes]));
    if (bytes.byteLength > 8 * 1024 * 1024) {
      fail('Worker message exceeds 8 MiB');
    }
    return bytes;
  }

  function decode(bytes) {
    if (bytes.byteLength > 8 * 1024 * 1024) {
      fail('Worker wire exceeds 8 MiB');
    }
    const [version, root, nodes] = JSON.parse(decoder.decode(bytes));
    if (version !== 1 || !Array.isArray(nodes) || nodes.length > 65536) {
      fail('Invalid worker wire');
    }
    let binaryBytes = 0;
    const objects = nodes.map((node) => {
      if (!Array.isArray(node)) {
        fail('Invalid worker node');
      }
      if (node[0] === 'a') {
        if (!Number.isInteger(node[2]) || node[2] < 0 || node[2] > 65536) {
          fail('Invalid worker array');
        }
        return new Array(node[2]);
      }
      if (node[0] === 'o') {
        return {};
      }
      if (node[0] === 'm') {
        return new MapCtor();
      }
      if (node[0] === 's') {
        return new SetCtor();
      }
      if (node[0] === 'v') {
        return null;
      }
      if (node[0] === 'b') {
        if (
          !Array.isArray(node[1]) ||
          node[1].length > 1024 * 1024 ||
          node[1].some((n) => !Number.isInteger(n) || n < 0 || n > 255)
        ) {
          fail('Invalid worker bytes');
        }
        binaryBytes += node[1].length;
        if (binaryBytes > 1024 * 1024) {
          fail('Worker binary snapshot exceeds 1 MiB');
        }
        const result = new Uint8Array(node[1]);
        return result.buffer;
      }
      fail('Invalid worker type');
    });

    function unpack(value) {
      if (!Array.isArray(value)) {
        if (value === null || ['boolean', 'number', 'string'].includes(typeof value)) {
          return value;
        }
        fail('Invalid worker scalar');
      }
      if (
        value[0] === 'r' &&
        value.length === 2 &&
        Number.isInteger(value[1]) &&
        value[1] >= 0 &&
        value[1] < objects.length
      ) {
        return objects[value[1]];
      }
      if (value[0] === 'u' && value.length === 1) {
        return undefined;
      }
      if (value[0] === 'i' && value.length === 2 && typeof value[1] === 'string') {
        return BigInt(value[1]);
      }
      if (value[0] === 'n' && ['-0', 'NaN', 'Infinity', '-Infinity'].includes(value[1])) {
        return Number(value[1]);
      }
      fail('Invalid worker reference');
    }

    // Backing buffers are allocated before views, preserving offset and shared
    // buffer identity across multiple private views in the same snapshot.
    for (let id = 0; id < nodes.length; id++) {
      const node = nodes[id];
      if (node[0] !== 'v') {
        continue;
      }
      const [, name, reference, offset, length] = node;
      const backing = unpack(reference);
      if (
        node.length !== 5 ||
        typeof name !== 'string' ||
        !types.isArrayBuffer(backing) ||
        !Number.isInteger(offset) ||
        !Number.isInteger(length) ||
        offset < 0 ||
        length < 0
      ) {
        fail('Invalid worker view');
      }
      let view;
      try {
        view = restoreView(name, backing, offset, length);
      } catch {
        fail('Invalid worker view bounds');
      }
      if (!view) {
        fail('Unsupported worker view kind');
      }
      objects[id] = view;
    }
    let properties = 0;
    for (let id = 0; id < nodes.length; id++) {
      const [kind, entries] = nodes[id];
      if (kind !== 'a' && kind !== 'o' && kind !== 'm' && kind !== 's') {
        continue;
      }
      if (!Array.isArray(entries)) {
        fail('Invalid worker properties');
      }
      properties += entries.length * (kind === 'm' ? 2 : 1);
      if (properties > 131072) {
        fail('Worker message property budget exceeded');
      }
      if (kind === 's') {
        for (const value of entries) {
          apply(setAdd, objects[id], [unpack(value)]);
        }
        continue;
      }
      for (const pair of entries) {
        if (!Array.isArray(pair) || pair.length !== 2) {
          fail('Invalid worker property');
        }
        if (kind === 'm') {
          apply(mapSet, objects[id], [unpack(pair[0]), unpack(pair[1])]);
          continue;
        }
        if (
          typeof pair[0] !== 'string' ||
          (kind === 'a' && pair[0] === 'length') ||
          Object.hasOwn(objects[id], pair[0])
        ) {
          fail('Invalid worker property');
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
