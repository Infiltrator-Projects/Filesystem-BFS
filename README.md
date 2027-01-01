# Filesystem-BFS

## Offline engineering handbook

The [UnixWare BFS handbook](docs/BFS.pdf) explores **Contiguous files and compaction**. Its 40 pages include a worked image, annotated source, field tables, I/O traces, recovery exercises and a linked index.

The lab pins the provider source at [545639d4cc04](https://github.com/Infiltrator-Projects/Filesystem-BFS/tree/545639d4cc0417e1f34a28b91c61acbce5334f68). It exercises the stated geometry. The project’s qualification limits still apply.

Save the original PDF and extract the attached `workshop.zip`. With the Linux development tools listed in the lab, run these commands from the checkout root using a fresh study directory.

```sh
mkdir study
pdfdetach -save 1 -o study/workshop.zip docs/BFS.pdf
cd study
unzip -q workshop.zip
sh run.sh
python3 construct.py empty
python3 construct.py example
cmp example.img specimen.img
```

The Python constructors use the recorded sector placements for this example. The separate compiled exercise calculates the layout through the formatter. Both work on new regular files without network access. See `START.txt` and `ORIGIN` in the attachment for prerequisites and source revisions.

## Mandatory original operating-system compatibility

**Modern implementation; original filesystem behaviour; complete native compatibility.** This is a binding engineering requirement for this provider, not a claim that qualification is already complete.

- The authoritative target is the original on-disk format and the original operating system(s) for each supported historical version and variant. Use original specifications, manuals, reference implementations and observed original-system behaviour; a modern driver or utility is an independent oracle, not a substitute for the original system.
- Media created or modified by the Common V2 provider must be recognised and usable by the original system, and original-system media must be usable by the provider. Verify bidirectional creation, reading, writing, modification, remounting and native checking/repair wherever applicable. For non-file formats, apply the equivalent native lifecycle and semantics.
- Preserve native signatures, structures, allocation rules, metadata, names, limits, feature flags, ordering, recovery semantics and variant boundaries. Implement every applicable original feature; do not invent unsupported features or silently substitute another format. Default to the original-compatible profile; later legitimate native variants must be explicitly selected where necessary.
- Better algorithms, caching, memory management, indexing, allocation and defragmentation are encouraged only when their externally observable behaviour and resulting media remain fully compatible. No private on-disk journals, reserved-field markers, proprietary extensions or modernised format semantics. Do not consume reserved space contrary to original rules.
- The production implementation remains the canonical Common V2 shared object; no kernel VFS/FUSE, external formatter or alternate production engine may substitute for it. External implementations may be used as independent test oracles only.
- Qualification must include original-system interoperability on genuine hardware or an authentic original OS running in emulation/virtualisation, including both media origins, native limits and variants, and applicable native recovery/maintenance. Record OS/version, geometry, exact source revision, operations, evidence and limitations. Modern-tool exchange, internal tests, packaging, and publication are separate evidence; none alone establishes original-system parity. Never weaken tests or report unsupported operations as successful.
- Treat any discovered incompatibility as a defect, even after a stable release. Keep implementation completion, original-system interoperability and release status distinct; explicitly record unverified scope and do not claim full compatibility before it is demonstrated.


Native SCO/UnixWare Boot File System Common V2 provider (not BeFS). The current source declares hosted and freestanding profiles and implements native file, handle, metadata, volume, allocation, formatting and defragmentation operations. Only native BFS structures are written. Ordinary metadata uses synchronous ordered writes and original compaction uses the four native recovery words; no private journal or migration code exists. Foreign padding remains opaque. Every mutation requires an exclusive durable host. Version 1.1.0 implements configurable native inode geometry, independent filesystem names and labels, deferred unlink, replacement rename, original compaction recovery and complete native-capacity operation. Independent Linux read/write exchange is a required release gate; original UnixWare runtime qualification is separate.

## Stable implementation status

**Release numbering.** Both the native installer and the portable Debian package use the same `VERSION`. Version 1.1.1 supersedes both the 1.0.0 reset and the earlier 1.1.0 package without changing the provider code.

Historical v1.1.0 qualification evidence follows. The exact v0.1.4 implementation at `33b88d44fa71db6e427c967e2d1664bdd7a24e0e` passed [qualification and publication run 46208115552](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46208115552). The stable v1.0.0 promotion retains the same C source, tests and Common V2 dependency (`5be5da90488d748a2375b2a850236724e3b4ca76`). Publication requires the same automated gates at the new version.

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

The provider source, operation masks and exact qualification workflow govern current capabilities. Historical material in the engineering manual is identified as such and does not override current-source status. The packaging script installs the PDF from `preview/Filesystem-BFS.pdf` and the provider at `/System/Libraries/Filesystems/BFS.so`. Release assets remain immutable; implementation completion does not itself establish test or release qualification.

Version 1.1.0 also implements two-stage growth relocation, adaptive inode geometry, native inode statistics, serialized append and validated incremental allocation accounting.

## v1.1.0 promotion evidence

The simplified implementation at `2fe502a0001cc9887dcff137f3ebe5eebee06c0a` passed [GitHub qualification 46211336733](https://github.com/Infiltrator-Projects/Filesystem-BFS/actions/runs/46211336733). Local Latitude 5550 tests passed portable, native, sanitizer, carrier build and independent Linux exchange (the earlier source commit `fd223ec`); the extended test commit passed 200,000 seeded operations and eight-thread concurrency with 16,000 mutation/read cycles and 1,000 distinct append records on both stable and candidate. Identical portable workload times were 32.53/32.80 seconds (stress) and 4.74/4.76 seconds (concurrent), respectively. These single-run timings do not demonstrate a throughput improvement. Creation/allocation reads fell from 22 to 18; 100 cached allocation queries needed no reads or heap allocations. The relocation plan structure shrank from 26,692 to 12,320 bytes; the largest observed planning allocation was 12,336 bytes. The shared global gate still causes heavy contention: 78,576,090 versus 76,524,596 BUSY retries in the comparative concurrent run. This pre-existing limitation is separate from simplification. No native disk-format or Common V2 ABI change. Original UnixWare runtime, physical power loss/sector tears and actual UEFI execution remain unverified. Publication requires qualification of the final merged revision.
