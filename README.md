# Filesystem-OCFS2

## Offline engineering handbook

The [OCFS2 handbook](docs/OCFS2.pdf) explores **Cluster allocation and slot journals**. Its 37 pages include a worked image, annotated source, field tables, I/O traces, recovery exercises and a linked index.

The lab pins the provider source at [97636fcb4af7](https://github.com/Infiltrator-Projects/Filesystem-OCFS2/tree/97636fcb4af7efe8394814d30e3d793ec11ca0d9). It exercises the stated geometry. The project’s qualification limits still apply.

Save the original PDF and extract the attached `workshop.zip`. With the Linux development tools listed in the lab, run these commands from the checkout root using a fresh study directory.

```sh
mkdir study
pdfdetach -save 1 -o study/workshop.zip docs/OCFS2.pdf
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
- Qualification must include original-system interoperability on genuine hardware or an authentic original OS running in emulation/virtualisation, including both media origins, native limits and variants, and applicable native recovery/maintenance. Record OS/version, exact source revision, geometry, operations, evidence and limitations. Modern-tool exchange, internal tests, packaging, and publication are separate evidence; none alone establishes original-system parity. Never weaken tests or report unsupported operations as successful.
- Treat any discovered incompatibility as a defect, even after a stable release. Keep implementation completion, original-system interoperability and release status distinct; explicitly record unverified scope and do not claim full compatibility before it is demonstrated.


Read-only BOOT sessions can open a stable, clean image without requesting the writer’s exclusive lock. All updates still require exclusive access and durable writes. A shared read-only session does not coordinate with an external writer.

## Single-slot offline operations

The standalone Common V2 module creates local 4 KiB OCFS2 media with a single slot and a native JBD2 journal. The writable profile requires 128 MiB through 2 GiB, 4 KiB aligned. The root contains the native lost+found directory and packs directory entries by their actual encoded size. Printable ASCII names can occupy 255 bytes. Free clusters and the inline extent list determine file capacity. Writes can use disjoint regions on either side of cluster group descriptors. Writes require exclusive durable access. Allocation skips each native cluster group descriptor. Relocation requires spare room for the destination and any requested growth gap.

Create, write, rename, truncate, remove and relocation update the directory, inodes and allocator records together. Data use new blocks. The journal dirty flag, descriptor, commit record, home metadata, journal checkpoint and final clean flag provide restart boundaries. Recovery validates each target against the reconstructed layout before writing. Refuse unexpected transactions, multi-slot and clustered media, indexed directories, xattrs and refcount trees. The general read-only path also supports compatible foreign images with ordinary and inline files, extent trees, sparse data and a clean journal.

The [kernel interchange workflow](https://github.com/Infiltrator-Projects/Filesystem-OCFS2/actions/runs/52210924591) checks independent mkfs.ocfs2 images, mounts clean and interrupted disposable copies, compares file payloads and rejects fsck.ocfs2 repair prompts even on a zero exit status. The media job exercises the actual extracted package. The runtime has no external filesystem or C library backend. The reference manual describes the original reader baseline. General repair, unrestricted third-party updates, cluster operation and physical BOOT remain unqualified.

[Manual](docs/OCFS2.pdf) · [Technical reference](docs/OCFS2-TECHNICAL-REFERENCE.md) · [Migration status](MIGRATION_STATUS.md) · [Common V2](https://github.com/Infiltrator-Projects/Libraries)

[Development qualification 46132443151](https://github.com/Infiltrator-Projects/Filesystem-OCFS2/actions/runs/46132443151) passed the independently formatted baseline namespace mount. Release CI must also pass the new populated structural payload, malformed-media and package tests. Independent populated-media interoperability is still outstanding.
