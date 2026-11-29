# BFS v1.1.0 simplification candidate

Stable base: v1.0.0, commit `73c980b59cacec6b017d2612db40e93679c985bb`. This work is on `development/1.1.0-simplification` only.

## Release discipline

After the first stable release, development takes place on dedicated branches. Qualify the exact candidate through portable and aggressive native builds, freestanding ABI checks, sanitizers and independent bidirectional Linux interoperability. Keep the previous release immutable. The publication job runs exclusively on main; merging and changing the release version are separate promotion actions. Retain the existing qualification suite unchanged and add independent regressions for new mechanisms. This branch retains the stable version file and packaged manual until promotion.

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
