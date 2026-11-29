# Filesystem-BFS

Native SCO/UnixWare Boot File System Common V2 provider (not BeFS). The current source declares hosted and freestanding profiles and implements native file, handle, metadata, volume, allocation, formatting and defragmentation operations. Only native BFS structures are written. Ordinary metadata uses synchronous ordered writes and original compaction uses the four native recovery words; no private journal or migration code exists. Foreign padding remains opaque. Every mutation requires an exclusive durable host. Version 0.1.4 implements configurable native inode geometry, independent filesystem names and labels, deferred unlink, replacement rename, original compaction recovery and complete native-capacity operation. Independent Linux read/write exchange is a required release gate; original UnixWare runtime qualification is separate.

## Documentation

- [Engineering manual (PDF)](docs/BFS.pdf)
- [Native format and interoperability](docs/NATIVE-COMPATIBILITY.md)
- [Technical reference (Markdown)](docs/BFS-TECHNICAL-REFERENCE.md)
- [PDF stream source](docs/BFS.pdfstreams) (plain text, not Apple Pages)
- [Original native design and historical migration requirements](native/filesystems/bfs/DESIGN.md)
- [Migration and current source status](MIGRATION_STATUS.md)
- [Project philosophy](docs/PHILOSOPHY.md)
- [Canonical Common V2](https://github.com/Infiltrator-Projects/Libraries)

The provider source, operation masks and exact qualification workflow govern current capabilities. Historical material in the engineering manual is identified as such and does not override current-source status. The packaging script installs the PDF from `preview/Filesystem-BFS.pdf` and the provider at `/System/Filesystems/BFS.so`. Release assets remain immutable; implementation completion does not itself establish test or release qualification.

Version 0.1.4 also implements two-stage growth relocation, adaptive inode geometry, native inode statistics, serialized append and validated incremental allocation accounting.
