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

## v1.1.0 publication and promotion evidence

[Stable v1.1.0 is published](https://github.com/Infiltrator-Projects/Filesystem-BFS/releases/tag/v1.1.0) with portable amd64 DEB and source-first native RUN assets. Original hardware and physical-media qualification remain separate.

The simplified implementation at `2fe502a0001cc9887dcff137f3ebe5eebee06c0a` passed [GitHub qualification 46211336733](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46211336733). Local Latitude 5550 tests passed portable, native, sanitizer, carrier build and independent Linux exchange (the earlier source commit `fd223ec`); the extended test commit passed 200,000 seeded operations and eight-thread concurrency with 16,000 mutation/read cycles and 1,000 distinct append records on both stable and candidate. Identical portable workload times were 32.53/32.80 seconds (stress) and 4.74/4.76 seconds (concurrent), respectively. These single-run timings do not demonstrate a throughput improvement. Creation/allocation reads fell from 22 to 18; 100 cached allocation queries needed no reads or heap allocations. The relocation plan structure shrank from 26,692 to 12,320 bytes; the largest observed planning allocation was 12,336 bytes. The shared global gate still causes heavy contention: 78,576,090 versus 76,524,596 BUSY retries in the comparative concurrent run. This pre-existing limitation is separate from simplification. No native disk-format or Common V2 ABI change. Original UnixWare runtime, physical power loss/sector tears and actual UEFI execution remain unverified. Publication requires qualification of the final merged revision.
