/* Generated from mite/modules/core/module.mjs; edit the ESM source. */
(function () {
'use strict';
// mite/modules/core/module-hooks.mjs
function createResolveHooks(host) {
  const hooks = [];
  let loadHooks = 0;
  function failure(code, message, Type = Error) {
    const error = new Type(message);
    error.code = code;
    return error;
  }
  function registerHooks(options) {
    if (options == null) {
      throw new TypeError("registerHooks requires an options object");
    }
    const { resolve, load } = options;
    for (const [name, value] of [
      ["resolve", resolve],
      ["load", load]
    ]) {
      if (value != null && typeof value !== "function") {
        throw failure("ERR_INVALID_ARG_TYPE", `${name} must be a function`, TypeError);
      }
    }
    const record = { resolve, load };
    if (resolve || load) {
      if (hooks.length >= 64) {
        throw failure("ERR_MITE_RESOLVE_HOOK_LIMIT", "At most 64 active hooks are supported");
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
            host.setLoadDispatcher(void 0);
          }
        }
      }
    };
  }
  function dispatch(specifier, parentURL, require2, importAttributes, lookupPaths, metadata) {
    if (!hooks.length) {
      return void 0;
    }
    const chain = hooks.filter((record) => record.resolve).map((record) => record.resolve);
    if (!chain.length) {
      return void 0;
    }
    const context = { parentURL, conditions: conditionsFor(require2) };
    if (!require2) {
      context.importAttributes = importAttributes;
    }
    function invoke(index, request, input) {
      if (typeof request !== "string") {
        throw failure("ERR_INVALID_ARG_TYPE", "Module specifier must be a string", TypeError);
      }
      if (index < 0) {
        return host.defaultResolve(request, input, require2, lookupPaths, metadata);
      }
      let called = false;
      const nextResolve = (nextRequest, changes) => {
        called = true;
        return invoke(
          index - 1,
          nextRequest,
          changes === void 0 ? input : { ...input, ...changes }
        );
      };
      const result = Reflect.apply(chain[index], void 0, [request, input, nextResolve]);
      if (result === null || typeof result !== "object" || typeof result.then === "function") {
        throw failure(
          "ERR_INVALID_RETURN_VALUE",
          "Resolve hook must synchronously return an object",
          TypeError
        );
      }
      if (!called && result.shortCircuit !== true) {
        throw failure(
          "ERR_INVALID_RETURN_PROPERTY_VALUE",
          "Resolve hook must call nextResolve or shortCircuit",
          TypeError
        );
      }
      if (typeof result.url !== "string") {
        throw failure(
          "ERR_INVALID_RETURN_PROPERTY_VALUE",
          "Resolve hook url must be a string",
          TypeError
        );
      }
      return result;
    }
    return invoke(chain.length - 1, specifier, context);
  }
  function conditionsFor(require2) {
    const conditions = require2 ? ["require", "node", "node-addons"] : ["node", "import", "node-addons"];
    if (host.requireModuleEnabled) {
      conditions.push("module-sync");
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
            "ERR_UNKNOWN_FILE_EXTENSION",
            `Unknown module file extension: ${url}`,
            TypeError
          );
        }
        return { format: sourceFormat, source: originalSource ?? host.readFileModuleSource(url) };
      }
      let called = false;
      const nextLoad = (nextURL, changes) => {
        if (nextURL !== url) {
          throw failure("ERR_MITE_UNSUPPORTED_API", "Use a resolve hook to redirect a module URL");
        }
        called = true;
        return invoke(index - 1, changes === void 0 ? input : { ...input, ...changes });
      };
      const result = Reflect.apply(chain[index], void 0, [url, input, nextLoad]);
      if (result === null || typeof result !== "object" || typeof result.then === "function") {
        throw failure(
          "ERR_INVALID_RETURN_VALUE",
          "Load hook must synchronously return an object",
          TypeError
        );
      }
      if (!called && result.shortCircuit !== true) {
        throw failure(
          "ERR_INVALID_RETURN_PROPERTY_VALUE",
          "Load hook must call nextLoad or shortCircuit",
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

// mite/modules/core/module.mjs
function createModuleUtilities(host) {
  const { isAbsolute, dirname, resolve } = host.path;
  const { URL, fileURLToPath, pathToFileURL } = host.url;
  const { get: urlHref } = Object.getOwnPropertyDescriptor(URL.prototype, "href");
  function createRequire(filename) {
    let path = filename;
    if (typeof filename !== "string" || !isAbsolute(filename)) {
      try {
        path = fileURLToPath(filename);
      } catch {
        const error = new TypeError(
          "filename must be a file URL object, file URL string, or absolute path string"
        );
        error.code = "ERR_INVALID_ARG_VALUE";
        throw error;
      }
    }
    return host.createRequire(path);
  }
  function findPackageJSON(specifier, base = "data:") {
    if (arguments.length === 0) {
      throw failure("ERR_MISSING_ARGS", "The specifier argument is required");
    }
    let request;
    try {
      request = `${specifier}`;
    } catch {
      throw failure("ERR_INVALID_ARG_TYPE", "The specifier must be a string or URL");
    }
    if (typeof base === "string") {
      base = isAbsolute(base) ? pathToFileURL(base) : new URL(base);
    }
    let baseHref;
    try {
      baseHref = Reflect.apply(urlHref, base, []);
    } catch {
      throw failure("ERR_INVALID_ARG_TYPE", "The base must be an absolute path or URL");
    }
    return host.findPackageJSON(request, baseHref);
  }
  function isBuiltin(name) {
    return typeof name === "string" && host.isBuiltin(name);
  }
  function failure(code, message, Type = TypeError) {
    const error = new Type(message);
    error.code = code;
    return error;
  }
  function requestString(request, allowEmpty = false) {
    if (typeof request !== "string") {
      throw failure("ERR_INVALID_ARG_TYPE", "Module ID must be a string");
    }
    if (!allowEmpty && !request) {
      throw failure("ERR_INVALID_ARG_VALUE", "Module ID must not be empty");
    }
  }
  function relative(request) {
    return request === "." || request === ".." || request.startsWith("./") || request.startsWith("../") || host.path.sep === "\\" && request.startsWith(".\\") || request.startsWith("..\\");
  }
  function Module(id = "", parent) {
    if (typeof id !== "string") {
      throw failure("ERR_INVALID_ARG_TYPE", "Module id must be a string");
    }
    this.id = id;
    this.path = dirname(id);
    this.exports = {};
    this.parent = parent;
    this.filename = null;
    this.loaded = false;
    this.children = [];
    if (parent && Array.isArray(parent.children)) {
      parent.children.push(this);
    }
  }
  Module.prototype.require = function require2(id) {
    requestString(id);
    return Module._load(id, this, false);
  };
  Module._cache = host.cache;
  Module.globalPaths = host.globalPaths;
  Module._nodeModulePaths = function nodeModulePaths(from) {
    return host.nodeModulePaths(from);
  };
  Module._resolveLookupPaths = function resolveLookupPaths(request, parent) {
    requestString(request, true);
    if (isBuiltin(request)) {
      return null;
    }
    if (relative(request)) {
      return [parent?.id && parent.filename ? dirname(parent.filename) : "."];
    }
    const paths = parent?.paths === void 0 ? [] : parent.paths;
    if (!Array.isArray(paths) || !Array.isArray(Module.globalPaths)) {
      throw failure("ERR_INVALID_ARG_VALUE", "Module lookup paths must be arrays");
    }
    return [...paths, ...Module.globalPaths];
  };
  Module._resolveFilename = function resolveFilename(request, parent, isMain, options) {
    requestString(request);
    if (isBuiltin(request)) {
      return host.resolveFilename(request, parent?.filename || resolve("noop.js"), []);
    }
    if (options?.conditions !== void 0) {
      throw failure(
        "ERR_MITE_UNSUPPORTED_API",
        "Custom CommonJS resolution conditions are not implemented",
        Error
      );
    }
    let paths;
    if (options?.paths !== void 0) {
      if (!Array.isArray(options.paths)) {
        throw failure("ERR_INVALID_ARG_VALUE", "options.paths must be an array");
      }
      if (relative(request)) {
        paths = options.paths;
      } else {
        paths = [];
        for (const from of options.paths) {
          const candidates = Module._resolveLookupPaths(request, {
            paths: Module._nodeModulePaths(from)
          });
          if (candidates) {
            for (const path of candidates) {
              if (!paths.includes(path)) {
                paths.push(path);
              }
            }
          }
        }
      }
    } else {
      paths = Module._resolveLookupPaths(request, parent);
    }
    const filename = parent?.filename || resolve("noop.js");
    return host.resolveFilename(request, filename, paths ?? []);
  };
  Module._load = function load(request, parent, isMain) {
    requestString(request);
    const filename = request.startsWith("node:") ? host.resolveFilename(request, parent?.filename || resolve("noop.js"), [], true) : Module._resolveFilename(request, parent, isMain);
    return host.loadResolved(filename, parent, isMain);
  };
  Object.defineProperty(Module.prototype, "isPreloading", {
    configurable: true,
    enumerable: true,
    get: host.isPreloading
  });
  Module.Module = Module;
  Module.createRequire = createRequire;
  Module.findPackageJSON = findPackageJSON;
  Module.isBuiltin = isBuiltin;
  Module.builtinModules = Object.freeze(host.builtinModules);
  Module.registerHooks = createResolveHooks(host);
  Module.syncBuiltinESMExports = host.syncBuiltinESMExports;
  host.setModuleConstructor(Module);
  return Module;
}
return createModuleUtilities;
})()
