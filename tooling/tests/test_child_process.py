#!/usr/bin/env python3
"""Compare native process/pipe workflows using an independent Python child."""

import argparse
from contextlib import contextmanager
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


SOURCE = r"""
(async()=>{
const cp=require('node:child_process'),{spawn,ChildProcess}=cp,{once}=require('node:events'),{createHash}=require('node:crypto');
const python=PYTHON,cwd=CWD,own=OWN;
const ns=await import('node:child_process');
if(ns.spawn!==spawn||ns.ChildProcess!==ChildProcess||ns.default!==cp||require('child_process')!==cp)throw Error('Process module identity');
async function execute(command,args,options={},input){
 const child=spawn(command,args,options),events=[],out=[],err=[];
 if(!(child instanceof ChildProcess)||child.connected!==false||typeof child.kill!=='function'||child.ref()!==undefined||child.unref()!==undefined||child.ref()!==undefined)throw Error('Child identity');
 child.on('spawn',()=>events.push('spawn'));
 child.on('exit',(code,signal)=>events.push(['exit',code,signal]));
 let failure=null;child.on('error',error=>{failure={name:error.name,code:error.code,errno:error.errno,path:error.path,syscall:error.syscall,spawnargs:error.spawnargs};events.push('error')});
 if(child.stdout){child.stdout.on('error',error=>{throw error});if(input)child.stdout.pause();child.stdout.on('data',chunk=>out.push(chunk));if(input)setTimeout(()=>{if(out.length)throw Error('Paused output leaked data');child.stdout.resume()},20);}
 if(child.stderr){child.stderr.on('error',error=>{throw error});child.stderr.on('data',chunk=>err.push(chunk));}
 const closing=new Promise(resolve=>child.once('close',(code,signal)=>{events.push(['close',code,signal]);resolve([code,signal])}));
 if(child.stdin){
  child.stdin.on('error',error=>{if(error.code!=='EPIPE')throw error});
  if(input){
   child.stdin.cork();let complete;const written=new Promise((resolve,reject)=>complete=e=>e?reject(e):resolve());
   if(child.stdin.write(input,complete)!==false)throw Error('Expected buffered stdin pressure');
   const drained=once(child.stdin,'drain');child.stdin.uncork();await Promise.all([written,drained]);child.stdin.end();
  }else child.stdin.end();
 }
 const closed=await closing;
 return {events,closed,failure,out:Buffer.concat(out).toString('hex'),err:Buffer.concat(err).toString(),exitCode:child.exitCode,signalCode:child.signalCode,killed:child.killed,pid:typeof child.pid,stdio:child.stdio.map(stream=>stream===null),spawnfile:child.spawnfile===command,spawnargs:child.spawnargs.slice(1)};
}
const payload=Buffer.alloc(1024*1024+37);for(let i=0;i<payload.length;i++)payload[i]=i%251;
const code="import sys,os,json;data=sys.stdin.buffer.read();sys.stdout.buffer.write(data);sys.stderr.write(json.dumps({'args':sys.argv[1:],'cwd':os.getcwd(),'env':os.environ.get('MITE_CHILD_TOKEN')},ensure_ascii=False));sys.exit(7)";
const echo=await execute(python,['-c',code,'hello world','"quoted"','back\\slash\\','文🪲'],{cwd:new URL('file://'+URLCWD),env:{...process.env,MITE_CHILD_TOKEN:'é文🪲',MITE_CHILD_ABSENT:undefined}},payload);
if(echo.out!==payload.toString('hex'))throw Error('Pipe data corruption');
echo.out={length:payload.length,hash:createHash('sha256').update(Buffer.from(echo.out,'hex')).digest('hex')};echo.err=JSON.parse(echo.err);
const missing=await execute('mite-no-such-command-6a851',['arg']);
const badCwd=await execute(python,['-c','pass'],{cwd:cwd+'/missing'});
const stringCwd=await execute(python,['-c','import os;print(os.getcwd())'],{cwd});
const emptyCwd=await execute(python,['-c','pass'],{cwd:'',stdio:'ignore'});
const ignored=await execute(python,['-c','pass'],{stdio:'ignore'});
const inherited=await execute(python,['-c',"print('INHERITED')"],{stdio:'inherit'});
const argv0=await execute(own,['-e','console.log(process.argv0)'],{argv0:'custom argv0'});
const coerced=await execute(own,['-e','console.log(JSON.stringify(process.argv.slice(1)))',12,Symbol('s'),null]);
const killed=await new Promise((resolve,reject)=>{
 const child=spawn(python,['-c',"import sys,time;print('READY',flush=True);time.sleep(10)"]);
 child.on('error',reject);child.stdout.setEncoding('utf8');let ready='';
 child.stdout.on('data',text=>{ready+=text;if(ready.includes('READY')&&!child.killed){if(!child.kill('SIGTERM'))reject(Error('Kill failed'))}});
 child.on('close',(code,signal)=>resolve({code,signal,killed:child.killed,again:child.kill()}));
});
const timeout=await new Promise((resolve,reject)=>{
 const child=spawn(python,['-c','import time;time.sleep(10)'],{timeout:30});child.on('error',reject);
 child.on('close',(code,signal)=>resolve({code,signal,killed:child.killed}));
});
const stress=await Promise.all(Array.from({length:8},(_,i)=>execute(python,['-c',`import sys;sys.stdout.write('child-${i}')`])));
if(!stress.every((row,i)=>Buffer.from(row.out,'hex').toString()===`child-${i}`&&row.closed[0]===0&&row.events[0]==='spawn'))throw Error('Concurrent child isolation');
const unconsumed=await new Promise((resolve,reject)=>{
 const child=spawn(python,['-c',"print('unconsumed')"]);child.on('error',reject);child.on('close',(code,signal)=>resolve([code,signal]));
});
console.log(JSON.stringify({echo,missing,badCwd,stringCwd,emptyCwd,ignored,inherited,argv0,coerced,killed,timeout,stress:true,unconsumed}));
})().catch(error=>{console.error(error);process.exitCode=1});
"""


SYNC_SOURCE = r"""
import assert from 'node:assert/strict';
import cp, { spawn, spawnSync, execFileSync, execSync } from 'node:child_process';
const python = process.argv[2];
assert.equal(cp.spawnSync, spawnSync);
assert.equal(cp.execFileSync, execFileSync);
assert.equal(cp.execSync, execSync);

let later = false;
setImmediate(() => { later = true; });
const payload = Buffer.alloc(512 * 1024 + 7, 0x9b);
const wrapped = new Uint8Array(payload.length + 2);
wrapped.set(payload, 1);
const result = spawnSync(
  python,
  ['-c', "import sys;sys.stdout.buffer.write(b'Q'*200000);sys.stdout.flush();sys.stderr.buffer.write(sys.stdin.buffer.read());sys.exit(7)"],
  { input: new DataView(wrapped.buffer, 1, payload.length) }
);
assert.equal(later, false);
assert.equal(result.error, undefined);
assert.equal(result.status, 7);
assert.equal(result.signal, null);
assert.ok(result.pid > 0);
assert.strictEqual(result.stdout, result.output[1]);
assert.strictEqual(result.stderr, result.output[2]);
assert.deepEqual(result.stdout, Buffer.alloc(200000, 81));
assert.deepEqual(result.stderr, payload);
assert.equal(spawnSync(python, ['-c', 'pass'], { stdio: 'ignore' }).stdout, null);
assert.equal(spawnSync(python, ['-c', 'pass']).stdout.length, 0);

const missing = spawnSync('mite-no-such-sync-command-6a851', ['arg']);
assert.equal(missing.output, null);
assert.equal(missing.stdout, undefined);
assert.equal(missing.status, null);
assert.equal(missing.pid, 0);
assert.equal(missing.error.code, 'ENOENT');
assert.deepEqual(missing.error.spawnargs, ['arg']);

const timed = spawnSync(python, ['-c', 'import time;time.sleep(10)'], { timeout: 50 });
assert.equal(timed.error.code, 'ETIMEDOUT');
assert.equal(timed.signal, 'SIGTERM');
assert.equal(timed.status, null);
const over = spawnSync(python, ['-c', "import sys,time;sys.stdout.write('sample');sys.stdout.flush();time.sleep(10)"],
  { maxBuffer: 2, encoding: 'utf8' });
assert.equal(over.error.code, 'ENOBUFS');
assert.equal(over.stdout, 'sample');
assert.equal(over.signal, 'SIGTERM');

assert.equal(execFileSync(python,
  ['-c', 'import sys;sys.stdout.buffer.write(sys.stdin.buffer.read())'],
  { input: 'Grüße', encoding: 'utf8' }), 'Grüße');
assert.throws(() => execFileSync(python,
  ['-c', "import sys;sys.stderr.write('detail');sys.exit(5)"],
  { stdio: 'pipe', encoding: 'utf8' }),
  (error) => error.status === 5 && error.stderr === 'detail');
assert.equal(execSync('echo smoke', { encoding: 'utf8' }).trim(), 'smoke');
assert.equal(spawnSync('echo smoke', { shell: true, encoding: 'utf8' }).stdout.trim(), 'smoke');
const child = spawn(python, ['-c', 'pass']);
await new Promise((resolve, reject) => {
  child.once('error', reject);
  child.once('close', resolve);
});
assert.equal(later, true);
console.log('PASS synchronous child stdio, launch errors, timeout, bounds and loop isolation');
"""


@contextmanager
def child_directory():
    """Allow Windows orphan shutdown to release file locks without skipping cleanup."""
    directory = tempfile.mkdtemp(prefix="mite-child-")
    try:
        yield directory
    finally:
        deadline = time.monotonic() + 5
        while True:
            try:
                shutil.rmtree(directory)
                break
            except PermissionError:
                # Functional parent-exit/child-survival deadlines above are not
                # extended. This is bounded filesystem teardown after acceptance.
                if sys.platform != "win32" or time.monotonic() >= deadline:
                    raise
                time.sleep(0.05)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mite", required=True)
    parser.add_argument("--node", default=shutil.which("node"))
    args = parser.parse_args()
    if not args.node:
        parser.error("Node is required")
    fixtures = Path(__file__).resolve().parents[2] / "mite/tests/child-process"
    for name in ["stdin-shutdown.mjs", "shutdown-policy.mjs", "process-abort.mjs"]:
        results = [
            subprocess.run(
                [binary, str(fixtures / name), sys.executable],
                capture_output=True,
                text=True,
                timeout=15,
            )
            for binary in [args.node, str(Path(args.mite).resolve())]
        ]
        assert all(result.returncode == 0 and not result.stderr for result in results), results
        assert results[0].stdout == results[1].stdout, results
        print(results[1].stdout, end="", flush=True)
    with child_directory() as directory:
        root = Path(directory)
        work = root / "work é文🪲"
        work.mkdir()
        results = []
        for executable in [args.node, str(Path(args.mite).resolve())]:
            fixture = root / "child.cjs"
            source = (
                SOURCE.replace("PYTHON", json.dumps(sys.executable))
                .replace("URLCWD", json.dumps(work.as_uri()[7:]))
                .replace("CWD", json.dumps(str(work)))
                .replace("OWN", json.dumps(executable))
            )
            fixture.write_text(source, encoding="utf-8")
            result = subprocess.run(
                [executable, str(fixture)],
                capture_output=True,
                text=True,
                encoding="utf-8",
                timeout=30,
            )
            assert result.returncode == 0 and not result.stderr, result
            lines = result.stdout.splitlines()
            assert lines[:-1] == ["INHERITED"], lines[:-1]
            results.append(json.loads(lines[-1]))
        assert results[0] == results[1], {
            key: [results[0][key], results[1][key]]
            for key in results[0]
            if results[0][key] != results[1][key]
        }
        sync = root / "spawn-sync.mjs"
        sync.write_text(SYNC_SOURCE, encoding="utf-8")
        for exe in [args.node, args.mite]:
            result = subprocess.run(
                [exe, str(sync), sys.executable],
                capture_output=True,
                text=True,
                encoding="utf-8",
                timeout=20,
            )
            assert result.returncode == 0 and not result.stderr, result
            assert result.stdout == (
                "PASS synchronous child stdio, launch errors, timeout, bounds and loop isolation\n"
            ), result
        print(result.stdout.strip())
        fixture = root / "validate.cjs"
        cases = [
            "()",
            "('')",
            "(null)",
            "(42)",
            "('x\\0y')",
            "('x',['a\\0b'])",
            "('x',[],{cwd:42})",
            "('x',[],{cwd:'a\\0b'})",
            "('x',[],{env:{x:'a\\0b'}})",
            "('x',[],{detached:1})",
            "('x',[],{windowsHide:1})",
            "('x',[],{argv0:1})",
            "('x',[],{timeout:-1})",
            "('x',[],{timeout:'1'})",
            "('x',[],{timeout:NaN})",
            "('x',[],{timeout:null})",
            "('x',[Symbol()])",
            "('x',[],{env:{x:Symbol()}})",
        ]
        validation = "const {spawn}=require('node:child_process'),rows=[];function observe(fn){try{const child=fn();child.on('error',()=>{});rows.push('ACCEPTED')}catch(e){rows.push([e.name,e.code])}}\n"
        validation += "\n".join(f"observe(()=>spawn{case});" for case in cases)
        validation += "\nconsole.log(JSON.stringify(rows));"
        fixture.write_text(validation, encoding="utf-8")
        observations = []
        for exe in [args.node, args.mite]:
            result = subprocess.run(
                [exe, str(fixture)], capture_output=True, text=True, encoding="utf-8", timeout=10
            )
            assert result.returncode == 0 and not result.stderr, result
            observations.append(json.loads(result.stdout))
        assert observations[0] == observations[1], list(zip(cases, *observations))
        assert [i for i, row in enumerate(observations[0]) if row == "ACCEPTED"] == [15, 16], (
            observations
        )
        fixture.write_text(
            "const cp=require('child_process');for(const options of [{shell:true},{uid:0},{gid:0},{stdio:'ipc'},{stdio:['pipe','pipe','pipe','pipe']}]){let caught=false;try{cp.spawn('x',[],options)}catch(e){if(e.code!=='ERR_MITE_UNSUPPORTED_API')throw e;caught=true}if(!caught)throw Error('Unsupported process option accepted')}if(typeof cp.fork!=='function')throw Error('Missing fork');console.log('POLICY_OK');",
            encoding="utf-8",
        )
        result = subprocess.run(
            [args.mite, str(fixture)], capture_output=True, text=True, timeout=10
        )
        assert (
            result.returncode == 0 and not result.stderr and result.stdout.strip() == "POLICY_OK"
        ), result
        fixture.write_text(
            "require('child_process').spawn("
            + json.dumps(sys.executable)
            + ",['-c','pass'],{stdio:'ignore'}).on('exit',()=>{console.log('CHILD_EXIT');throw Error('child-exit-fatal')});",
            encoding="utf-8",
        )
        for exe in [args.node, args.mite]:
            result = subprocess.run([exe, str(fixture)], capture_output=True, text=True, timeout=10)
            assert (
                result.returncode == 1
                and result.stdout.strip() == "CHILD_EXIT"
                and "child-exit-fatal" in result.stderr
            ), result
        helper = root / "detached.py"
        shutil.copyfile(fixtures / "unref-marker.py", helper)

        def observe_parent(command, ack, expect_capture_leak=False):
            parent = subprocess.Popen(
                command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8"
            )
            deadline = time.monotonic() + 3
            captured = False
            try:
                try:
                    parent.wait(timeout=max(0, deadline - time.monotonic()))
                except subprocess.TimeoutExpired as error:
                    raise AssertionError(
                        f"Unreferenced parent remains alive: {Path(command[0]).name}, pid={parent.pid}"
                    ) from error
                assert parent.returncode == 0, (command, parent.returncode)
                try:
                    stdout, stderr = parent.communicate(timeout=max(0, deadline - time.monotonic()))
                    captured = True
                except subprocess.TimeoutExpired as error:
                    if not expect_capture_leak:
                        raise AssertionError(
                            f"Parent exited, but descendant retains its capture pipes: {Path(command[0]).name}, status={parent.returncode}"
                        ) from error
                else:
                    assert not expect_capture_leak, (
                        "Inherited-stdio control unexpectedly closed capture before child exit"
                    )
            finally:
                ack.touch()  # Always release the independent child, including failed assertions.
                if parent.poll() is None:
                    parent.kill()
                if not captured:
                    stdout, stderr = parent.communicate(
                        timeout=5
                    )  # Cleanup, not extra acceptance time.
            assert stdout.strip() == "UNREF_DONE" and not stderr, (stdout, stderr)

        # Independent positive control: this Python parent really exits while
        # its child intentionally inherits the capture pipes. The harness must
        # detect the pipe hold, not mistake it for a live parent/keepalive bug.
        control_ack, control_marker = root / "ack-control", root / "marker-control"
        control = (
            "import subprocess;subprocess.Popen("
            + repr([sys.executable, str(helper), str(control_ack), str(control_marker)])
            + ");print('UNREF_DONE')"
        )
        observe_parent([sys.executable, "-c", control], control_ack, expect_capture_leak=True)
        assert control_marker.read_text() == "CHILD_SURVIVED", control_marker
        print("PASS capture-pipe inheritance control detects exited parent with living descendant")
        for index, exe in enumerate([args.node, args.mite]):
            ack, marker = root / f"ack-{index}", root / f"marker-{index}"
            fixture.write_text(
                "const child=require('child_process').spawn("
                + json.dumps(sys.executable)
                + ","
                + json.dumps([str(helper), str(ack), str(marker)])
                + ",{detached:true,stdio:'ignore'});child.on('error',e=>{throw e});child.unref();console.log('UNREF_DONE');",
                encoding="utf-8",
            )
            observe_parent([exe, str(fixture)], ack)
            deadline = time.monotonic() + 5
            while not marker.exists() and time.monotonic() < deadline:
                time.sleep(0.02)
            assert marker.read_text() == "CHILD_SURVIVED", marker
    print(
        "PASS native spawn: Unicode args/cwd/env, 1 MiB pipes, exit/close/error, ignore/inherit, argv0, kill/timeout, concurrent children, unconsumed output and module identity"
    )


if __name__ == "__main__":
    main()
