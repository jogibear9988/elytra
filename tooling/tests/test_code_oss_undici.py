#!/usr/bin/env python3
"""Exact undici metadata adaptation and real Node/Mite identity controls."""

import _support
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mite", type=Path, required=True)
    parser.add_argument("--dependencies", type=Path, required=True)
    args = parser.parse_args()
    node = shutil.which("node")
    with tempfile.TemporaryDirectory(prefix="elytra-undici-") as directory:
        work = Path(directory).resolve()
        script = r"""
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import { pathToFileURL } from 'node:url';
const [root, work, deps] = process.argv.slice(1);
const tool = (file) => pathToFileURL(path.join(root, 'tooling/code_oss', file));
const { planUndici, transformUndici, applyUndici } = await import(tool('undici.mjs'));
const { verifyPackageAdditions } = await import(tool('package-adaptations.mjs'));
const { prepareUndiciMigration, applyUndiciMigration, transformLegacyUndiciFeatures,
  transformLegacyUndiciWebIDL } = await import(tool('migrate-undici.mjs'));
const pin = JSON.parse(fs.readFileSync(path.join(root, 'vendor/undici/manifest.json')));
const fromPin = (name) => fs.readFileSync(path.join(root, 'vendor/undici', name));
const original = fromPin('lib/core/util.js');
const plan = planUndici(deps);
assert.throws(() => transformUndici(Buffer.concat([original, Buffer.from('\n')])));
assert.throws(() => transformUndici(plan.bytes));
const installedPath = (name) => 'node_modules/undici/' + name;
const stock = [
  {
    name: 'lib/util/runtime-features.js',
    transform: transformLegacyUndiciFeatures,
    outputSha256: '4457ffb401dab8a36bcffdba7ad325363fac9b41b171fd477fc164077dfcbe89'
  },
  {
    name: 'lib/web/webidl/index.js',
    transform: transformLegacyUndiciWebIDL,
    outputSha256: '6441dd566e44e1daac848ebeaac91ca20ccd3b63cd1ac3dff45a72307046b446'
  }
].map(({ name, transform, outputSha256 }) => {
  const bytes = fromPin(name);
  const oldBytes = transform(bytes);
  assert.throws(() => transform(Buffer.concat([bytes, Buffer.from('\n')])));
  assert.throws(() => transform(oldBytes));
  return {
    bytes, oldBytes,
    record: { path: installedPath(name), sourceSha256: pin.runtimeFiles.find(f => f.path === name).sha256, outputSha256 }
  };
});
function freshStage(name) {
  const stage = path.join(work, name);
  fs.mkdirSync(path.join(stage, 'node_modules'), { recursive: true });
  fs.cpSync(fs.realpathSync(path.join(deps, 'node_modules/undici')),
    path.join(stage, 'node_modules/undici'), { recursive: true });
  return stage;
}
function applyCurrent(stage) {
  const current = planUndici(stage);
  verifyPackageAdditions(stage, [], [{ plan: current }]);
  applyUndici(stage, current);
  assert.deepEqual(verifyPackageAdditions(stage, [current.record], [{ plan: current }]), []);
  for (const { bytes, record } of stock) {
    assert.ok(current.record.auditFiles.some(file => file.path === record.path));
    assert.deepEqual(fs.readFileSync(path.join(stage, record.path)), bytes);
  }
  assert.equal(current.record.additionalFiles, undefined);
  return current;
}
const stage = freshStage('stage');
const staged = applyCurrent(stage);
const stockFile = path.join(stage, stock[0].record.path);
fs.appendFileSync(stockFile, '\n// unaudited feature change');
assert.throws(() => verifyPackageAdditions(stage, [staged.record], [{ plan: staged }]));
fs.writeFileSync(stockFile, stock[0].bytes);

const others = Array.from({ length: 4 }, (_, index) => ({
  name: 'owned-sentinel-' + index, path: 'sentinel-' + index, outputSha256: pin.sourceSha256
}));
const manifest = {
  schema: 1, kind: 'diagnostic-source-tree', compiler: 'esbuild 0.25.12', inputs: [],
  sentinel: 'must remain byte identical'
};
const versions = [
  ['fbb6d56a91df533cb8c2e2d3a83aba66ec6ce33dbecdc22e263f02a75c41443a',
   'undefined-unused-node-version-metadata', []],
  ['c717eeb2234ea908169f01051a98213dfd8829043e910bb927ae9df6f85fb10a',
   'undefined-unused-node-version-metadata-and-native-optional-feature-query', [stock[0]]],
  ['67feb24790019995b26889d4cd47957d16804e31f270e2a609f7efe30606d43a',
   'undefined-node-metadata-native-optional-feature-query-and-ambient-messageport-trait', stock],
  ['2981caef2dec9698eec39776e6954270119221cdb8b878f58ebafd3297aeff59',
   'undefined-node-metadata-and-ambient-messageport-trait', [stock[1]]]
];
for (const [sha256, adaptation, extra] of versions) {
  const directory = freshStage('legacy-' + sha256.slice(0, 8));
  const { adaptation: _, condition, auditFiles, adapterSource, ...base } = plan.record;
  const changedPaths = new Set(extra.map(({ record }) => record.path));
  const legacy = { ...base, adaptation,
    ...(extra.length ? { additionalFiles: extra.map(({ record }) => record) } : {}), condition,
    auditFiles: auditFiles.filter(file => !changedPaths.has(file.path)),
    adapterSource: { ...adapterSource, sha256 }
  };
  fs.writeFileSync(path.join(directory, legacy.path), plan.bytes);
  for (const { oldBytes, record } of extra) fs.writeFileSync(path.join(directory, record.path), oldBytes);
  for (const record of others) fs.writeFileSync(path.join(directory, record.path), original);
  const metadata = path.join(directory, 'ELYTRA-COMPILE.json');
  fs.writeFileSync(metadata, JSON.stringify({ ...manifest, packageAdaptations: [...others, legacy] }, null, 2)+'\n');
  const utilFile = path.join(directory, legacy.path);
  fs.appendFileSync(utilFile, '\n');
  assert.throws(() => prepareUndiciMigration(directory));
  fs.writeFileSync(utilFile, plan.bytes);
  const migration = prepareUndiciMigration(directory);
  assert.equal(migration.restores.length, 1 + extra.length);
  applyUndiciMigration(migration);
  assert.deepEqual(fs.readFileSync(utilFile), original);
  assert.deepEqual(JSON.parse(fs.readFileSync(metadata)), { ...manifest, packageAdaptations: others });
  for (const { bytes, record } of stock) {
    assert.deepEqual(fs.readFileSync(path.join(directory, record.path)), bytes);
  }
  assert.throws(() => prepareUndiciMigration(directory));
  applyCurrent(directory);
}

const transformed=plan.bytes.toString();
const prefix=transformed.slice(transformed.indexOf('const __elytraMiteUndici'),transformed.indexOf('\nclass BodyAsyncIterable'));
fs.writeFileSync(path.join(work,'probe.mjs'),prefix+'\nexport {nodeMajor,nodeMinor};');
"""
        subprocess.run(
            [
                node,
                "--input-type=module",
                "-e",
                script,
                str(ROOT),
                str(work),
                str(args.dependencies.resolve()),
            ],
            check=True,
            cwd=ROOT,
            timeout=20,
        )
        fixture = work / "run.mjs"
        fixture.write_text("""
import assert from 'node:assert/strict';
import {createRequire,isBuiltin}from 'node:module';
const require=createRequire(import.meta.url);
const node=typeof process.versions.node==='string';
if(process.argv[2]==='conflict')process._vscodeLibJSUndiciStatus={};
let result,error;try{result=await import('./probe.mjs')}catch(e){error=e}
if(node){
 assert.equal(error,undefined);
 assert.deepEqual([result.nodeMajor,result.nodeMinor],process.versions.node.split('.',2).map(Number));
 if(process.argv[2]!=='conflict')assert.equal(process._vscodeLibJSUndiciStatus,undefined);
}else if(process.argv[2]==='conflict')assert.equal(error.code,'ERR_CODE_OSS_UNDICI_METADATA');
else{
 assert.equal(error,undefined);assert.equal(process.versions.node,undefined);
 assert.deepEqual([result.nodeMajor,result.nodeMinor],[undefined,undefined]);
 const d=Object.getOwnPropertyDescriptor(process,'_vscodeLibJSUndiciStatus');
 assert.equal(d.writable,false);assert.equal(d.configurable,false);assert.equal(d.enumerable,false);
 assert.equal(Object.isFrozen(d.value),true);assert.equal(d.value.available,false);
 assert.equal(d.value.feature,'node-version-metadata');
}
const featureStatus = process.argv[2] === 'feature-conflict' ? {} : undefined;
if (featureStatus) process._vscodeLibJSUndiciFeaturesStatus = featureStatus;
const features = require('./stage/node_modules/undici/lib/util/runtime-features.js').runtimeFeatures;
assert.equal(isBuiltin('node:worker_threads'), true);
assert.equal(typeof require('node:worker_threads').markAsUncloneable, 'function');
assert.equal(features.has('markAsUncloneable'), true);
features.clear();
assert.equal(features.has('markAsUncloneable'), true);
assert.equal(process._vscodeLibJSUndiciFeaturesStatus, featureStatus);
assert.equal(features.has('zstd'), typeof require('node:zlib').createZstdDecompress !== 'undefined');
console.log('PASS genuine runtime identity and undici metadata');
""")
        package_fixture = work / "package.mjs"
        package_fixture.write_text("""
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { MessagePort, markAsUncloneable, parentPort, Worker } from 'node:worker_threads';
const require = createRequire(import.meta.url);
const { webidl } = require('./stage/node_modules/undici/lib/web/webidl/index.js');
assert.equal(webidl.util.markAsUncloneable, markAsUncloneable);
const object = { text: 'real Undici WebIDL' };
webidl.util.markAsUncloneable(object);
assert.throws(() => structuredClone(object), { name: 'DataCloneError' });
const { Response } = require('./stage/node_modules/undici/lib/web/fetch/response.js');
const response = new Response('undici response body');
assert.equal(await response.text(), 'undici response body');
assert.throws(() => structuredClone(response), { name: 'DataCloneError' });
assert.equal(globalThis.MessagePort, MessagePort);
assert.equal(webidl.is.MessagePort({}), false);
if (parentPort) {
  parentPort.postMessage(webidl.is.MessagePort(parentPort));
} else {
  const worker = new Worker(new URL(import.meta.url));
  const exited = new Promise((resolve) => worker.once('exit', resolve));
  const result = await new Promise((resolve, reject) => {
    worker.once('message', resolve);
    worker.once('error', reject);
  });
  assert.equal(result, true);
  assert.equal(await exited, 0);
  console.log('PASS real Undici WebIDL marker, Worker MessagePort and Response body');
}
""")
        for binary in [node, str(args.mite.resolve())]:
            package_result = subprocess.run(
                [binary, str(package_fixture)], capture_output=True, text=True, timeout=15
            )
            assert package_result.returncode == 0 and not package_result.stderr, package_result
            assert (
                package_result.stdout.strip()
                == "PASS real Undici WebIDL marker, Worker MessagePort and Response body"
            )
            for mode in ["valid", "conflict", "feature-conflict"]:
                result = subprocess.run(
                    [binary, str(fixture), mode], capture_output=True, text=True, timeout=15
                )
                assert result.returncode == 0 and not result.stderr, result
    print("PASS pinned undici runtime inventory, drift/refreshed-stage refusal, Node/Mite metadata")


if __name__ == "__main__":
    main()
