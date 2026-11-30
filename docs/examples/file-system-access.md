# Local text editor

The [example](../../examples/firefly-file-access/main.mjs) is a Firefly app written
in ES modules. It uses the browser's File System Access API from a secure loopback
page. The renderer gets file and directory handles through the native chooser.

## Run the example

Build Firefly, then run this command from the repository root with your actual
build directory.

```sh
build/renderer/bin/firefly examples/firefly-file-access/main.mjs
```

1. Select **Open file** and choose a text file you can edit.
2. Change the text and select **Save**. Approve the write permission prompt.
3. Select **Save as** to create a copy through the save picker.
4. Select **Open folder** to list its text files, then pick one from the list.

Closing the window shuts down the example's loopback server and temporary
browsing session. Files you saved remain in the selected locations.
Cancelling a chooser keeps the current editor text. A save reports success after
the writable stream closes and publishes the changes.

Pass `--smoke` to check startup in a hidden window. A successful run prints
`PASS File System Access editor startup`. The smoke check verifies the secure
page and the three picker entry points. Use the steps above to exercise the
native dialogs. The example uses a temporary browsing session. For automated
runs, set `ELYTRA_EXAMPLE_PROFILE` to an absolute disposable profile directory.

See the [File System Access reference](../api/file-input.md) for platform status,
permissions, and filesystem limits.
