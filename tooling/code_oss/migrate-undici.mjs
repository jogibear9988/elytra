/** Verified removal of only an exact previously audited undici adapter, before canonical --refresh. */
import fs from 'node:fs';
import path from 'node:path';
import { createHash, randomUUID } from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { verifiedRefresh } from './compile-refresh.mjs';
import { verifyPackageAdditions } from './package-adaptations.mjs';
import { transformUndici } from './undici.mjs';

const repository = fileURLToPath(new URL('../../', import.meta.url));
const pin = JSON.parse(fs.readFileSync(path.join(repository, 'vendor/undici/manifest.json')));

const hash = (bytes) => createHash('sha256').update(bytes).digest('hex');

// Preserve the old probe transform only to authenticate previously written stages.
const featurePath = 'lib/util/runtime-features.js';
const featureSha256 = pin.runtimeFiles.find((file) => file.path === featurePath).sha256;
const featureProbe = 'function detectRuntimeFeatureByExportedProperty (moduleName, property) {';

export function transformLegacyUndiciFeatures(bytes) {
  if (hash(bytes) !== featureSha256 || bytes.toString('utf8').split(featureProbe).length !== 2) {
    throw Error('Undici7.29.1 optional feature probe drift');
  }
  return Buffer.from(
    bytes.toString('utf8').replace(
      featureProbe,
      'let __elytraUndiciFeatureStatus\n\n' +
        featureProbe +
        `
  if (typeof process.versions.mite === 'string' && process.versions.node === undefined && process.versions.electron === undefined && !require('node:module').isBuiltin(moduleName)) {
    if (moduleName !== 'node:worker_threads' || property !== 'markAsUncloneable') {
      throw Object.assign(new Error('Unaudited undici optional feature'), {code:'ERR_CODE_OSS_UNDICI_FEATURE'})
    }
    const key = '_vscodeLibJSUndiciFeaturesStatus'
    if (!__elytraUndiciFeatureStatus) {
      if (Object.hasOwn(process,key)) throw Object.assign(new Error('Conflicting undici feature status'), {code:'ERR_CODE_OSS_UNDICI_FEATURE'})
      const status = Object.freeze({package:'undici',version:'7.29.1',module:'node:worker_threads',feature:'markAsUncloneable',available:false,reason:'The native builtin registry reports no worker_threads implementation'})
      Object.defineProperty(process,key,{value:status,enumerable:false,writable:false,configurable:false})
      __elytraUndiciFeatureStatus = status
    }
    return false
  }`
    )
  );
}

const webidlPath = 'lib/web/webidl/index.js';
const webidlSha256 = pin.runtimeFiles.find((file) => file.path === webidlPath).sha256;
const webidlProbe = 'webidl.is.MessagePort = webidl.util.MakeTypeAssertion(MessagePort)';

export function transformLegacyUndiciWebIDL(bytes) {
  if (hash(bytes) !== webidlSha256 || bytes.toString('utf8').split(webidlProbe).length !== 2) {
    throw Error('Undici7.29.1 ambient MessagePort assertion drift');
  }
  return Buffer.from(
    bytes.toString('utf8').replace(
      webidlProbe,
      `const __elytraMiteNoMessagePort = typeof process.versions.mite === 'string' && process.versions.node === undefined && process.versions.electron === undefined && typeof MessagePort === 'undefined'
webidl.is.MessagePort = __elytraMiteNoMessagePort ? () => false : webidl.util.MakeTypeAssertion(MessagePort)
if (__elytraMiteNoMessagePort) {
  const key = '_vscodeLibJSUndiciWebIDLStatus'
  if (Object.hasOwn(process,key)) throw Object.assign(new Error('Conflicting undici WebIDL status'),{code:'ERR_CODE_OSS_UNDICI_WEBIDL'})
  Object.defineProperty(process,key,{value:Object.freeze({package:'undici',version:'7.29.1',feature:'ambient-MessagePort',available:false,reason:'Mite has no ambient MessagePort constructor; the optional type assertion cannot match'}),enumerable:false,writable:false,configurable:false})
}`
    )
  );
}

const revisions = new Map([
  [
    'fbb6d56a91df533cb8c2e2d3a83aba66ec6ce33dbecdc22e263f02a75c41443a',
    { adaptation: 'undefined-unused-node-version-metadata', transforms: [] }
  ],
  [
    'c717eeb2234ea908169f01051a98213dfd8829043e910bb927ae9df6f85fb10a',
    {
      adaptation: 'undefined-unused-node-version-metadata-and-native-optional-feature-query',
      transforms: [[featurePath, transformLegacyUndiciFeatures]]
    }
  ],
  [
    '67feb24790019995b26889d4cd47957d16804e31f270e2a609f7efe30606d43a',
    {
      adaptation:
        'undefined-node-metadata-native-optional-feature-query-and-ambient-messageport-trait',
      transforms: [
        [featurePath, transformLegacyUndiciFeatures],
        [webidlPath, transformLegacyUndiciWebIDL]
      ]
    }
  ],
  [
    '2981caef2dec9698eec39776e6954270119221cdb8b878f58ebafd3297aeff59',
    {
      adaptation: 'undefined-node-metadata-and-ambient-messageport-trait',
      transforms: [[webidlPath, transformLegacyUndiciWebIDL]]
    }
  ]
]);

export function prepareUndiciMigration(stage) {
  stage = fs.realpathSync(stage);
  const checked = verifiedRefresh(stage);
  const manifestFile = path.join(stage, 'ELYTRA-COMPILE.json');
  const manifestBytes = fs.readFileSync(manifestFile);
  const previous = checked.previous;
  const records = previous.packageAdaptations;
  if (
    !Array.isArray(records) ||
    records.filter((record) => record.name === 'undici').length !== 1
  ) {
    throw Error('Expected exactly one legacy undici adapter');
  }
  const original = fs.readFileSync(path.join(repository, 'vendor/undici/lib/core/util.js'));
  const target = fs.realpathSync(path.join(stage, 'node_modules/undici/lib/core/util.js'));
  const location = path.dirname(path.dirname(path.dirname(target)));

  const relative = (file) =>
    path.relative(stage, path.join(location, file)).split(path.sep).join('/');

  const old = records.find((record) => record.name === 'undici');
  const revision = revisions.get(old.adapterSource?.sha256);
  if (!revision) {
    throw Error('Unknown prior undici adapter');
  }
  const changedPaths = new Set(['lib/core/util.js']);
  const extraRestores = revision.transforms.map(([name, transform]) => {
    changedPaths.add(name);
    const original = fs.readFileSync(path.join(repository, 'vendor/undici', name));
    const record = {
      path: relative(name),
      sourceSha256: hash(original),
      outputSha256: hash(transform(original))
    };
    return { original, record };
  });
  const expected = {
    name: pin.name,
    version: pin.version,
    path: relative('lib/core/util.js'),
    sourceSha256: pin.sourceSha256,
    outputSha256: hash(transformUndici(original)),
    packageSha256: pin.packageSha256,
    adaptation: revision.adaptation,
    ...(extraRestores.length ? { additionalFiles: extraRestores.map(({ record }) => record) } : {}),
    condition: 'actual Mite without Node/Electron version markers',
    auditFiles: pin.runtimeFiles
      .filter((file) => !changedPaths.has(file.path))
      .map((file) => ({ path: relative(file.path), sha256: file.sha256 })),
    adapterSource: { path: 'tooling/code_oss/undici.mjs', sha256: old.adapterSource.sha256 }
  };
  if (JSON.stringify(old) !== JSON.stringify(expected)) {
    throw Error('Legacy undici provenance differs from the exact audited adapter');
  }
  verifyPackageAdditions(stage, [old], [{ plan: { record: expected } }]);
  // A byte-local splice removes this one array entry. No other manifest value,
  // field order, whitespace or another package adapter is regenerated.
  const text = manifestBytes.toString('utf8');
  const serialized = JSON.stringify(old, null, 2)
    .split('\n')
    .map((line) => '    ' + line)
    .join('\n');
  const index = text.indexOf(serialized);
  if (index < 0 || text.indexOf(serialized, index + 1) !== -1) {
    throw Error('Legacy undici record serialization drift');
  }
  let start = index;
  let end = index + serialized.length;
  if (text.slice(end, end + 2) === ',\n') {
    end += 2;
  } else if (text.slice(start - 2, start) === ',\n') {
    start -= 2;
  }
  const next = Buffer.from(text.slice(0, start) + text.slice(end));
  const expectedManifest = {
    ...previous,
    packageAdaptations: records.filter((record) => record !== old)
  };
  if (JSON.stringify(JSON.parse(next)) !== JSON.stringify(expectedManifest)) {
    throw Error('Migration changed unrelated metadata');
  }
  return {
    stage,
    restores: [
      { target, original },
      ...extraRestores.map(({ record, original }) => ({
        target: fs.realpathSync(path.join(stage, record.path)),
        original
      }))
    ],
    manifestFile,
    manifestBytes,
    next,
    sourceSha256: hash(fs.readFileSync(target)),
    manifestSha256: hash(manifestBytes),
    remainingAdapters: expectedManifest.packageAdaptations.length
  };
}

export function applyUndiciMigration(plan) {
  // Recheck every source/adapter hash immediately before the first mutation.
  const fresh = prepareUndiciMigration(plan.stage);
  if (fresh.sourceSha256 !== plan.sourceSha256 || fresh.manifestSha256 !== plan.manifestSha256) {
    throw Error('Stage changed after migration preflight');
  }
  plan = fresh;
  const suffix = '.undici-migration-' + randomUUID();
  const restores = plan.restores.map((item) => ({ ...item, temp: item.target + suffix }));
  const manifestTemp = plan.manifestFile + suffix;
  const backup = plan.manifestFile + suffix + '.previous';
  for (const item of restores) {
    fs.writeFileSync(item.temp, item.original, { flag: 'wx' });
  }
  fs.writeFileSync(manifestTemp, plan.next, { flag: 'wx' });
  // Once the completion manifest is absent, interrupted migrations fail closed.
  // Retain its exact original bytes for manual recovery/audit.
  fs.renameSync(plan.manifestFile, backup);
  for (const item of restores) {
    fs.renameSync(item.temp, item.target);
  }
  fs.renameSync(manifestTemp, plan.manifestFile);
  return backup;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const args = process.argv.slice(2);
  if (args.length < 1 || args.length > 2 || (args[1] !== undefined && args[1] !== '--apply')) {
    throw Error('Usage: migrate-undici.mjs <owned-stage> [--apply]');
  }
  const plan = prepareUndiciMigration(args[0]);
  const backup = args[1] === '--apply' ? applyUndiciMigration(plan) : undefined;
  console.log(
    JSON.stringify({
      operation: args[1] === '--apply' ? 'legacy-undici-removed' : 'legacy-undici-verified',
      remainingAdapters: plan.remainingAdapters,
      restoredFiles: plan.restores.length,
      backup
    })
  );
}
