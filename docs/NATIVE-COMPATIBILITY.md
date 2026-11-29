# Native format compatibility
Authority: SCO UnixWare fs_bfs(4), inode_bfs(4), fsck_bfs(1M) and the filesystem administration manual. Linux BFS and util-linux are independent interoperability references, not substitutes for SCO behaviour.

New formats use a standard clean superblock and zero padding. A verified clean legacy Infiltrator record is removed on an exclusive durable writable mount after full allocation validation. Read-only mounts never migrate. Temporary provider redo transactions are still used and restored to clean media; dirty proprietary states are **not** asserted to be recoverable by SCO fsck. The native four-word interrupted compaction protocol still requires implementation and independent qualification. Native metadata mode reads reconstruct type from vnode type and mask unrelated high bits.

The Common V2 engine is the sole provider. No kernel or external formatter is used in production. Independent test oracles may use other implementations on disposable images. No claim of original UnixWare interoperability is made without an actual round trip.
