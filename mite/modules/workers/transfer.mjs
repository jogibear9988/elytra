/** Validate transfers before admission and detach only after the send succeeds. */
export default function createTransfers(native, isProxy) {
  const marked = new WeakSet();
  const weakAdd = WeakSet.prototype.add.bind(marked);
  const weakHas = WeakSet.prototype.has.bind(marked);
  const apply = Reflect.apply;
  const SetCtor = Set;
  const has = Set.prototype.has;
  const add = Set.prototype.add;
  const each = Set.prototype.forEach;
  const iterator = Symbol.iterator;
  const CloneError = DOMException;

  function markAsUntransferable(value) {
    if (isProxy(value)) {
      throw new TypeError('Proxy cannot be marked as untransferable');
    }
    if ((typeof value === 'object' && value !== null) || typeof value === 'function') {
      weakAdd(value);
    }
  }

  function isMarkedAsUntransferable(value) {
    return weakHas(value);
  }

  function checkBuffer(value) {
    if (weakHas(value) || !native.canTransferBuffer(value)) {
      throw new CloneError(
        'Transfer requires an unmarked, attached fixed ArrayBuffer',
        'DataCloneError'
      );
    }
  }

  function prepare(value) {
    if (value == null) {
      return undefined;
    }
    const method = value[iterator];
    if (
      (typeof value !== 'object' && typeof value !== 'function') ||
      typeof method !== 'function'
    ) {
      throw Object.assign(new TypeError('transferList must be iterable'), {
        code: 'ERR_INVALID_ARG_TYPE'
      });
    }
    const buffers = new SetCtor();
    let count = 0;
    for (const buffer of { [iterator]: () => apply(method, value, []) }) {
      if (++count > 65536 || apply(has, buffers, [buffer])) {
        throw new CloneError('Duplicate entry or too many transfer entries', 'DataCloneError');
      }
      checkBuffer(buffer);
      apply(add, buffers, [buffer]);
    }
    return count ? buffers : undefined;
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
