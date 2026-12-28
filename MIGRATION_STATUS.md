# OCFS2 Common V2 migration

## Single-slot offline operations

The standalone Common V2 module creates local 4 KiB OCFS2 media with a single slot and a native JBD2 journal. The writable profile requires 128 MiB through 2 GiB, 4 KiB aligned. The root contains the native lost+found directory and supports up to 20 regular files. File names use 1–63 printable ASCII bytes. File sizes are limited to 64 MiB with at most 64 runs. Writes require exclusive durable access. Allocation skips each native cluster group descriptor. Relocation requires spare room for the destination and any requested growth gap.

Create, write, rename, truncate, remove and relocation update the directory, inodes and allocator records together. Data use new blocks. The journal dirty flag, descriptor, commit record, home metadata, journal checkpoint and final clean flag provide restart boundaries. Recovery validates each target against the reconstructed layout before writing. Refuse unexpected transactions, multi-slot and clustered media, indexed directories, xattrs and refcount trees. The general read-only path also supports compatible foreign images with ordinary and inline files, extent trees, sparse data and a clean journal.

The [kernel interchange workflow](https://github.com/Infiltrator-Projects/Filesystem-OCFS2/actions/runs/52210924591) checks independent mkfs.ocfs2 images, mounts clean and interrupted disposable copies, compares file payloads and rejects fsck.ocfs2 repair prompts even on a zero exit status. The media job exercises the actual extracted package. The runtime has no external filesystem or C library backend. The reference manual describes the original reader baseline. General repair, unrestricted third-party updates, cluster operation and physical BOOT remain unqualified.

### Mounted volume lifetime

The provider copies the caller's size-versioned host descriptor and assigns each mount an opaque generation. An operation reserves its mount until its callback returns. A concurrent unmount or second operation on that mount returns `IFS_FS_BUSY`. Multiple read-only mounts may coexist. A writable session requires exclusive access. Unmount removes the generation before releasing native state, so a closed handle returns `IFS_FS_INVALID` even after a new mount reuses the same memory. The Common V2 regression holds a directory read inside a host I/O callback while a second thread queries and unmounts both volumes.
