# Filesystem-BFS

Native SCO/UnixWare Boot File System Common V2 provider (not BeFS). The current source declares hosted and freestanding profiles and implements native file, handle, metadata, volume, allocation, formatting and defragmentation operations. Only native BFS structures are written. Ordinary metadata uses synchronous ordered writes and original compaction uses the four native recovery words; no private journal or migration code exists. Foreign padding remains opaque. Every mutation requires an exclusive durable host. Version 1.0.0 implements configurable native inode geometry, independent filesystem names and labels, deferred unlink, replacement rename, original compaction recovery and complete native-capacity operation. Independent Linux read/write exchange is a required release gate; original UnixWare runtime qualification is separate.

## Stable implementation status

**Implementation complete — stable v1.0.0.** The exact v0.1.4 implementation at `33b88d44fa71db6e427c967e2d1664bdd7a24e0e` passed [qualification and publication run 46208115552](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46208115552). The stable v1.0.0 promotion retains the same C source, tests and Common V2 dependency (`5be5da90488d748a2375b2a850236724e3b4ca76`). Publication requires the same automated gates at the new version.

Original SCO/UnixWare runtime round trips, physical power-loss/sector-tear endurance, sustained concurrency/fuzzing and consumer integration including actual BOOT/UEFI execution remain separate qualification activities. No claim is made that every interrupted multi-record mutation is recoverable by original fsck, or that in-place multi-sector overwrites are power-loss atomic. No additional native programming defect is identified in the accepted implementation scope.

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

Version 1.0.0 also implements two-stage growth relocation, adaptive inode geometry, native inode statistics, serialized append and validated incremental allocation accounting.
