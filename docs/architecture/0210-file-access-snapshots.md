# File-backed File System Access snapshots

`FileSystemFileHandle.getFile()` needs a stable byte sequence even when
the application or another process replaces the original. The browser
owns the selected capability and captures its current revision in a
private temporary file. Large native files can use copy-on-write cloning
on volumes that support it. On macOS the clone starts from an already
opened source descriptor, is made private and loses its temporary name
before delivery. On Linux the kernel clones contents into the existing
private staging descriptor. Other files use bounded copies. Each copy
step checks the source before and after reading, and a clone checks the
source version before publishing. Document or worker retirement drops
incomplete copies.
The platform removes the temporary name on POSIX and schedules removal
on Windows. Only a read descriptor crosses the authenticated IPC link.

LibWeb maps the completed snapshot read-only and reuses the C++ immutable
bytes holder for the Rust File's backing sequence. Blob slices keep a
range of that mapping. A byte stream owns its own range and advances
under backpressure. Cancelling the stream releases its share of the
mapping. Whole-content operations such as `arrayBuffer()` allocate their
result in JavaScript.

Bounded copies need temporary disk space proportional to their stored data.
A concurrent source change can reject a snapshot before publication.
The native macOS fixture checks snapshot isolation, read-only backing and
ownership. The browser fixture checks the File type, metadata, slices,
ordinary pulls and BYOB. Full browser execution and Linux and Windows
provider validation are tracked in [implementation progress](../PROGRESS.md).
