# BFS Common V2 migration status

## Current source evidence

**Implementation complete — stable v1.0.0.** The programming phase is closed for the accepted native BFS scope; proceed to the next provider. The exact v0.1.4 implementation at `33b88d44fa71db6e427c967e2d1664bdd7a24e0e` passed [qualification and publication run 46208115552](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46208115552). The stable v1.0.0 promotion retains the same C source, tests and Common V2 dependency (`5be5da90488d748a2375b2a850236724e3b4ca76`). Publication requires the same automated gates at the new version.

Original SCO/UnixWare runtime round trips, physical power-loss/sector-tear endurance, sustained concurrency/fuzzing and consumer integration including actual BOOT/UEFI execution remain separate qualification activities. No claim is made that every interrupted multi-record mutation is recoverable by original fsck, or that in-place multi-sector overwrites are power-loss atomic. No additional native programming defect is identified in the accepted implementation scope.

Version 1.0.0 incorporates the native compatibility work. The current native source provides the native Common V2 CORE, HANDLES, METADATA, VOLUME, ALLOCATION, DEFRAG and FORMAT_PROFILE groups. It supports multiple mounted volumes; canonical file and directory handles; file creation, hard links, renames, deletion, offset I/O and resizing; native timestamps, mode, owner and group; independent volume label and filesystem name, resizing, checking, native recovery, trim and sync; configurable formatting; allocation reporting; and recoverable relocation/compaction. Mutations use native records only and preserve opaque reserved bytes. Native interrupted compaction recovery, automatic compaction and an independent bidirectional Linux interoperability gate supersede the previous proprietary journal design. Deferred unlink, replacement rename, timestamps, native name updates and the complete native capacity are implemented. The exact implementation revision `962a245` passed all current automated provider qualification profiles and the bidirectional Linux interoperability gate in run [46206385126](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46206385126). Original UnixWare runtime and physical/BOOT qualification remain outstanding. See [technical reference](docs/BFS-TECHNICAL-REFERENCE.md).

## Historical migration plan (preserved)


## Source and ownership

[Exact central source baseline](https://github.com/Infiltrator-Projects/Filesystems/tree/101026021d9088d80b7f0f472d9061f0e2c688a3/native/filesystems/bfs). The central Linux bfs.ko passed Debian 13 build and Linux 6.12 QEMU persistence (run 39921073843). A restricted historical BFS.so also exists centrally. Neither proves an independent V2 module. Extract and adapt the existing implementation; preserve original licensing, attribution and provenance. New project-authored code uses GPL-3.0-or-later. No source transferred by this documentation commit.

## Qualification plan

1. Enumerate supported on-disk variants, validate geometry and features; implement bounded CORE probe.
2. Provide CORE mount/stat/list/read and VOLUME query using native superblock, contiguous extents, inode and directory structures, allocation and relocation.
3. Test independent mkfs.bfs images, malformed extents, overlap and end-of-volume cases; compare independent payloads and unchanged-image hashes; inject malformed media and I/O faults.
4. Implement mutation, format, check/repair and DEFRAG map/plan/execute/verify/recover only with proven allocation, durability and interruption/recovery semantics. Unsupported operations must refuse before writing.
5. Qualify exact packaged Common V2 ABI, hosted and import-free freestanding profiles, then actual BOOT and kernel integration independently.

Historical status at the time of the original migration document: all independent stages were pending. This is superseded by the source evidence above.

The [design and qualification reference](docs/BFS.pdf) is available. Its historical design sections are retained alongside the current-source profile.

The new allocation intelligence includes two-stage growth relocation, truncate-triggered compaction, adaptive inode sizing, native inode accounting and serialized append. Mount-local allocation caching and precise post-publication deltas avoid redundant scans without weakening independent media checks.
