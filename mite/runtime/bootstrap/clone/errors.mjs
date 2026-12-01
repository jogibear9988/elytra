/** Preserve the standard Error data fields using destination-realm constructors. */
export default function createErrorSnapshots() {
  const descriptor = Object.getOwnPropertyDescriptor;
  const define = Object.defineProperty;
  const hasOwn = Object.hasOwn;
  const types = Object.create(null);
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
    define(target, 'cause', { value, writable: true, configurable: true });
  }

  function describeError(source, string) {
    const sourceName = source.name;
    const name = typeof sourceName === 'string' && types[sourceName] ? sourceName : 'Error';
    const ownMessage = descriptor(source, 'message');
    const message =
      ownMessage && hasOwn(ownMessage, 'value') ? string(`${ownMessage.value}`) : null;
    const sourceStack = source.stack;
    const stack = typeof sourceStack === 'string' ? string(sourceStack) : null;
    const cause = descriptor(source, 'cause');
    return [name, message, stack, cause && hasOwn(cause, 'value') ? cause : undefined];
  }

  function restoreError(name, message, stack) {
    if (
      typeof name !== 'string' ||
      !types[name] ||
      (message !== null && typeof message !== 'string') ||
      (stack !== null && typeof stack !== 'string')
    ) {
      return undefined;
    }
    const Type = types[name];
    const error = message === null ? new Type() : new Type(message);
    define(error, 'stack', {
      value: stack === null ? undefined : stack,
      writable: true,
      configurable: true
    });
    return error;
  }

  return { describeError, restoreError, restoreCause };
}
