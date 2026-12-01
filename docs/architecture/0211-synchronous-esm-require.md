# Synchronous CommonJS loading of ES modules

Mite uses the same canonical LibJS module records for import and require. The
CommonJS loader waits only for the synchronous result of the native static module
load. It checks the resulting graph before running any module body, then asks
LibJS to link and evaluate the graph. The loader keeps Promise jobs on the usual
event-loop checkpoint.

LibJS already records top-level await on each parsed cyclic module and owns the
module's live namespace. Those APIs are available in the pinned Rust runtime.
A narrow Rust adapter walks loaded module records and returns their status or
namespace to the C++ embedder. It uses the runtime linked into each host. In
standalone Mite the binding is part of the existing Rust aggregate. In Firefly
the checked build-time compiler driver adds the same adapter to the pinned
LibJS crate used by LibWeb. The build reuses the upstream source modules and
Cargo graph, and verifies the composed sources in Cargo's emitted dependencies.

Module resolution, error creation and CommonJS cache insertion remain in C++.
Mixed CommonJS and ESM evaluation cycles are rejected using active loader state.
For default imports, a short internal ESM facade adds the Node interop marker
and forwards live bindings to the already evaluated module. The private facade
request is valid only for a native-owned module record.

The public scope and runtime validation are described in [the module
reference](../api/module.md#synchronous-require-of-es-modules).
