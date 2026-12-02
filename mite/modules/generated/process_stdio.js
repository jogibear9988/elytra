/* Generated from mite/modules/core/process-stdio.mjs; edit the ESM source. */
(function () {
'use strict';
// mite/modules/core/process-stdio.mjs
function installProcessStdio(host, process) {
  const { Readable, Writable, fs, native } = host;
  function output(fd) {
    const stream = new Writable({
      autoDestroy: false,
      write(chunk, encoding, callback) {
        if (host.native) {
          host.native.write(fd, chunk, callback);
          return;
        }
        let offset = 0;
        function advance() {
          if (offset === chunk.byteLength) {
            callback();
            return;
          }
          fs.write(fd, chunk, offset, chunk.byteLength - offset, null, (error, count) => {
            if (error) {
              callback(error);
              return;
            }
            if (!Number.isInteger(count) || count <= 0 || count > chunk.byteLength - offset) {
              callback(
                Object.assign(new Error("Standard output write made no valid progress"), {
                  code: "EIO",
                  syscall: "write"
                })
              );
              return;
            }
            offset += count;
            advance();
          });
        }
        advance();
      },
      destroy(error, callback) {
        callback(error);
      }
    });
    Object.defineProperty(stream, "fd", { value: fd, enumerable: true });
    return stream;
  }
  function input() {
    const stream = new Readable({
      read() {
        if (host.worker) {
          this.push(null);
          return;
        }
        native.read((error, chunk) => {
          if (error) {
            this.destroy(error);
          } else {
            this.push(chunk);
          }
        });
      },
      destroy(error, callback) {
        if (!host.worker) {
          native.retireRead();
        }
        callback(error);
      }
    });
    if (!host.worker) {
      const pause = stream.pause;
      stream.pause = function pauseInput() {
        if (native.pauseRead()) {
          this._readableState.reading = false;
        }
        return pause.call(this);
      };
      Object.defineProperty(stream, "fd", { value: 0, enumerable: true });
      if (native.inputIsTTY) {
        stream.isTTY = true;
      }
    }
    return stream;
  }
  let stdin;
  Object.defineProperties(process, {
    stdout: { value: output(1), enumerable: true, configurable: true },
    stderr: { value: output(2), enumerable: true, configurable: true },
    stdin: {
      enumerable: true,
      configurable: true,
      get() {
        if (!native) {
          throw Object.assign(new Error("Standard input requires the native stdio host"), {
            code: "ERR_MITE_UNSUPPORTED_API"
          });
        }
        stdin ??= input();
        return stdin;
      }
    }
  });
}
return installProcessStdio;
})()
