/** Exercise a real Wasm guest calling a JavaScript import in owned WebContent. */
import { app, BrowserWindow } from 'firefly';
import { fileURLToPath } from 'node:url';

await app.whenReady();
const window = new BrowserWindow({ show: false });
try {
  await window.loadFile(fileURLToPath(new URL('./wasm-import.html', import.meta.url)));
  const deadline = performance.now() + 5000;
  let title = window.webContents.getTitle();
  while (
    !title.startsWith('WASM_IMPORT_ERROR') &&
    title !== 'WASM_IMPORT_OK' &&
    performance.now() < deadline
  ) {
    await new Promise((resolve) => setTimeout(resolve, 10));
    title = window.webContents.getTitle();
  }
  if (title !== 'WASM_IMPORT_OK') {
    throw Error(
      'Owned WebContent could not execute a Wasm guest with a JavaScript import: ' + title
    );
  }
  console.log('PASS native renderer WebAssembly guest and JavaScript import');
} catch (error) {
  console.error(error);
  app.exit(1);
} finally {
  window.destroy();
}
