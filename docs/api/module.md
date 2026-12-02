# node:module

Status: partial native Module constructor, CommonJS dispatch and synchronous
resolve API. The new interception/lookup slice passes five real Node/Mite groups
with `--expose-gc`, the native embedding host and rebuilt Firefly's embedded runtime
on macOS ARM64. Existing module/hook/CJS/data regressions also pass. Older utility
APIs have Linux/Windows evidence at 678c85e; that does not validate the new dispatcher
on those platforms. A controlled original Code-OSS CommonJS activation/command/
open-edit-save workflow also passes offscreen on macOS; visible input, PTYs and
arbitrary-extension acceptance remain open. See [current evidence](../status.md).

```js
import {createRequire, isBuiltin, builtinModules} from 'node:module';

const require = createRequire(import.meta.url);
const legacyDependency = require('./legacy-dependency.cjs');
console.log(require.resolve('./legacy-dependency.cjs'));
console.log(isBuiltin('node:fs'), builtinModules.includes('fs'));
```

This supports ESM applications consuming existing CommonJS dependencies; application
examples should continue to use modern ESM. The ordinary module and node:module
names share one default object and the same named functions. Mite's default export
is the actual constructible Module function. Module.Module is that same function,
and native-loaded CommonJS parent records use its prototype.

## import.meta.resolve(specifier)

Returns the resolved URL string synchronously, relative to the module that
supplied the function. It uses Mite's ESM package resolution, including
package imports, exports and the available import conditions. It does not
execute the target or require a relative file or directory to exist.

```js
const asset = import.meta.resolve('./templates/index.html');
const entry = import.meta.resolve('some-package');
```

An absolute URL can resolve even when Mite cannot load its scheme or
format. A missing package or a package's unexported path still throws.
Synchronous resolve hooks receive the ESM parent URL and import attributes.
A hook can return a URL directly. Mite's metadata-only default resolution
omits the format hint. Node's experimental parent URL argument is ignored,
and the existing platform limits on file URLs apply.

## createRequire(filename)

Accept an absolute native filename, file URL string or the runtime's URL object.
Return a new require function based at that location, without reading or executing
the base file. It may name a nonexistent file. A trailing directory separator
means a directory context; internally use an uncached synthetic parent filename.
File URL search/fragment components do not become part of the filesystem path.

The returned function uses the existing CommonJS resolver and cache, including
relative/directory modules, node_modules, package imports/exports and require
conditions. Its resolve/cache/main properties have the same supported behavior as
ordinary CommonJS require. An ESM entry has no require.main; a CommonJS entry keeps
its actual main module. Missing modules carry a requireStack beginning at the
synthetic parent's filename.

Separate generated require functions share loaded module instances. CommonJS
dependencies and ESM imports share their default/module.exports value; JSON imports
and require share the JSON cache. Deleting a cache entry permits an ordinary reload.
The synthetic parent itself is never inserted into require.cache. Native function
closures keep their context traceable by the GC, including when only resolve is
retained; no permanent synthetic-module root is added to the loader.

| Failure | Result |
| --- | --- |
| Missing, relative, non-string/non-URL, malformed or non-file URL base | TypeError, ERR_INVALID_ARG_VALUE |
| Base contains NUL | TypeError, ERR_INVALID_ARG_VALUE; deliberate early rejection rather than passing a truncated native path |
| Non-string ID passed to require or resolve | TypeError, ERR_INVALID_ARG_TYPE |
| Missing dependency | MODULE_NOT_FOUND with synthetic requireStack |
| Reserved but unimplemented Node builtin | ERR_MITE_UNSUPPORTED_BUILTIN; no local npm fallback |
| Native addon | ERR_MITE_UNSUPPORTED_NATIVE_ADDON |
| Synchronous require of a graph with top-level await | ERR_REQUIRE_ASYNC_MODULE |
| Synchronous CommonJS/ESM evaluation cycle | ERR_REQUIRE_CYCLE_MODULE |

require.resolve supports the actual options.paths lookup described below.
CommonJS also uses the startup search roots described there.
require.extensions remains unsupported.
Source-analyzed CommonJS named exports are described below.
Native Windows current-drive rooted paths and trailing backslashes pass the
678c85e native gate. Existing platform-specific loader limits,
including UNC module URLs, still apply.

## Synchronous require of ES modules

The read-only process.features.require_module getter reports whether the
current runtime enables this loading path. It defaults to true. Start Mite
with --no-experimental-require-module to disable it, or use
--experimental-require-module to re-enable it after an earlier flag. With
the feature disabled, explicit ES modules fail through require with
ERR_REQUIRE_ESM and automatic require-side syntax detection is skipped.
Static and dynamic ESM imports still work. Both resolvers omit the default
module-sync condition, including the default resolve-hook contexts.

CommonJS require and createRequire can load a local .mjs file, a .js file
within a type: module package, or a .js or extensionless file where syntax
detection selects ESM. Mite resolves and loads the full static graph
using the normal ESM loader before evaluating it. Top-level await in any
dependency raises ERR_REQUIRE_ASYNC_MODULE before module bodies start. A
CommonJS/ESM evaluation cycle raises ERR_REQUIRE_CYCLE_MODULE. Use import()
for asynchronous modules.

The result exposes the live module namespace. A default export without an
existing __esModule marker receives Node's CommonJS interop namespace with
that marker. An export named module.exports overrides the require result.
Successful loads are visible in require.cache and share evaluation with import.
Package imports and exports also support the module-sync condition.

The local Node differential tests cover a static ESM cycle, live updates, an
indirect top-level await, mixed evaluation cycles, and thrown module bodies.
When detecting a format, Mite tries the CommonJS wrapper grammar first, then
the ESM grammar if the first parse fails. Static imports, exports, import.meta,
top-level await and lexical redeclarations of CommonJS wrapper names can trigger
ESM detection. Dynamic import works in either format. Explicit package types and
.mjs/.cjs extensions take precedence for JavaScript filenames. Extensionless ESM
imports and CLI entries honor an explicit package type. CommonJS require instead
detects the format of extensionless files from the source. Synchronous data URLs
and Node's typeless-package warning remain outside this implementation. See [the native module graph design](../architecture/0211-synchronous-esm-require.md)
and [Node's CommonJS module contract](https://nodejs.org/api/modules.html#loading-ecmascript-modules-using-require).

## Module constructor and CommonJS dispatch

The default export, require('module'), require('node:module') and Module.Module
share the same constructor. `new Module(id, parent)` creates a real CommonJS
metadata object with exports, children, parent and loaded state. Loaded file
records also carry their actual filename/path and lookup paths; createRequire
uses a real but uncached synthetic parent. This does not implement every Node
Module internal such as _compile or _findPath.

`Module.prototype.require` consults the current Module._load on each call. Native
lexical require functions consult their actual parent's current require method,
so instance/prototype overrides and nested wrappers take effect before default
resolution or cache lookup. A wrapper can return a genuine virtual-module export
or delegate to the captured original. For ordinary requests, the default _load
consults the current _resolveFilename and then performs the native load. Prefixed
node: requests use the native builtin path without the mutable filename resolver
or cache, while registered native resolve hooks still participate. Unknown
require.resolve('node:missing') reports MODULE_NOT_FOUND; loading that unknown
builtin reports ERR_UNKNOWN_BUILTIN_MODULE. This is not an import-only stub.

```js
import Module, {createRequire} from 'node:module';
const require = createRequire(import.meta.url);
const original = Module._load;
const api = {answer: 42};
Module._load = function(request, parent, isMain) {
  if (request === 'application-api') return api;
  return Reflect.apply(original, this, arguments);
};
try {
  console.log(require('application-api') === api); // true
} finally {
  Module._load = original;
}
```

Native caching and cycles remain authoritative: a module is published before
executing its body, cycles see its partial exports, repeated loads reuse the actual
exports, and a failed load removes its provisional cache/parent-child entry.
Original exception identity survives cleanup and collection. Cached parents and
retained require functions remain GC-traced. Module._cache is the real native
CommonJS cache; replacing it is consulted by subsequent default loads. Existing
require.cache references retain the object assigned when those functions were made.
Bare builtin cache shadows are supported; node:-prefixed builtin loads bypass that
cache. Neither dispatcher invents an ESM namespace or bypasses native-addon/data/
synchronous-ESM restrictions.

## CommonJS lookup paths

`Module._resolveFilename(request, parent, isMain[, options])`,
`Module._resolveLookupPaths(request, parent)` and `Module._nodeModulePaths(from)`
are live methods used by the default loader. Returned paths govern actual package
lookup. Module._nodeModulePaths computes native ancestor node_modules directories;
parent.paths and Module.globalPaths contribute real roots. At startup,
Module.globalPaths takes entries from NODE_PATH, the user's .node_modules
and .node_libraries, and lib/node relative to Mite's installation prefix.
On Windows, that prefix is the executable's directory. On macOS and Linux,
it is the parent of the executable's directory. NODE_PATH uses the platform
path delimiter and ignores empty entries. Changing the environment after
startup does not recalculate the current loader's roots.

Use `--no-global-search-paths` to skip automatic roots, including NODE_PATH.
Workers inherit that search policy. ESM package resolution uses its own
package rules and does not consult the CommonJS global roots.

`require.resolve.paths(request)` calls the current Module._resolveLookupPaths
with the same parent as require. The default method returns null for builtins,
the parent directory for relative requests, and the configured search roots
for other requests. The call inspects paths without looking for a file or
evaluating a dependency. A retained paths function keeps its original
require context alive.

`require.resolve(request, {paths: [directory]})` and the corresponding
_resolveFilename option search actual roots without modifying the supplied array.
Relative requests use those directories directly; package requests expand through
node_modules ancestors and normal package main/exports rules. Default builtin
resolution does not consult filesystem lookup paths/options. Native admission
allows at most 1,024 final lookup paths, with string/NUL validation; exceeding it
uses ERR_MITE_MODULE_PATH_LIMIT. Invalid arrays use ERR_INVALID_ARG_VALUE, invalid
elements ERR_INVALID_ARG_TYPE. options.conditions remains explicitly unsupported
with ERR_MITE_UNSUPPORTED_API; this is separate from supported registerHooks
condition contexts.

These are tested partial internal APIs, not complete Node loader parity.
Unsupported Module internals, arbitrary cache/proxy mutation timing, automatic
global-folder discovery and full Windows path behavior remain outside this slice's
acceptance. See [ADR 0203](../architecture/0203-commonjs-module-interception.md).

The original controlled Code-OSS CommonJS interceptor now passes nested/repeated
require('vscode'), extension activation and its registered command, followed by
openTextDocument/showTextDocument and WorkspaceEdit/save with independent physical
file readback. The final binary's CJS repeat exits 0; the harness then sends two
authenticated helper-cleanup signals, and all 13 tracked native processes are
independently confirmed absent. An ESM control on the preceding SDK binary also
passes its workflow, with exit 0 and two cleanup signals before its 12 tracked
processes are absent. Full natural teardown is unaccepted; this immediate harness
cleanup is not itself evidence of a leak or runtime failure. These are local macOS
offscreen API workflows, not visible editor input, PTY, broad native-addon/extension
or all-platform acceptance.

## CommonJS named exports in ES modules

Local macOS Node24.15 differential acceptance covers static/dynamic namespace imports
from CommonJS files. Discovery uses pinned cjs-module-lexer 2.1.1's pure JavaScript
provider on LibJS; it needs no Wasm, Node host or V8. A guarded build-time adapter
retains already recognized names when a later unsupported getter appears, matching
measured Node24 native-lexer behavior. Original dependency bytes, hashes and MIT
notices remain preserved in the generated artifacts.

```js
// legacy.cjs: exports.answer = 42;
import legacy, { answer } from './legacy.cjs';
console.log(answer, legacy.answer);
```

Source analysis recognizes the provider's static assignment/property/transpiler
patterns, including literal bracket names. Comments, strings, templates and regular
expressions cannot fabricate exports; computed property names are not enumerated at
runtime. Reexport analysis follows real CommonJS resolution, unions relative/package
CommonJS names and breaks cycles without executing application modules. Builtin,
JSON and ESM reexports do not automatically add names. Unresolved reexports do not
invent names. A missing named import fails linking before CommonJS side effects.
Reexport analysis has an explicit depth limit of 512.

At evaluation, each namespace receives snapshots of recognized own properties from
the actual completed CommonJS export value. A getter can run; a getter exception
leaves that named value undefined, while own-property trap failures propagate.
Unrecognized getters are never invoked merely to discover names. The default and
'module.exports' markers reference the exact whole export value; CommonJS properties
with those names cannot shadow the namespace markers. Function exports and relative
cycles preserve real require/import object identity. Named snapshots do not change
when the default object later mutates.

Replacing require.cache[file].exports changes ordinary require results; the first
ESM import retains the value produced by successful CommonJS evaluation. An actual
cache deletion/reload refreshes that original value. Arbitrary source-file edits
and resolver/cache-hook changes after analysis are not yet accepted. Full Node
syntax-detection, native-addon or loader-hook parity does
not follow from these namespace checks. Fresh native Linux/Windows validation of
this slice remains open.

A resolve hook that recursively imports the very CommonJS URL currently being
analyzed cannot publish a second native module record. Mite reuses the first
namespace, whose names reflect the analysis available at its creation. Node24
rejects the measured case with ReferenceError; Mite's stable first-record behavior
is an intentional difference, not complete reentrant-analysis parity.

The unchanged compiled Code-OSS ZIP writer now runs with genuine yazl dependencies;
independent ZIP CRC/extracted-byte checks pass. This accepts that consumer, not
extension installation or a complete VS Code workbench.

## findPackageJSON(specifier, base)

Find the package manifest path synchronously. Pass a bare npm package name or
subpath to locate the package root, including self-references and scoped
packages. A relative specifier or an absolute file URL starts the search at
the resolved target. Use the containing module's filename or file URL as the
base for relative and bare specifiers. Directory URLs with a trailing slash
search from within that directory.

```js
import { findPackageJSON } from 'node:module';

const manifest = findPackageJSON('my-package', import.meta.url);
```

The lookup uses the built-in resolver independently of registered hooks.
It performs filesystem lookup without evaluating the requested module.
Bare lookup can return the candidate manifest path for an installed directory
without a manifest. Local lookup without a parent manifest returns the
resolved target path, matching Node 24. On Windows, self-reference and
nearest-scope results carry the extended-length path prefix. A bare dependency
lookup preserves its ordinary drive path. Missing local files and missing
packages throw ERR_MODULE_NOT_FOUND. The current API is
limited to local volumes and rejects package-import aliases such as `#config`
and non-file target protocols. See the [Node 24.15 reference](https://github.com/nodejs/node/blob/v24.15.0/doc/api/module.md#modulefindpackagejsonspecifier-base).

## isBuiltin(name)

Return true for an available Mite builtin, with or without node: prefix. Return
false for non-strings, unknown names and unavailable Node modules. For example,
fs and node:fs are true; unavailable v8 and http2 remain false. This is an
intentional inventory difference from Node, which provides those modules.

## builtinModules

A frozen sorted array of available bare builtin names, generated from the same
registry that loads them. Each listed name has both ESM and CommonJS load checks.
The wider list of reserved Node names is not a support inventory. Reassigning a
facade property cannot change the native resolver's registry or reserved-name
denial policy.

## Legacy node:constants

The legacy constants module exposes a frozen table of native filesystem flags,
file type and access masks, libuv copy flags, errno values, signals, scheduling
priorities and dynamic loader flags. Platform-specific values are present when
their native provider exposes them. CommonJS constants and node:constants return
the same object. The ESM default is that object and the available flags also have
named exports.

Prefer fs.constants and os.constants for new code. The legacy table currently
omits Node's cryptographic constants and filesystem flags outside Mite's existing
native inventory. The original fs-extra/graceful-fs storage path used by the
pinned Code-OSS device identity package passes local macOS checks. See
[Node's legacy implementation](https://github.com/nodejs/node/blob/v24.15.0/lib/constants.js).

## Startup require preloads

Use `-r <module>` or `--require=<module>` to run a startup module before the
entry file or eval source. The option uses the usual CommonJS lookup rules
from the startup working directory. It supports bare packages, local paths
and synchronous ES modules admitted by the normal require loader. Multiple
preloads run in command-line order. A preload can register resolve or load
hooks for later imports and requires.

## Startup import preloads

Use `--import <module>` or `--import=<module>` for asynchronous startup modules.
Mite completes the CommonJS preloads first, then imports each requested module
in order and awaits its evaluation before running the entry. Use a package
specifier, a path relative to the startup working directory, or a supported
module URL. The regular ESM loader, cache and module hooks apply.

A failed import stops startup. A preload with indefinitely pending top-level
await can leave the entry unexecuted when the event loop becomes idle. An entry
module that has started and then stalls in top-level await retains exit code 13.

Native Workers and forked runtimes inherit both kinds of preload by default.
An explicit `execArgv` supplies the child’s own loader flags. An empty array
clears inherited flags.

## registerHooks(options)

Register synchronous `resolve` and [`load` hooks](#loading-sources)
and receive an object with an idempotent `deregister()` method. Later
registrations execute first in each chain. Local macOS Node/Mite and embedded-host
GC tests pass. Resolve hooks passed native Linux at 6c613ec and Windows at
a56d183. See [current evidence](../status.md).

```js
import {registerHooks} from 'node:module';

const hooks = registerHooks({
  resolve(specifier, context, nextResolve) {
    if (specifier === 'app-config') {
      return nextResolve('./config.mjs', context);
    }
    return nextResolve(specifier, context);
  }
});
const config = await import('app-config');
hooks.deregister();
```

Hooks apply to subsequent dynamic imports, static edges in modules loaded after
registration, require and require.resolve, including createRequire. Static imports
in the registering module have already resolved. Multiple hooks form a LIFO chain;
nextResolve calls the next hook or the ordinary native resolver. Omitting its context
keeps the current context; supplied properties merge over it. The hook can change
the specifier, parentURL or package conditions. Native conditions are node/import/
node-addons and module-sync for ESM and require, node, node-addons and module-sync
for CommonJS.

Context includes parentURL (a file or data URL for ESM; a file URL for require)
and conditions. ESM also receives
importAttributes; CommonJS omits it. Hooks can return a different importAttributes
object, limited to the existing JSON type contract. Merely changing nextResolve's
context attributes does not replace the final result attributes, matching the
Node reference. No general attribute-dependent cache variants are implemented.
The new data target/parent paths pass local macOS Node/Mite differential and real
GC controls in standalone Mite and rebuilt embedded Firefly. An original controlled
Code-OSS extension fixture also passes activation, a command, document open/show
and edit/save with independent physical-file readback and clean native teardown.
This does not establish visible editor, PTY, arbitrary-extension/native-addon or
fresh Windows/Linux acceptance; see [data-module evidence](data-modules.md#validation).

Return a synchronous object with an absolute url. Call nextResolve or return
shortCircuit:true. The default resolver returns a null format for ambiguous
.js and extensionless files. The loader reads that source after the resolve
chain returns. Format hints must agree with known native types. For a file
extension handled by a load hook, a resolve hook may instead supply a custom
format hint. The resolve hook accepts local file modules, [data-URL JavaScript/JSON modules](data-modules.md), builtins
and registered native host modules; ordinary module cache identity is preserved.
Data-parent resolution supports builtins and absolute URLs; relative/package
imports fail without a file base. Data JSON still requires its type attribute. Unsupported protocols/private bridge URLs fail
explicitly. Native addons and synchronous CommonJS loading of data URLs remain unavailable.

Deregistration removes the hook from future chains, preserving an in-flight
snapshot. A saved nextResolve remains usable after its original call and removal;
it captures realm-owned state rather than a native stack frame. The loader roots
active hooks until deregistration or VM shutdown. This adds no privileged loader
to a renderer or preload.

| Failure / limit | Result |
| --- | --- |
| Null/missing options or invalid hook function | TypeError; invalid function has ERR_INVALID_ARG_TYPE |
| Promise/primitive/missing URL or broken continuation chain | TypeError; some malformed-result codes/messages differ from Node |
| Relative/invalid result URL | ERR_INVALID_URL |
| Unsupported URL scheme or private shim target | ERR_UNSUPPORTED_ESM_URL_SCHEME |
| Data target via CommonJS require / require.resolve | ERR_MITE_UNSUPPORTED_REQUIRE_ESM |
| Data URL/source/cache/record bound | ERR_MITE_DATA_MODULE_LIMIT |
| Mismatching format override | ERR_MITE_UNSUPPORTED_API |
| More than 64 active hook registrations or 1,024 conditions | ERR_MITE_RESOLVE_HOOK_LIMIT |

Asynchronous registration, worker inheritance and ASAR resolution are
unavailable. The initial resolution design is in
[ADR 0109](../architecture/0109-synchronous-resolve-hooks.md).

### Loading sources

A synchronous `load(url, context, nextLoad)` hook can transform local JavaScript
and JSON loaded through import or require. It receives the canonical URL, available
format hint, import attributes and default export conditions for the loading
path. Call `nextLoad(url, context)` to read the original source or return
`shortCircuit: true` to supply a replacement directly. The default loader
exposes UTF-8 source as a string. Return the resolved format and a string or
fixed, non-shared ArrayBuffer, TypedArray or DataView as `source`.

```js
import { registerHooks } from 'node:module';

const hook = registerHooks({
  load(url, context, nextLoad) {
    const loaded = nextLoad(url, context);
    if (new URL(url).pathname.endsWith('/settings.mjs')) {
      return { ...loaded, source: String(loaded.source).replace("'development'", "'test'") };
    }
    return loaded;
  }
});
const settings = await import('./settings.mjs');
hook.deregister();
```

Source replacements keep the original URL, import base and cache identity.
Relative imports in replacement file modules run through the normal resolver.
Hooks also receive the decoded source of JavaScript and JSON data URLs.
For data URLs, the initial context format is undefined unless the resolve chain
supplies a concrete hint. The final result must retain the MIME-selected format
and the existing [data-module limits](data-modules.md#limits-and-failures).

For CommonJS, the native loader uses the replacement for evaluation and for ESM
named-export discovery. This includes statically discovered CommonJS reexports.
The original file remains the module's cache key. A cached require reuses the
existing exports. Synchronous require of ES modules uses the same load chain
before evaluating a new ESM record. Top-level await and cyclic loader checks
still apply.

JSON imports require the existing `with { type: 'json' }` attribute. A plain
file URL shares the parsed object with CommonJS require. Imports with a query
or fragment retain separate URL identities and use their own transformed
source. An already cached CommonJS JSON value takes precedence for a plain
file import.

A load hook can turn an existing local file with an unrecognized extension
into an ES module. Use a custom format hint in the resolve hook or pass
`nextLoad(url, { format: 'text-settings' })` to read its source. The final
result must return `format: 'module'` with JavaScript source. A hook can also
supply the source directly with `shortCircuit: true`.

A resolve hook can use `shortCircuit: true` to assign a missing local file URL
to a virtual ES module. A load hook must supply its source. Relative imports
in that source use the virtual URL's directory and aliases reuse the same
module record. A virtual module cannot use the CommonJS, JSON or native addon
file extension.

Custom extensions and virtual modules are supported through ESM imports.
Known JavaScript and JSON formats retain their type. Use a resolve hook for
redirects. Native addons and custom URL protocols remain unavailable.
Builtins and native host modules use their existing loaders.

## syncBuiltinESMExports()

Copy the current own properties of CommonJS builtins into their existing ESM
named bindings. This updates prior named imports and namespace objects in the
current realm. Deleted properties become undefined. The fixed export names and
the default export object retain their identities. An own getter runs with the
builtin as its receiver and its exception propagates to the caller. The method
returns undefined.

This applies to Mite's builtins. User CommonJS modules and separately registered
Firefly host modules keep their existing export behavior.

## Remaining module APIs

Asynchronous register and compile-cache APIs are unavailable.
Constructible Module and its partial
CommonJS dispatch surface are described above. This does not supply a V8 compile
cache or certify every Code-OSS bootstrap/feature path. Its cache/diagnostic
imports use an explicit application-only [LibJS cache policy](../architecture/0106-code-oss-libjs-cache-policy.md),
not new Mite builtin exports; see the
[Code-OSS inventory](../compatibility/vscode.md).

Reference: [Node 24.15 module API](https://github.com/nodejs/node/blob/v24.15.0/doc/api/module.md).
