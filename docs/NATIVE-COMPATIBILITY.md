# Native format compatibility
Authority: SCO UnixWare fs_bfs(4), inode_bfs(4), fsck_bfs(1M) and the filesystem administration manual. Linux BFS and util-linux are independent interoperability references, not substitutes for SCO behaviour.

New formats use a standard clean superblock and zero padding. No deployed private-format volumes exist; there is no legacy migration path. Clean foreign padding is treated as opaque. Temporary provider redo transactions are still used and restored to clean media; dirty proprietary states are **not** asserted to be recoverable by SCO fsck. Native downward compaction and interrupted-compaction recovery use the four original sanity words, including backup-only cursor recovery. The test suite constructs interrupted native states independently. Full original UnixWare execution is still required. Native metadata mode reads reconstruct type from vnode type and mask unrelated high bits.

The Common V2 engine is the sole provider. No kernel or external formatter is used in production. Independent test oracles may use other implementations on disposable images. No claim of original UnixWare interoperability is made without an actual round trip.

Historical protocol reference: https://github.com/calmsacibis995/uw7-src/blob/master/usr/src/common/cmd/fs.d/bfs/fsck.c and https://github.com/calmsacibis995/svr4-src/blob/main/uts/i386/fs/bfs/bfs_compact.c (behavioural reference only, no proprietary source copied).

The default native format now follows the historical mkfs root geometry: 16 blocks allocated but only two directory records initially visible, group 1, and at most 512 directory entries. The formatter and resize operation enforce the documented 128 MiB UnixWare limit. The 32-bit disk fields can encode larger foreign images; that is not a claim that original UnixWare supports such images. Historical mkfs source: https://github.com/calmsacibis995/uw7-src/blob/master/usr/src/common/cmd/fs.d/bfs/mkfs.c .
