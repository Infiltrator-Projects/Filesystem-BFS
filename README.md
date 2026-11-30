# Filesystem-BFS

Native SCO/UnixWare Boot File System Common V2 provider (not BeFS). The current source declares hosted and freestanding profiles and implements native file, handle, metadata, volume, allocation, formatting and defragmentation operations. Only native BFS structures are written. Ordinary metadata uses synchronous ordered writes and original compaction uses the four native recovery words; no private journal or migration code exists. Foreign padding remains opaque. Every mutation requires an exclusive durable host. Version 1.1.0 implements configurable native inode geometry, independent filesystem names and labels, deferred unlink, replacement rename, original compaction recovery and complete native-capacity operation. Independent Linux read/write exchange is a required release gate; original UnixWare runtime qualification is separate.

## Stable implementation status

**Implementation complete — stable baseline normalized to v1.0.0.** The previous v1.1.0 implementation is retained in full; the new v1.0.0 release requires exact-revision qualification. Historical v1.1.0 qualification evidence follows. The exact v0.1.4 implementation at `33b88d44fa71db6e427c967e2d1664bdd7a24e0e` passed [qualification and publication run 46208115552](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46208115552). The stable v1.0.0 promotion retains the same C source, tests and Common V2 dependency (`5be5da90488d748a2375b2a850236724e3b4ca76`). Publication requires the same automated gates at the new version.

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

Version 1.1.0 also implements two-stage growth relocation, adaptive inode geometry, native inode statistics, serialized append and validated incremental allocation accounting.

## v1.1.0 promotion evidence

The simplified implementation at `2fe502a0001cc9887dcff137f3ebe5eebee06c0a` passed [GitHub qualification 46211336733](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46211336733). Local Latitude 5550 tests passed portable, native, sanitizer, carrier build and independent Linux exchange (the earlier source commit `fd223ec`); the extended test commit passed 200,000 seeded operations and eight-thread concurrency with 16,000 mutation/read cycles and 1,000 distinct append records on both stable and candidate. Identical portable workload times were 32.53/32.80 seconds (stress) and 4.74/4.76 seconds (concurrent), respectively. These single-run timings do not demonstrate a throughput improvement. Creation/allocation reads fell from 22 to 18; 100 cached allocation queries needed no reads or heap allocations. The relocation plan structure shrank from 26,692 to 12,320 bytes; the largest observed planning allocation was 12,336 bytes. The shared global gate still causes heavy contention: 78,576,090 versus 76,524,596 BUSY retries in the comparative concurrent run. This pre-existing limitation is separate from simplification. No native disk-format or Common V2 ABI change. Original UnixWare runtime, physical power loss/sector tears and actual UEFI execution remain unverified. Publication requires qualification of the final merged revision.
