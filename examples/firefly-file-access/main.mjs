import { app, BrowserWindow } from 'firefly';
import { serveAssets } from '../electron/shared/assets.mjs';

const smoke = process.argv.includes('--smoke');
if (process.env.ELYTRA_EXAMPLE_PROFILE) {
  app.setPath('userData', process.env.ELYTRA_EXAMPLE_PROFILE);
}

app.on('window-all-closed', () => app.quit());

app
  .whenReady()
  .then(async () => {
    const { server, url } = await serveAssets(import.meta.url, 'firefly-file-access');

    app.once('quit', () => server.close());

    const window = new BrowserWindow({
      width: 820,
      height: 640,
      show: !smoke,
      webPreferences: { partition: 'file-access-example' }
    });
    await window.loadURL(url);
    if (!smoke) {
      return;
    }

    for (let attempt = 0; attempt < 200; ++attempt) {
      const title = window.webContents.getTitle();
      if (title === 'File System Access ready') {
        console.log('PASS File System Access editor startup');
        window.destroy();
        app.quit();
        return;
      }
      if (title === 'File System Access unavailable') {
        throw Error(title);
      }
      await new Promise((resolve) => setTimeout(resolve, 25));
    }
    throw Error('The editor did not initialize');
  })
  .catch((error) => {
    console.error(error.message);
    app.exit(1);
  });
