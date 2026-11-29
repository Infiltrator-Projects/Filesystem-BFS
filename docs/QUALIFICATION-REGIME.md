# BFS independent qualification regime

The public Common V2 API is the sole filesystem interface under test. The previous suite remains a mandatory regression gate, not the sole basis for qualification. The independent test program is `tests/qualify_bfs.c`; `make check` runs it and the historical suite, on the exact portable and aggressive builds. The CI sanitizer gate uses a separate, nonshipping ASan/UBSan provider.

| Gate | Oracle / failure condition |
|---|---|
| ABI | Exact canonical export, advertised groups and masks; no shipping imports or dynamic dependencies |
| Model-based workload | 2,000 seeded create/write/truncate/remove operations, two independent volumes, 512 and 4096 byte logical sectors; compare all file bytes and sizes; remount regularly |
| Allocation | Independent native superblock, inode and directory decoding; detect overlaps and reference-count errors; compare provider allocation pages and free counts |
| Handles and metadata | Cross-volume/stale handles, deferred unlink, target replacement, owner/group/mode, timestamps, busy unmount, durable persistence |
| Crash matrix | Each observed write/flush failure point of overwrite, create, rename, hard link, truncate, unlink, label and resize, on each sector size; discard volatile bytes; check pre/post logical outcomes, allocation and integrity |
| Malformed media | Six independent structural corruptions; no mutation on rejected mount; read-only enforcement; read I/O failure |
| Native geometry and capacity | Explicit inode counts and six-byte native name, full 128 MiB file allocation, volume/inode/directory exhaustion, slot reuse, shrink/grow and remount |
| Native recovery | Four SCO cursor states, 28 native compaction fault points; ordinary mutation fault matrix; validated orphan reclamation |
| Interoperability | Independent Linux reads and writes images from both formatters; byte-for-byte comparison and subsequent validation; mandatory separate release gate |
| Regression | Existing format-boundary, native/foreign-media, defragmentation and relocation interruption tests remain mandatory |
| Instrumentation | ASan, UBSan, leak detection, fail-fast; never included in release artifacts |

No test may waive failure, substitute a kernel filesystem implementation for the provider, or infer success from an unexecuted test. The independent formatter in the existing workflow is a test oracle only.

Still separate from this automated scope: physical-device power-cut/tear and endurance trials; original UnixWare runtime execution; concurrent thread scheduling and sustained fuzzing; actual BOOT/UEFI execution and performance thresholds. The documented native formatter maximum is 128 MiB, not 4 GiB. This document specifies tests, not a claim that any run has passed.

The v0.1.4 qualification adds the two-stage growth case and fault matrix, native inode counts and serialized append, adaptive formatting, truncate-triggered compaction and exact host-read-count gates. Independent check must still detect corruption introduced into media after mount even when allocation queries use a validated cache.

## Stable release acceptance

The exact v0.1.4 implementation at `33b88d44fa71db6e427c967e2d1664bdd7a24e0e` passed [qualification and publication run 46208115552](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46208115552). The stable v1.0.0 promotion retains the same C source, tests and Common V2 dependency (`5be5da90488d748a2375b2a850236724e3b4ca76`). Publication requires the same automated gates at the new version.

The final v0.1.4 suite passed 2,000 seeded operations, 67 ordinary mutation interruption points, 28 native compaction interruption points and 116 two-stage growth interruption points; portable, aggressive and sanitizer profiles; 128 MiB capacity and exhaustion; and independent bidirectional Linux media exchange. One file creation and initial allocation with 512 inode slots required 22 host reads, and 100 cached allocation queries required no further media reads. Original SCO/UnixWare runtime round trips, physical power-loss/sector-tear endurance, sustained concurrency/fuzzing and consumer integration including actual BOOT/UEFI execution remain separate qualification activities. No claim is made that every interrupted multi-record mutation is recoverable by original fsck, or that in-place multi-sector overwrites are power-loss atomic. No additional native programming defect is identified in the accepted implementation scope.
