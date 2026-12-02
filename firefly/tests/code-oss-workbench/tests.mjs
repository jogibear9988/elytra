/** Exercise Code-OSS through its public extension API. */
import * as vscode from 'vscode';
import { getDefaultResultOrder } from 'node:dns';
import { readFile, writeFile, rename } from 'node:fs/promises';
import process from 'node:process';

function check(value, message) {
  if (!value) {
    throw Error(message);
  }
}

function shellQuote(value) {
  return "'" + value.replace(/'/g, "'\\''") + "'";
}

async function terminalWorkflow(config) {
  let terminal;
  let subscription;
  let timer;
  const deadline = new Promise((_, reject) => {
    timer = setTimeout(() => reject(Error('Owned terminal workflow timed out')), 30000);
  });

  const work = async () => {
    const closed = new Promise((done) => {
      subscription = vscode.window.onDidCloseTerminal((value) => {
        if (value === terminal) {
          done(value);
        }
      });
    });
    terminal = vscode.window.createTerminal({
      name: 'Owned terminal acceptance',
      shellPath: '/bin/bash',
      shellArgs: ['--noprofile', '--norc', '-i'],
      cwd: vscode.Uri.file(config.terminalWorkspace),
      env: { ENV: '/dev/null', BASH_ENV: '/dev/null', HISTFILE: '/dev/null' },
      isTransient: true
    });
    const pid = await terminal.processId;
    check(Number.isInteger(pid) && pid > 0, 'Real terminal shell PID');
    await writeFile(
      config.terminalReady + '.tmp',
      JSON.stringify({ schema: 1, nonce: config.nonce, pid }) + '\n',
      { flag: 'wx' }
    );
    await rename(config.terminalReady + '.tmp', config.terminalReady);
    let authenticated = false;
    for (let attempt = 0; attempt < 150; attempt++) {
      try {
        const gate = JSON.parse(await readFile(config.terminalGate, 'utf8'));
        check(
          gate.schema === 1 && gate.nonce === config.nonce && gate.pid === pid,
          'Terminal PID gate identity'
        );
        authenticated = true;
        break;
      } catch (error) {
        if (error.code !== 'ENOENT') {
          throw error;
        }
      }
      await new Promise((done) => setTimeout(done, 100));
    }
    check(authenticated, 'Native terminal ownership verified before commands');
    check(config.terminalText.endsWith('\n'), 'Owned terminal expected output');
    terminal.sendText(
      "printf '%s\\n' " +
        shellQuote(config.terminalText.slice(0, -1)) +
        ' > ' +
        shellQuote(config.terminalOutput) +
        '; exit 17',
      true
    );
    const ended = await closed;
    check(ended.exitStatus?.code === 17, 'Actual terminal close reports exit status 17');
    return pid;
  };

  try {
    return await Promise.race([work(), deadline]);
  } finally {
    clearTimeout(timer);
    subscription?.dispose();
    terminal?.dispose();
  }
}

async function workspaceTask(config) {
  const tasks = await vscode.tasks.fetchTasks();
  const task = tasks.find((candidate) => candidate.name === config.label);
  check(task?.execution instanceof vscode.ProcessExecution, 'Workspace process task discovered');

  let subscription;
  let timer;
  const completed = new Promise((resolve, reject) => {
    subscription = vscode.tasks.onDidEndTaskProcess((event) => {
      if (event.execution.task.name === task.name) {
        resolve(event.exitCode);
      }
    });
    timer = setTimeout(() => reject(Error('Workspace task did not report process exit')), 25000);
  });

  try {
    const [, exitCode] = await Promise.all([vscode.tasks.executeTask(task), completed]);
    check(exitCode === 19, 'Actual workspace process task exited with status 19');
    return exitCode;
  } finally {
    clearTimeout(timer);
    subscription.dispose();
  }
}

async function jsonLanguageWorkflow(config) {
  const extension = vscode.extensions.getExtension('vscode.json-language-features');
  check(
    extension?.extensionPath === config.extension,
    'Original desktop JSON extension discovered'
  );
  await extension.activate();

  const uri = vscode.Uri.file(config.document);
  const document = await vscode.workspace.openTextDocument(uri);
  check(
    document.languageId === 'json' && document.getText() === config.initial,
    'Original JSON document opened with its registered language'
  );
  const editor = await vscode.window.showTextDocument(document);
  check(editor.document === document, 'JSON document shown in the editor');

  async function waitForDiagnostics(matches, error) {
    const deadline = Date.now() + 20000;
    do {
      if (matches(vscode.languages.getDiagnostics(uri))) {
        return;
      }
      await new Promise((resolve) => setTimeout(resolve, 50));
    } while (Date.now() < deadline);
    throw Error(error);
  }

  await waitForDiagnostics(
    (diagnostics) =>
      diagnostics.some((diagnostic) => diagnostic.message.includes('Expected "number"')),
    'The JSON client did not publish the expected local schema diagnostic'
  );
  const edit = new vscode.WorkspaceEdit();
  edit.replace(
    uri,
    new vscode.Range(new vscode.Position(0, 0), document.positionAt(document.getText().length)),
    config.expected
  );
  check(await vscode.workspace.applyEdit(edit), 'JSON document edited');
  await waitForDiagnostics(
    (diagnostics) => diagnostics.length === 0,
    'The JSON client did not clear the corrected schema diagnostic'
  );
  const symbols = await vscode.commands.executeCommand('vscode.executeDocumentSymbolProvider', uri);
  check(
    symbols?.map((item) => item.name).join(',') === 'editorSymbol,repairedMarker',
    'Original JSON language server returned the document symbols'
  );
  check(await document.save(), 'Corrected JSON document saved');
}

async function workspaceChanges(config, document) {
  const { externalReady, externalText } = config.workspaceSwitch;
  const settings = vscode.workspace.getConfiguration('files', document.uri);
  check(
    settings.inspect('trimTrailingWhitespace').workspaceValue === false,
    'Initial workspace setting'
  );
  await settings.update('trimTrailingWhitespace', true, vscode.ConfigurationTarget.Workspace);
  check(
    vscode.workspace.getConfiguration('files', document.uri).inspect('trimTrailingWhitespace')
      .workspaceValue === true,
    'Workspace setting changed through the configuration service'
  );
  if (!externalReady) {
    return;
  }

  let subscription;
  let timer;
  const reloaded = new Promise((resolve, reject) => {
    subscription = vscode.workspace.onDidChangeTextDocument((event) => {
      if (event.document === document && document.getText() === externalText) {
        resolve();
      }
    });
    timer = setTimeout(
      () => reject(Error('The editor did not reload the external file change')),
      15000
    );
  });
  try {
    await writeFile(
      externalReady + '.tmp',
      JSON.stringify({ nonce: config.nonce, pid: process.pid }) + '\n',
      { flag: 'wx' }
    );
    await rename(externalReady + '.tmp', externalReady);
    await reloaded;
    check(!document.isDirty, 'Reloaded external contents stay saved');
  } finally {
    clearTimeout(timer);
    subscription?.dispose();
  }
}

export async function run() {
  const config = JSON.parse(await readFile(new URL('./acceptance.json', import.meta.url), 'utf8'));
  check(
    config.schema === 1 && typeof config.nonce === 'string' && config.nonce.length === 36,
    'Owned acceptance configuration'
  );
  const extension = vscode.extensions.getExtension('elytra-owned.workbench-acceptance');
  check(extension, 'Development extension discovered by the original scanner');
  const api = await extension.activate();
  check(extension.isActive && api.activations === 1, 'Genuine extension activation and export');
  check(
    api.extensionFormat === config.extensionFormat,
    'Requested extension module format activated'
  );
  if (config.extensionFormat === 'commonjs') {
    check(
      api.commands === vscode.commands,
      'CJS interceptor and ESM hook expose the same commands API'
    );
  }
  const reply = await vscode.commands.executeCommand('elytra.workbenchAcceptance', config.nonce);
  check(
    reply.nonce === config.nonce && reply.activations === 1 && reply.extensionId === extension.id,
    'Registered command crosses the actual API'
  );
  const dns = {
    resultOrder: getDefaultResultOrder(),
    startupFlag: process.execArgv.includes('--dns-result-order=ipv4first')
  };
  if (config.workspaceSwitch) {
    const { initialFolder, targetFolder, record } = config.workspaceSwitch;
    const folders = vscode.workspace.workspaceFolders;
    check(folders?.length === 1, 'Expected one opened workspace folder');
    const folder = folders[0].uri.fsPath;
    if (folder === initialFolder) {
      await writeFile(
        record,
        JSON.stringify({ nonce: config.nonce, pid: process.pid, dns }) + '\n',
        {
          flag: 'wx'
        }
      );
      await vscode.commands.executeCommand('vscode.openFolder', vscode.Uri.file(targetFolder), {
        forceReuseWindow: true,
        noRecentEntry: true
      });
      // The real transition must end this extension host and start the fixture
      // again in the target. A command reply alone proves no workspace change.
      await new Promise((_, reject) => {
        setTimeout(() => reject(Error('The original workspace was not replaced')), 30000);
      });
    }
    check(folder === targetFolder, 'The target folder became the active workspace');
    const matches = await vscode.workspace.findFiles(
      new vscode.RelativePattern(folders[0], 'owned-search/*.txt'),
      new vscode.RelativePattern(folders[0], 'owned-search/excluded.txt')
    );
    check(
      matches.length === 1 && matches[0].fsPath === config.workspaceSwitch.searchMatch,
      'Workspace file search includes the Unicode filename and excludes both controls'
    );
    const results = [];
    await vscode.workspace.findTextInFiles(
      { pattern: config.nonce },
      {
        include: new vscode.RelativePattern(folders[0], 'owned-search/*.txt'),
        exclude: 'owned-search/excluded.txt'
      },
      (result) => results.push(result)
    );
    check(
      results.length === 1 &&
        results[0].uri.fsPath === config.workspaceSwitch.searchMatch &&
        results[0].preview?.text.trim() === config.nonce,
      'Workspace text search returned the exact contents in the matching file'
    );
  }
  const uri = vscode.Uri.file(config.document);
  const document = await vscode.workspace.openTextDocument(uri);
  check(document.getText() === config.initial, 'Original owned file opened through workspace API');
  const editor = await vscode.window.showTextDocument(document, {
    preview: false,
    preserveFocus: true
  });
  check(editor.document === document, 'Actual editor owns the opened document');
  const edit = new vscode.WorkspaceEdit();
  edit.insert(uri, new vscode.Position(0, 0), config.prefix);
  check(await vscode.workspace.applyEdit(edit), 'WorkspaceEdit accepted');
  check(document.isDirty && document.getText() === config.expected, 'Real document model changed');
  check(await document.save(), 'Real editor document saved');
  check(
    !document.isDirty && document.getText() === config.expected,
    'Saved model remains coherent'
  );
  // This native read is useful within the host, but the Python parent separately
  // verifies physical bytes after shutdown; the result file alone is not a pass.
  check(
    (await readFile(config.document, 'utf8')) === config.expected,
    'Native extension-host file readback'
  );
  const result = {
    schema: 1,
    extensionFormat: config.extensionFormat,
    nonce: config.nonce,
    extensionId: extension.id,
    pid: process.pid,
    runtimeMite: typeof process.versions.mite === 'string',
    dns,
    activated: true,
    command: true,
    opened: true,
    editor: true,
    edited: true,
    saved: true
  };
  if (config.workspaceSwitch) {
    result.workspaceSwitched = true;
    result.workspaceSearch = true;
    await workspaceChanges(config, document);
    result.workspaceSettings = true;
    if (config.workspaceSwitch.externalReady) {
      result.workspaceReloaded = true;
    }
  }
  if (config.parentLiveness === true) {
    // Original CodeOSS also polls its main-process PID once per second. Keep
    // using the real API beyond those intervals instead of ending immediately.
    for (let round = 0; round < 3; round++) {
      await new Promise((done) => setTimeout(done, 1100));
      check(process.kill(process.ppid, 0) === true, 'Native extension parent still exists');
      const continued = await vscode.commands.executeCommand(
        'elytra.workbenchAcceptance',
        config.nonce
      );
      check(
        continued.nonce === config.nonce && continued.activations === 1,
        'Original extension API remains responsive after parent-watch interval'
      );
      const expected = config.workspaceSwitch?.externalText ?? config.expected;
      check(document.getText() === expected && !document.isDirty, 'Saved editor stays live');
    }
    result.parentLiveness = true;
  }
  if (config.terminal === true) {
    result.terminalPid = await terminalWorkflow(config);
    result.terminal = true;
  }
  if (config.task) {
    result.taskExitCode = await workspaceTask(config.task);
  }
  if (config.jsonLanguage) {
    await jsonLanguageWorkflow(config.jsonLanguage);
    result.jsonLanguage = true;
  }
  await writeFile(config.result + '.tmp', JSON.stringify(result) + '\n', {
    encoding: 'utf8',
    flag: 'wx'
  });
  await rename(config.result + '.tmp', config.result);
  process.stdout.write('ELYTRA_OWNED_WORKBENCH_EDIT_SAVE_OK\n');
  if (config.workspaceSwitch) {
    await vscode.commands.executeCommand('workbench.action.quit');
  }
}
