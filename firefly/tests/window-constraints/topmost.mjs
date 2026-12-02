/** Exercise the public native window hint with hidden windows. */
import { app, BrowserWindow } from 'firefly';
import assert from 'node:assert/strict';
import path from 'node:path';

app.setPath('userData', path.join(import.meta.dirname, 'config'));
const deadline = setTimeout(() => app.exit(1), 15000);

app
  .whenReady()
  .then(() => {
    const windows = [];
    try {
      function create(options = {}) {
        const window = new BrowserWindow({ show: false, width: 320, height: 220, ...options });
        windows.push(window);
        return window;
      }

      const size = (window) => window.getSize();

      const standard = create();
      const topmost = create({ alwaysOnTop: true });
      assert.equal(standard.isAlwaysOnTop(), false);
      assert.equal(topmost.isAlwaysOnTop(), true);
      const topmostChanges = [];

      topmost.on('always-on-top-changed', (_event, flag) => topmostChanges.push(flag));

      const originalTopmostSize = size(topmost);
      assert.equal(topmost.setAlwaysOnTop(false), undefined);
      assert.equal(topmost.isAlwaysOnTop(), false);
      topmost.setAlwaysOnTop(false);
      topmost.setAlwaysOnTop(true);
      assert.equal(topmost.isAlwaysOnTop(), true);
      assert.equal(topmost.isVisible(), false);
      assert.deepEqual(size(topmost), originalTopmostSize);
      if (process.versions.mite) {
        assert.deepEqual(topmostChanges, [false, true]);

        assert.throws(() => topmost.setAlwaysOnTop('true'), { code: 'ERR_INVALID_ARG_TYPE' });

        assert.throws(() => topmost.setAlwaysOnTop(true, 'screen-saver'), {
          code: 'ERR_FIREFLY_UNSUPPORTED_API'
        });
      }
      console.log('PASS public native always-on-top state, hidden visibility and preserved size');
    } finally {
      clearTimeout(deadline);
      for (const window of windows) {
        window.destroy();
      }
    }
    app.exit(0);
  })
  .catch((error) => {
    console.error(error);
    app.exit(1);
  });
