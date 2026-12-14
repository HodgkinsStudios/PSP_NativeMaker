# Generic extracted-disc and GE compatibility

## Disc paths and original sectors

The POSIX read-only disc mount indexes exact filenames, including case-variant entries. Exact spelling wins; case-folded lookup succeeds only when unambiguous. Distinct entries retain distinct extents. Existing synthetic-LBN behavior remains for trees with no sidecar.

An importer may write `.nativemaker-iso-layout.tsv` at the root of the extracted tree. ASCII header `NATIVEMAKER_ISO_EXTENTS_V1`, then one line per regular file: decimal original LBN, tab, decimal byte length, tab, exact relative path. LBN units are 2048 bytes. Use actual ISO directory-record extents, not sorted filenames. The bounded parser checks the complete indexed file set, exact paths, sizes, duplicate/overlapping or overflowing extents, and rejects malformed layouts at mount time. The sidecar is host-only and not exposed as a guest file. Raw file/module reads are supported within a single mapped extent; final sector padding is synthesized as zero. Shared/overlapping extents, multi-extent ISO files, disc metadata sectors, gaps and cross-file reads are not a full raw ISO implementation. The sidecar is structural metadata, not an authenticity or ownership certificate.

## GPIO

The firmware state owns the output latch per instance. `sceKernelSetGPO` sets the output bits and preserves the guest return register (void ABI). `sceKernelGetGPI` returns host-configurable 8-bit input switches, zero by default. No physical PSP debug port or hardware timing model is claimed.

## Software GE feedback

When a texture range overlaps an active color or depth target, flush pending drawing and decode a bounded immutable texture snapshot for the current draw. This keeps texture reads independent of writes within the draw. Feedback draws bypass decoded texture cache, batching, canonical EDRAM and GPU paths. The next draw obtains a fresh snapshot. This is a deterministic experimental approximation; PSP cache/coherency ordering is not yet verified on hardware.

Asset-free tests cover case variants, exact lookup and ambiguous fallback, original sector mappings and invalid manifests, raw reads, GPIO state/ABI and reference-vs-feedback texture rendering (uncompressed/indexed and DXT1/3/5), scheduler-driven pixel coverage and preserved invalid-state rejection. No title-specific address checks or game assets belong in these runtime changes.

## File status

`sceIoGetstat` returns the public 88-byte PSP status layout for regular files and directories, with 64-bit sizes, FAT-like attributes, and original or synthetic sector number for mounted UMD extents. Host ctime is used as an approximation of PSP creation time; atime and mtime are host values. Caller-owned private words are preserved except the UMD LBN word. Raw-sector pseudo-paths must stay within a single indexed extent. Invalid, missing, ejected, symlink and traversal paths fail without writing the guest result. Status for the volume root and special devices remains unsupported. The host sandbox and original-disc read-only behavior are unchanged. Asset-free tests compare directory and file metadata, raw sector reporting, permissions, error paths, and HLE dispatch.

## File mutation

The generic `IoFileMgrForUser` bindings for `sceIoRemove`, `sceIoRmdir` and `sceIoRename` operate inside writable mounted roots. Removal accepts regular files; rmdir requires an empty directory. Rename is restricted to the original parent directory and uses Linux `renameat2` with `RENAME_NOREPLACE` to avoid replacing existing entries. Unsupported hosts fail rather than silently weakening that guarantee. Invalid guest pointers, special files, symlink traversal, read-only mounts and cross-directory operations are rejected. Exact PSP error/timing equivalence is not established. Synthetic service fixtures exercise success and rejection paths.
