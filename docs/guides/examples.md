# Runnable examples

Commands run from the repository root after a successful source build. Replace
build/dev/bin/mite with your actual executable location. Current native evidence is
macOS ARM64 for the desktop catalog and native macOS/Linux/Windows for the scoped
Mite runtime suites. [Current support](../status.md) lists exact evidence; it does
not claim all examples work on every host. Authored examples use modern ESM; CommonJS remains supported and
covered by dedicated compatibility fixtures. A runnable example does not establish full module/platform compatibility.

| Example | Command / prerequisite | What it demonstrates |
| --- | --- | --- |
| [Basic CLI](../../examples/mite-cli/hello.mjs) | `build/dev/bin/mite examples/mite-cli/hello.mjs world` | Script entry, console and arguments |
| [HMAC signatures](../../examples/mite-cli/hmac.mjs) | Set MITE_HMAC_KEY; pass message and optional hex signature | Native HMAC-SHA256 signing and fixed-size byte comparison |
| [Native hashing](../../examples/mite-cli/hash.mjs) | `build/dev/bin/mite examples/mite-cli/hash.mjs` | ESM imports and native hash state |
| [Modules](../../examples/mite-cli/modules.mjs) | `build/dev/bin/mite examples/mite-cli/modules.mjs` | ESM/JSON imports and timer-driven await |
| [File copy](../../examples/mite-cli/files.mjs) | Pass a destination that does not exist | Promise filesystem I/O and exclusive creation |
| [Streams](../../examples/mite-stream/pipeline.mjs) | `build/dev/bin/mite examples/mite-stream/pipeline.mjs` | In-memory pipeline; no filesystem stream claim |
| [Web/Node stream bridges](../../examples/mite-stream/web-bridge.mjs) | `build/dev/bin/mite examples/mite-stream/web-bridge.mjs` | Web source/sink with a native-host Node Transform; no GUI |
| [Fetch client](../../examples/mite-fetch/client.mjs) | `build/dev/bin/mite examples/mite-fetch/client.mjs https://example.com` | Incremental native HTTP/HTTPS; see [Fetch limits](../api/fetch.md) |
| [Multipart upload](../../examples/mite-fetch/multipart.mjs) | `build/dev/bin/mite examples/mite-fetch/multipart.mjs http://localhost:8080/upload` | Blob/File/FormData body with an explicit upload endpoint |
| [Decompression](../../examples/mite-compression/decompress.mjs) | `build/dev/bin/mite examples/mite-compression/decompress.mjs file.gz gzip` | Native Web Stream decoding; input file is explicitly read into memory |
| [TCP echo](../../examples/mite-tcp/echo.mjs) | Pass a port; connect with a TCP client | Native socket streams and loopback listening |
| [HTTP](../../examples/mite-http/server.mjs) | Pass a port; send requests with curl | JSON and streamed POST echo |
| [Random](../../examples/mite-cli/random.mjs) | `build/dev/bin/mite examples/mite-cli/random.mjs` | Native random bytes and UUIDv4 |
| [Hash](../../examples/mite-cli/hash.mjs) | Optional input filename | Native incremental hash and independent copy |
| [Native desktop](../../examples/firefly-hello-world/main.mjs) | Build Firefly, run `python3 tooling/build_hello.py`, then launch `build/firefly-hello-world/main.mjs` | Native window, file load, renderer PID and close/quit |
| [Local text editor](../examples/file-system-access.md) | `build/renderer/bin/firefly examples/firefly-file-access/main.mjs` | Native JavaScript file pickers, directory iteration, and writable streams |
| [Designer](../../examples/web-component-designer/README.md) | Build pinned demo with Node/npm as build tools | Actual app boot, document edit and Monaco through Firefly |

## Desktop feature catalog

The [desktop catalog](../examples/index.md) adds ESM source apps and individual
API guides for all 21 Electron example topics, plus quick-start and lifecycle.
Six narrow slices have shared native Firefly/Electron assertions. Seventeen
currently reject explicitly in Firefly because their desktop APIs/platforms are
missing. Those reference examples are migration and implementation material,
not claims that the feature works in Firefly.

The [test tooling](../../tooling/) adds Node/Electron differentials, independent
network peers and security-boundary fixtures. Test-only endpoints and compiled SDK
probes are not application APIs. [npm measurements](../compatibility/npm-packages-0.1.md)
record exact published package versions and the narrow workflows verified.

When adding an example, include its runtime/build prerequisites, a deterministic
success observation, cleanup/failure behavior and a verification command. Reference examples for unsupported APIs must have explicit preflight guards, a
status page and separate manual prerequisites; never count rejection as feature acceptance.

The [TCP cancellation example](../../examples/mite-tcp/cancellation.mjs) echoes over
a real connection, aborts the Socket and stops the Server through separate signals.
It also composes an unreferenced deadline; run it with `mite examples/mite-tcp/cancellation.mjs`.

The [HTTP cancellation example](../../examples/mite-http/cancellation.mjs) aborts an
incomplete response, handles both request/body errors, and closes its local server.
Run it with `mite examples/mite-http/cancellation.mjs`.

The [TLS client](../../examples/mite-tls/client.mjs) connects to a TLS echo peer.
Pass host, port, optional CA-file path and optional DNS servername. It verifies
peers by default; TLS server support in Mite remains unfinished.

The [HTTPS client](../../examples/mite-https/client.mjs) requests a URL through native
verified TLS. Pass an optional local CA file and servername for test endpoints.
