# BFS independent qualification regime

The public Common V2 API is the sole filesystem interface under test. The previous suite remains a mandatory regression gate, not the sole basis for qualification. The independent test program is `tests/qualify_bfs.c`; `make check` runs it and the historical suite, on the exact portable and aggressive builds. The CI sanitizer gate uses a separate, nonshipping ASan/UBSan provider.

| Gate | Oracle / failure condition |
|---|---|
| ABI | Exact canonical export, advertised groups and masks; no shipping imports or dynamic dependencies |
| Model-based workload | 2,000 seeded create/write/truncate/remove operations, two independent volumes, 512 and 4096 byte logical sectors; compare all file bytes and sizes; remount regularly |
| Allocation | Independent native superblock, inode and directory decoding; detect overlaps and reference-count errors; compare provider allocation pages and free counts |
| Handles and metadata | Cross-volume and stale handle rejection; hard links, rename, owner/group/mode, busy unmount, durable persistence |
| Crash matrix | Each observed write/flush failure point of overwrite, create, rename, hard link, truncate, unlink, label and resize, on each sector size; discard volatile bytes; check pre/post logical outcomes, allocation and integrity |
| Malformed media | Six independent structural corruptions; no mutation on rejected mount; read-only enforcement; read I/O failure |
| Regression | Existing format-boundary, native/foreign-media, defragmentation and relocation interruption tests remain mandatory |
| Instrumentation | ASan, UBSan, leak detection, fail-fast; never included in release artifacts |

No test may waive failure, substitute a kernel filesystem implementation for the provider, or infer success from an unexecuted test. The independent formatter in the existing workflow is a test oracle only.

Still separate from this automated scope: physical-device power-cut/tear and endurance trials; full 4 GiB and inode/disk exhaustion campaigns; concurrent thread scheduling, fuzzing with a sustained corpus, writable foreign-media cross-implementation interoperability, actual BOOT/UEFI execution and performance thresholds. This document specifies tests, not a claim that any run has passed.
