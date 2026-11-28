# BFS: technical reference

Source implementation baseline: `1202d250b6fa071c812be67305bac30b10cafb40`.

## Historical scope and design rationale

The SCO/UnixWare Boot File System is a small, flat, contiguous-allocation disk filesystem for boot material. It is unrelated to the BeOS filesystem. Avoiding indirect blocks simplifies boot-time loading and reduces metadata traversal. The cost is constrained namespace capacity and external fragmentation: a large allocation may fail even when enough total free blocks exist. Internal file fragmentation is not an ordinary valid BFS state; relocation and compaction move whole files without breaking contiguity. Original media should be distinguished from the Infiltrator-specific journalled profile described later.

## Physical layout and volume bounds

BFS uses little-endian numeric fields, fixed 512-byte filesystem blocks, a superblock at byte zero, and a fixed array of 64-byte inode slots beginning at byte 512. The data region follows the inode table; the root directory is an ordinary allocated contiguous extent with inode number 2. Interpret all offsets relative to the partition. Validate the total declared length against the host length; do not round up partial final filesystem blocks or read unallocated bytes as data. A magic match alone does not establish that the inode table and root directory are valid. A host transfer unit may differ from the 512-byte on-disk unit: canonical Common V2 bounded byte I/O performs the necessary read-modify-write on a larger logical host sector while exclusive ownership and durable flush remain mandatory.

## Superblock field inventory

The 512-byte superblock contains 32-bit magic 0x1BADFACE at 0, first data byte at 4, inclusive final volume byte at 8, relocation source and destination indicators at 12 and 16, backup relocation indicators at 20 and 24, six-byte filesystem name at 28 and six-byte volume label at 34. Remaining bytes are reserved/padding in the original structure. Clean relocation indicators are all-ones values in the native layout. Compute volume bytes as final byte + 1 in wide arithmetic; inode slots as (data_start-512)/64; last inode number as slots+1. The independent implementation permits a partial inode-table block and rounds the data start up for block allocation; check exact profile before writing. Preserve reserved bytes on foreign media.

## Inode field inventory

A 64-byte inode: inode number (16-bit) at 0; unused 16-bit field at 2; start block (32-bit) at 4; inclusive last allocated block at 8; inclusive last data byte relative to the volume at 12; vnode type at 16; mode at 20; UID at 24; GID at 28; link count at 32; access, modification and change timestamps at 36, 40 and 44; reserved words at 48..63. Nonzero inode number must agree with its table slot. Root type is directory (2), regular files use type 1. Slot zero values mark unused entries. The offset of inode i is 512+64*(i-2). A zero start block identifies an empty file; the root cannot be empty.

## File length and exact address arithmetic

For a nonempty inode with start S, last block E and end byte L, allocated blocks are E-S+1, and logical length is L+1-512*S. Require S and E inside the data region, E>=S, and L within allocated range. A tightly allocated file has E=floor(L/512); a larger valid allocation is preallocated space and must remain owned by that inode. Relocation preserves every allocated block and its bytes, not merely visible data. File offset p maps to 512*S+p until EOF. Example: S=80, E=82, L=42395 yields 1436 bytes in three blocks; bytes after EOF are not file content. All arithmetic involving L+1 must use at least 64 bits because the end field can be 0xffffffff. Validate the entire inode and extent before reading even a single byte.

## Directory namespace and lookup

The flat root consists of 16-byte records: 16-bit inode number followed by a 14-byte name. Thirty-two entries fit in a block. A zero inode field denotes an unused slot. The name may fill its entire field without a terminating zero; use bounded native name comparison. Validate each reference against the inode table, reject duplicate visible names and incorrect root aliases, and verify the relationship between directory references and inode link counts. Dot and dot-dot refer to root; subdirectories and arbitrary special-file types are outside BFS's normal namespace. Do not treat names with embedded separators as nested paths. The native implementation's formatter supplies root directory storage for a bounded number of slots.

## Allocation, free space and fragmentation

There is no independent original persistent free-block bitmap. Enumerate allocated inodes, validate extents, reserve superblock/inode-table space, and mark each data run including root. Sort by physical start, reject overlap, and derive gaps and total free blocks. An allocation must find one sufficiently long unoccupied run. A file with contiguous logical and physical blocks has one extent even if the volume contains many holes. Report file extent count separately from free-space fragmentation. A useful volume metric includes largest free run, number of free runs and total free blocks. A map must describe actual ownership, not guessed fill based on file size alone.

## Original mutation and relocation model

Creation needs an unused inode and an unused directory slot. A zero-length file need not own blocks. Append can extend in place only if the succeeding blocks are free and representable. Otherwise allocate a contiguous destination, copy the existing payload, append, and update the inode's range and final byte; release the old range only after durable metadata publication. Deletion retires directory references before reclaiming storage; link counts and free-slot reuse must stay consistent. Historical relocation indicators are not a general-purpose write-ahead journal. Do not assume the Infiltrator journal below is part of SCO's original format or that original tools preserve it.

## Infiltrator BFS: current source profile

The provider exposes Common V2 CORE probe, mount, unmount, stat, directory enumeration, read, write, create, remove, rename and truncate; HANDLES file/directory open, create, positional I/O, resize, sync and iteration; METADATA get/set and hard-link creation; VOLUME query, label get/set, sync, resize, check, repair, trim and format; ALLOCATION map; DEFRAG map, plan, execute, verify, recover and release-plan; and a format-profile descriptor. Hosted and freestanding profiles are declared, multiple mounted volumes have independent generation-bound state, and canonical handles prevent final unlink while a file remains open. Original and provider-formatted BFS volumes are writable on an exclusive durable host. The provider preserves foreign superblock padding and uses the host's bounded byte-I/O helpers on logical sectors of 512 bytes or larger. Independent BOOT, physical-media, test and release qualification remain separate.

## Infiltrator BFS: native formatter

The current formatter uses 512 inode slots, a 16-block root extent and one mandatory additional data block. It reserves blocks 0 through 64 for metadata, then root blocks 65 through 80. Minimum volume size is 82*512 = 41984 bytes; recommended 2 MiB; maximum 4294967296 bytes (4 GiB). Label length is at most six bytes. It first invalidates the superblock, initializes inode and root regions, flushes, then publishes valid geometry and clean journal. The root contains dot and dot-dot. Unallocated payload need not be erased by a filesystem format; secure erasure is a separate operation. The exact native profile should be negotiated through Common V2 rather than hardcoded in a consumer.

## Infiltrator BFS: redo intent record

The provider redo payload is 224 bytes. Relative fields are: signature IFSBFS2 plus NUL at 0; data start block at 8; total blocks at 12; pending state at 16; inode number at 20; directory slot at 24; old inode at 28 (64 bytes); new inode at 92 (64); old directory entry at 156 (16); new entry at 172 (16); payload digest at 188 (8); operation kind at 196; old and new eight-byte superblock values at 200 and 208; and record checksum at 220. Kind zero is an inode/directory transaction, kind one changes the six-byte label, and kind two changes volume geometry. All numeric fields are little-endian and replay validates geometry, checksum and current old-or-new state. Provider-formatted media store the record at superblock offset 64. On clean foreign media the provider writes a temporary record to a proven-free data block and places only a recoverable locator in native relocation words; opaque reserved superblock padding is never overwritten. This is an Infiltrator recovery extension, not a normative UnixWare journal.

## Infiltrator BFS: durability and compaction

The implementation copies and flushes destination extents before committing the metadata intent; a pending record is replayed only on a writable durable host after validation. Its payload digest uses a 64-bit FNV-1a-style hash, not a cryptographic integrity guarantee. The planner orders every nonempty native extent, including a displaced root directory, by physical start; simulates exact ownership; preserves valid preallocation; and compacts without breaking contiguity. Overlapping destinations require safe staging. Growth policy 10 leaves ceil(blocks/10) adjacent free blocks, verified after execution; this is free-space layout, not file ownership or a persistent reservation promise. Execute rechecks source and destination, copies and reads back the complete allocation, flushes, commits the inode, and records movement. Verify checks final range, size, allocation and intended free reservation; independent payload comparisons remain part of later qualification.

## Implementation and qualification boundary

Common V2 is the independent provider's sole public interface: https://github.com/Infiltrator-Projects/Libraries/blob/main/docs/FILESYSTEM_COMMON_ABI_V2.md . Negotiate operation masks and media profiles; distinguish unsupported, corrupt, I/O and stale-handle results. Verify exclusive unmounted ownership, bounded host I/O and durable flush before mutations. Consumers use the same engine, not format-specific parsers. Hosted and freestanding binaries, relocation, Test Media, BOOT, kernel and packages require separate exact-source evidence. The repository README and qualification records establish current status.

## Interoperability and engineering acceptance

Original source references: Linux BFS disk layout https://codebrowser.dev/linux/linux/include/uapi/linux/bfs_fs.h.html ; independent reader https://github.com/torvalds/linux/tree/v6.12/fs/bfs ; util-linux mkfs.bfs. Test independently created foreign images, empty and full-width names, final 32-bit byte boundary, partial inode table, overlapping files, invalid root aliases, orphaned inodes, dirty foreign relocation state, fragmented free space, growth with and without adjacent capacity, exhausted inode and directory slots, stale plans, cancellation and every redo interruption. Compare payload bytes and raw-image hashes, exercise the temporary external redo path, and prove that foreign reserved padding is unchanged. Project workflow builds portable and native provider and packages preview/Filesystem-BFS.pdf; exact release and boot qualification must be checked separately.

Include relocation of the final allocated extent in those tests. The central historical BFS.so reader/overwrite source and Linux run 39921073843 are provenance only, not independent provider qualification.

Historical source: https://github.com/Infiltrator-Projects/Filesystems/blob/101026021d9088d80b7f0f472d9061f0e2c688a3/native/filesystems/bfs/module/bfs_module.c .
