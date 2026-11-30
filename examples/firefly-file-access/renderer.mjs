const editor = document.querySelector('#editor');
const filename = document.querySelector('#filename');
const status = document.querySelector('#status');
const files = document.querySelector('#files');
const open = document.querySelector('#open');
const folder = document.querySelector('#folder');
const save = document.querySelector('#save');
const saveAs = document.querySelector('#save-as');

const textTypes = [{ description: 'Plain text', accept: { 'text/plain': ['.txt'] } }];
let currentFile;

function handleAction(button, action) {
  button.addEventListener('click', async () => {
    try {
      await action();
    } catch (error) {
      status.textContent = error.name === 'AbortError' ? 'Selection cancelled.' : error.message;
    }
  });
}

async function loadFile(handle) {
  const content = await (await handle.getFile()).text();
  currentFile = handle;
  filename.textContent = handle.name;
  editor.value = content;
  save.disabled = false;
  status.textContent = 'File opened.';
}

async function writeFile(handle) {
  const writer = await handle.createWritable();
  try {
    await writer.write(editor.value);
    await writer.close();
  } catch (error) {
    await writer.abort().catch(() => {});
    throw error;
  }

  currentFile = handle;
  filename.textContent = handle.name;
  save.disabled = false;
  status.textContent = 'File saved.';
}

if (
  !isSecureContext ||
  !['showOpenFilePicker', 'showSaveFilePicker', 'showDirectoryPicker'].every(
    (name) => typeof window[name] === 'function'
  )
) {
  for (const button of [open, folder, save, saveAs]) {
    button.disabled = true;
  }
  status.textContent = 'This renderer does not provide the File System Access pickers.';
  document.title = 'File System Access unavailable';
} else {
  handleAction(open, async () => {
    const [handle] = await showOpenFilePicker({ id: 'text-files', types: textTypes });
    await loadFile(handle);
  });

  handleAction(folder, async () => {
    const directory = await showDirectoryPicker({ id: 'text-files' });
    const list = document.createElement('ul');
    for await (const handle of directory.values()) {
      if (handle.kind !== 'file' || !handle.name.toLowerCase().endsWith('.txt')) {
        continue;
      }
      const item = document.createElement('li');
      const button = document.createElement('button');
      button.textContent = handle.name;

      handleAction(button, () => loadFile(handle));

      item.append(button);
      list.append(item);
    }
    files.replaceChildren(list);
    files.hidden = !list.childElementCount;
    status.textContent = files.hidden ? 'No text files in this folder.' : 'Choose a text file.';
  });

  handleAction(save, async () => {
    const handle = currentFile;
    if ((await handle.requestPermission({ mode: 'readwrite' })) !== 'granted') {
      status.textContent = 'Write permission was declined.';
      return;
    }
    await writeFile(handle);
  });

  handleAction(saveAs, async () => {
    const handle = await showSaveFilePicker({
      id: 'text-files',
      suggestedName: currentFile?.name ?? 'untitled.txt',
      types: textTypes
    });
    await writeFile(handle);
  });

  document.title = 'File System Access ready';
}
