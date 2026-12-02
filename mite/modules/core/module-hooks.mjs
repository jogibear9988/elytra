/** Synchronous loader chains are local to the owning runtime realm. */
export default function createResolveHooks(host) {
  const hooks = [];
  let loadHooks = 0;

  function failure(code, message, Type = Error) {
    const error = new Type(message);
    error.code = code;
    return error;
  }

  function registerHooks(options) {
    if (options == null) {
      throw new TypeError('registerHooks requires an options object');
    }
    const { resolve, load } = options;
    for (const [name, value] of [
      ['resolve', resolve],
      ['load', load]
    ]) {
      if (value != null && typeof value !== 'function') {
        throw failure('ERR_INVALID_ARG_TYPE', `${name} must be a function`, TypeError);
      }
    }
    // Active dispatches and retained continuations hold snapshots of their chain.
    const record = { resolve, load };
    if (resolve || load) {
      if (hooks.length >= 64) {
        throw failure('ERR_MITE_RESOLVE_HOOK_LIMIT', 'At most 64 active hooks are supported');
      }
      hooks.push(record);
      if (load && ++loadHooks === 1) {
        host.setLoadDispatcher(dispatchLoad);
      }
    }
    return {
      deregister() {
        const index = hooks.indexOf(record);
        if (index !== -1) {
          hooks.splice(index, 1);
          if (record.load && --loadHooks === 0) {
            host.setLoadDispatcher(undefined);
          }
        }
      }
    };
  }

  function dispatch(specifier, parentURL, require, importAttributes, lookupPaths, metadata) {
    if (!hooks.length) {
      return undefined;
    }
    const chain = hooks.filter((record) => record.resolve).map((record) => record.resolve);
    if (!chain.length) {
      return undefined;
    }
    const context = { parentURL, conditions: conditionsFor(require) };
    if (!require) {
      context.importAttributes = importAttributes;
    }

    function invoke(index, request, input) {
      if (typeof request !== 'string') {
        throw failure('ERR_INVALID_ARG_TYPE', 'Module specifier must be a string', TypeError);
      }
      if (index < 0) {
        return host.defaultResolve(request, input, require, lookupPaths, metadata);
      }
      let called = false;

      const nextResolve = (nextRequest, changes) => {
        called = true;
        return invoke(
          index - 1,
          nextRequest,
          changes === undefined ? input : { ...input, ...changes }
        );
      };

      const result = Reflect.apply(chain[index], undefined, [request, input, nextResolve]);
      if (result === null || typeof result !== 'object' || typeof result.then === 'function') {
        throw failure(
          'ERR_INVALID_RETURN_VALUE',
          'Resolve hook must synchronously return an object',
          TypeError
        );
      }
      if (!called && result.shortCircuit !== true) {
        throw failure(
          'ERR_INVALID_RETURN_PROPERTY_VALUE',
          'Resolve hook must call nextResolve or shortCircuit',
          TypeError
        );
      }
      if (typeof result.url !== 'string') {
        throw failure(
          'ERR_INVALID_RETURN_PROPERTY_VALUE',
          'Resolve hook url must be a string',
          TypeError
        );
      }
      // Native loading validates the final URL, format and effective import attributes.
      return result;
    }

    return invoke(chain.length - 1, specifier, context);
  }

  function conditionsFor(require) {
    const conditions = require
      ? ['require', 'node', 'node-addons']
      : ['node', 'import', 'node-addons'];
    if (host.requireModuleEnabled) {
      conditions.push('module-sync');
    }
    return conditions;
  }

  function dispatchLoad(url, format, importAttributes, originalSource, formatHint, fromRequire) {
    const chain = hooks.filter((record) => record.load).map((record) => record.load);
    const context = {
      format: formatHint,
      importAttributes,
      conditions: conditionsFor(fromRequire)
    };

    function invoke(index, input) {
      if (index < 0) {
        const sourceFormat = format ?? input.format;
        if (!sourceFormat) {
          throw failure(
            'ERR_UNKNOWN_FILE_EXTENSION',
            `Unknown module file extension: ${url}`,
            TypeError
          );
        }
        return { format: sourceFormat, source: originalSource ?? host.readFileModuleSource(url) };
      }

      let called = false;

      const nextLoad = (nextURL, changes) => {
        if (nextURL !== url) {
          throw failure('ERR_MITE_UNSUPPORTED_API', 'Use a resolve hook to redirect a module URL');
        }
        called = true;
        return invoke(index - 1, changes === undefined ? input : { ...input, ...changes });
      };

      const result = Reflect.apply(chain[index], undefined, [url, input, nextLoad]);
      if (result === null || typeof result !== 'object' || typeof result.then === 'function') {
        throw failure(
          'ERR_INVALID_RETURN_VALUE',
          'Load hook must synchronously return an object',
          TypeError
        );
      }
      if (!called && result.shortCircuit !== true) {
        throw failure(
          'ERR_INVALID_RETURN_PROPERTY_VALUE',
          'Load hook must call nextLoad or shortCircuit',
          TypeError
        );
      }
      return result;
    }

    return invoke(chain.length - 1, context);
  }

  host.setResolveDispatcher(dispatch);
  return registerHooks;
}
