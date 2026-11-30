# BFS v1.1.0 simplification and promotion history

Stable base: v1.0.0, commit `73c980b59cacec6b017d2612db40e93679c985bb`. The original candidate was developed on `development/1.1.0-simplification`; the promoted version is now published on main.

## Release discipline

At this historical checkpoint the simplification was developed on a dedicated branch. Qualify the exact candidate through portable and aggressive native builds, freestanding ABI checks, sanitizers and independent bidirectional Linux interoperability. Keep the previous release immutable. The publication job runs exclusively on main; merging and changing the release version are separate promotion actions. Retain the existing qualification suite unchanged and add independent regressions for new mechanisms. The promotion commit updates VERSION and the packaged manual before the pull request is merged.

## Mechanisms removed

- Duplicate disjoint file-copy loops: one verified transfer accepts logical or allocated byte length. Native overlapping recovery retains its separate durability ordering.
- Duplicate six-byte filesystem-name and volume-label logic, timestamp conversion and memory-copy/zeroing loops.
- Separate indexed and handle directory enumeration; a short-lived block cursor also batches lookup and reusable-slot searches.
- Two indistinguishable pending session states; one recovery-required state prevents ordinary operations.
- Separate mount and repair sanity-word recovery sequences.
- Separate defragmentation instruction and expected-result arrays: one record per inode records both source and verified target. No-op entries are skipped during execution.
- Heap allocation and copying of a validated bitmap for each read-only allocation query under the operation gate. Read-only/nonexclusive mounts still scan real media; planner simulation owns a separate mutable map. Independent CHECK still reads the medium.
- Repeated physical inode extent address calculations.

## Measured and estimated resource changes

The original plan structure required 26,692 bytes on the supported native C layout; the consolidated record array requires 12,320 bytes, a 53.8% reduction. Resource tests measure the largest host allocation during planning, directory lookup reads, and allocation calls during cached queries. The previous target of 1,450–1,550 source lines was an engineering estimate, not an acceptance criterion: retaining explicit checks, comments and bounded ownership is more important than deleting lines. No supported operations, native on-disk structures, Common V2 callbacks or existing tests have been removed.

Original UnixWare execution, physical power loss/sector-tear endurance and actual BOOT/UEFI integration remain outside the verified automated scope.

## v1.1.0 promotion evidence

The simplified implementation at `2fe502a0001cc9887dcff137f3ebe5eebee06c0a` passed [GitHub qualification 46211336733](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46211336733). Local Latitude 5550 tests passed portable, native, sanitizer, carrier build and independent Linux exchange (the earlier source commit `fd223ec`); the extended test commit passed 200,000 seeded operations and eight-thread concurrency with 16,000 mutation/read cycles and 1,000 distinct append records on both stable and candidate. Identical portable workload times were 32.53/32.80 seconds (stress) and 4.74/4.76 seconds (concurrent), respectively. These single-run timings do not demonstrate a throughput improvement. Creation/allocation reads fell from 22 to 18; 100 cached allocation queries needed no reads or heap allocations. The relocation plan structure shrank from 26,692 to 12,320 bytes; the largest observed planning allocation was 12,336 bytes. The shared global gate still causes heavy contention: 78,576,090 versus 76,524,596 BUSY retries in the comparative concurrent run. This pre-existing limitation is separate from simplification. No native disk-format or Common V2 ABI change. Original UnixWare runtime, physical power loss/sector tears and actual UEFI execution remain unverified. Publication requires qualification of the final merged revision.
