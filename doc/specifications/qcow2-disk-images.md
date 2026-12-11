# QCOW2 hard disk images

86Box reads and writes QCOW2 images, QEMU's native disk format, as hard
disk images. This document describes what the backend does and how the
emulator uses it, where 86Box deliberately differs from QEMU, and what is
still left out.

The backend lives in `src/disk/`:

| File | Contents |
|---|---|
| `qcow2.c` | Host I/O, metadata caches, reference counts, cluster mapping, guest reads and writes, zeroing, discard, compressed writes, resizing |
| `qcow2_open.c` | Opening and closing, header extensions, backing files (QCOW2, raw, VHD), external data files, encryption set-up, creating images |
| `qcow2_meta.c` | Internal snapshots, reference count checks and repair, commit, relink |
| `qcow2_bitmap.c` | Persistent dirty bitmaps: keeping them up to date, managing them, resizing them |
| `qcow2_compact.c` | Compaction |
| `qcow2_crypto.c` | LUKS1 and the legacy AES method: AES, SHA-1/256/512, PBKDF2 |
| `qcow2_internal.h` | What the files share |

The interface is `src/include/86box/qcow2.h`; the image layer
(`src/disk/hdd_image.c`) connects it to the disk controllers and the user
interface.

The format reference is QEMU's
[`docs/interop/qcow2.rst`](https://gitlab.com/qemu-project/qemu/-/blob/master/docs/interop/qcow2.rst).
"The format" below means that document.

## Contents

- [Using QCOW2 images](#using-qcow2-images)
- [Behaviour](#behaviour)
  - [Compaction](#compaction)
- [Differences from QEMU](#differences-from-qemu)
- [Limits](#limits)
- [Tests](#tests)
- [Not implemented](#not-implemented)

## Using QCOW2 images

- **New disks.** Settings → Hard disks → New…, then *QCOW2 image (.qcow2)*
  or *Differencing QCOW2 image (.qcow2)*. The *Cluster size* row (4 KiB to
  2 MiB, 64 KiB by default) replaces the VHD block size, with two options
  beside it: *Preallocate metadata* allocates every mapping table at once;
  *Version 2* writes an image that QEMU older than 1.1 can read. A
  differencing image asks for its parent (QCOW2, VHD or raw) and takes its
  size from it.
- **Existing disks.** Settings → Hard disks → Existing… accepts `.qcow2`
  and `.qcow` files made by 86Box or `qemu-img`. If the image's parent is
  not where the image says, the dialog offers to locate it and rewrites the
  parent's name in the image.
- **Encrypted images** ask for their passphrase when the disk is loaded
  (three tries). The passphrase is never stored.
- **External data files** in the image's own directory are used silently;
  one anywhere else is used only after the user agrees, and the answer is
  remembered for that disk.
- **Safe writes.** A checkbox in the hard disk settings, shown for QCOW2
  disks, orders every allocating write on the host disk (see
  [Durability](#durability)).
- **Tooltips.** In the hard disk list, a QCOW2 file's tooltip gives its
  version, cluster size, reference count width, encryption, data file,
  snapshots, bitmaps and backing chain.
- **Media menu.** Each QCOW2 hard disk has an entry with:
  - *Snapshots…*: list, take, revert to and delete internal snapshots while
    the machine runs. Reverting asks for confirmation and hard resets the
    machine.
  - *Bitmaps…*: list, add, remove, enable, disable, clear and merge
    persistent dirty bitmaps (see [Bitmaps](#persistent-dirty-bitmaps)).
  - *Compact image…*: makes the image file as small as its contents allow,
    optionally compressing the data, with progress and a *Stop* button
    (see [Compaction](#compaction)).
  - *Merge into parent image…*: writes everything the disk holds into its
    parent and empties it (see [Commit](#commit)).
- **Configuration.** `hdd_NN_fn` names the image as before. New keys:
  `hdd_NN_safe_writes` (0 or 1) and `hdd_NN_qcow2_data_file` (a data file
  the user allowed). For an image with a backing file, 86Box records the
  resolved backing file in `hdd_NN_vhd_parent`, as for differencing VHDs,
  so that a deleted image is recreated empty on top of the same parent.

## Behaviour

### Recognition

An image is QCOW2 when its name ends in `.qcow2` or `.qcow` **and** it
starts with the QCOW2 signature (`QFI\xfb`). The signature alone never
decides. A guest can write anything into the first sector of a raw image,
including a QCOW2 header that names a host file such as `~/.ssh/id_rsa` as
backing file; if 86Box then opened that raw image as QCOW2, the guest
would read the host file at the next start (this was CVE-2008-2004 in
QEMU). A QCOW2 file named `.img` is therefore a raw image to 86Box.

Version 1 images (QEMU's old "qcow" format) share the signature and are
refused; `qemu-img convert -O qcow2` turns one into a QCOW2 image.

### Geometry and size

QCOW2 stores a virtual size in bytes and no geometry.

- Probing (the Existing… dialog) derives a geometry from the size with the
  same rules as for raw images (`calc_raw_chs()`).
- Loading keeps the configured geometry if it fits within the virtual
  size. If it is larger, the image is grown to match when it is writable
  and can be resized (see [Growing and shrinking](#growing-and-shrinking));
  otherwise the geometry is derived from the size.
- The emulator never shrinks images. A trailing partial sector of a size
  that is not a multiple of 512 is ignored.

### Opening

| Header condition | Result |
|---|---|
| Version other than 2 or 3 | Refused (unsupported) |
| `cluster_bits` below 9 | Refused (corrupt) |
| `cluster_bits` above 21 (2 MiB) | Refused (unsupported; QEMU's limit) |
| `crypt_method` 1 (AES) or 2 (LUKS) | Passphrase asked; refused without a correct one — [Encryption](#encryption) |
| `crypt_method` above 2 | Refused (unsupported) |
| Unknown incompatible feature bit (5–63) | Refused (unsupported) |
| External data file (incompatible bit 2) | Opened — [External data files](#external-data-files) |
| Extended L2 entries (incompatible bit 4) | Opened; clusters below 16 KiB are corrupt — [Subclusters](#subclusters) |
| Compression type other than 0 (deflate) or 1 (zstd) | Refused (unsupported) |
| Compression type bit (3) set with type 0, or clear with type 1 | Refused (corrupt) |
| Dirty bit (incompatible bit 0) | Repaired by a writable open; read-only opens read the image as it is — [Repair](#repair-of-stale-reference-counts) |
| Corrupt bit (incompatible bit 1) | Attached read-only |
| Autoclear bit 0 (bitmaps) | Kept, and the bitmaps maintained, when every bitmap is understood; otherwise cleared by a writable open — [Bitmaps](#persistent-dirty-bitmaps) |
| Autoclear bit 1 (raw external data) | Kept by writable opens |
| Other autoclear bits | Cleared by writable opens, as the format requires |
| Lazy refcounts (compatible bit 0) | Ignored: reference counts are always updated at once |
| L1 table too small for the virtual size, misaligned table offsets | Refused (corrupt) |
| L1 table above 32 MiB, refcount table above 8 MiB | Refused (too large; QEMU's limits) |
| Backing chain longer than 16 images (this includes loops) | Refused (backing file) |
| Backing file named `json:…` or with a `://` protocol | Refused (unsupported) |

The header length of version 3 images must be at least 104 bytes and at
most one cluster.

A disk whose image cannot be opened is detached with a message box naming
the reason. In the Existing… dialog a missing parent, a missing passphrase
and an unsupported image each get their own message.

### Reading

Each cluster of a request is mapped through the L1 and L2 tables. Without
subclusters a cluster is one unit; with them, each of its 32 subclusters
is classified separately and runs of the same kind are read together.

- *Unallocated*: read from the backing file; zeroes past its end or
  without one.
- *Zero*: zeroes, whether or not a host cluster is attached.
- *Allocated*: read from the host cluster (or the data file), decrypted if
  the image is encrypted. Runs of contiguous host clusters are read in one
  request. Data past the end of the host file reads as zeroes.
- *Compressed*: the extent is read and inflated (raw deflate) or decoded
  (zstd); the result must be exactly one cluster. The last decompressed
  cluster is cached.

### Writing

- A cluster whose reference count is 1 is written in place. Bit 63 of the
  L2 entry (`COPIED`) says so; when it is clear the reference count is
  read, and the flag is set if the count is 1.
- Any other cluster is replaced by a new one. A cluster shared with a
  snapshot is copied whole, keeping its other subclusters; an unallocated
  cluster gets only the subclusters the write touches; the touched
  subclusters are filled around the request from what they read as before
  (zeroes, backing file, old data). A compressed cluster is decompressed
  and stored whole, uncompressed. Then the old cluster's reference is
  dropped, or the compressed extent released.
- L2 tables are allocated when missing and copied when an internal
  snapshot shares them.
- Writes happen in the order *reference count increment → data → L2 entry
  → L1 entry → reference count decrement*. An interruption can leave a
  leak (a reference count higher than its references), never a mapped
  cluster with a count of 0.
- **Allocation** takes the lowest free clusters in the file, so space that
  copy-on-write, discard or snapshot deletion freed is reused; clusters
  freed during a request are not reused before the mapping that replaced
  them is written.
- A cluster whose reference count drops to 0 is punched out of the host
  file (Linux `fallocate`, macOS `F_PUNCHHOLE`, Windows
  `FSCTL_SET_ZERO_DATA` after marking the file sparse with
  `FSCTL_SET_SPARSE`), and a writable image is truncated at close to the
  end of its last used cluster. New images are created sparse on Windows,
  so that clusters they skip over take no space there either.
- A new **refcount block** that covers itself counts itself before it is
  linked into the refcount table; the **refcount table** grows into a new
  place at least 1.5 times its size, and the header switches to it only
  after it is written and flushed.

### Zeroing and discard

`qcow2_write_zeroes()` is reached through `hdd_image_zero()` by the
controllers' format commands:

- version 3, whole clusters: the zero flag (all zero bits with
  subclusters). An unshared host cluster stays attached for reuse; a
  shared one loses a reference; a compressed extent is released.
- with subclusters, whole subclusters inside a partial range get the zero
  bit; partial subclusters get zeroes written.
- version 2 images and raw external data files get zeroes written.
- ranges that already read as zeroes are left alone.

`qcow2_discard()` releases whole clusters (or subclusters) inside the
range: without a backing file they become unallocated; with one they
become zero clusters in version 3 and are left alone in version 2, which
cannot express "zero over a backing file". The emulated controllers do not
issue it yet ([Not implemented](#not-implemented)).

### Compressed clusters

`qcow2_write_compressed()` stores one whole cluster (or the last, partial
cluster of the image) compressed with deflate (4 KiB window, as QEMU) or
zstd, as the image's compression type says. Extents are packed byte by
byte after the previous one when they fit in the same host cluster; each
host cluster an extent touches holds one reference for it. Data that does
not shrink by at least a sector is stored normally. Images with an
external data file refuse compressed writes, as the format requires;
encrypted images store the cluster normally (see
[Differences from QEMU](#differences-from-qemu)). The emulator compresses
only when the user compacts an image ([Compaction](#compaction)).

### Growing and shrinking

- **Growing** extends the L1 table in place when its last cluster has room,
  otherwise writes a new one; size, L1 size and L1 offset change in one
  header write. The new space is zeroed so that neither data left in the
  last cluster by an earlier shrink nor a longer backing file shows
  through.
- **Shrinking** (`qcow2_shrink()`) discards the clusters past the new end,
  frees L2 tables that map nothing, updates the header and trims the file.
  The emulator never shrinks.
- Images with snapshots can be resized in version 3: first every snapshot
  is given its own recorded disk size (old snapshots had the image's size).
  Version 2 images with snapshots are not resized (as in QEMU).
- Persistent bitmaps follow the image, as in QEMU 5.0 and later: new
  granules are clear and granules past a smaller end are dropped. Images
  with bitmaps that 86Box does not understand are not resized.

### Internal snapshots

`qcow2_snapshot_count()`, `_get()`, `_create()`, `_revert()` and
`_delete()`. The snapshot table is parsed at open (at most 65536 snapshots
and 64 MiB, QEMU's limits); unknown extra data is kept when the table is
rewritten.

- **Take**: a copy of the active L1 table, one more reference for every L2
  table and host cluster it reaches, exact `COPIED` flags, then a new
  snapshot table at new clusters, switched in with one header write
  (bytes 60–71), then the old table freed. IDs count up from one more than
  the largest numeric ID, as in QEMU. Snapshots record no VM state, the
  disk size and an icount of −1 ("none"); QEMU writes 0 there, and both
  are accepted.
- **Revert**: references for the snapshot's tree, a new active L1 table
  with its entries, size, L1 size and offset in one header write, then the
  old active tree's references dropped and `COPIED` recomputed. The virtual
  size becomes the snapshot's, as in QEMU.
- **Delete**: the snapshot leaves the table first, then its references
  are dropped and its L1 table freed; deleting the last snapshot clears
  the header fields.
- Each operation runs under the dirty bit (version 3): reference counts and
  `COPIED` flags are separate writes, and an interrupted operation leaves
  a dirty image that the next writable open repairs instead of flags that
  disagree with the counts. Images with an external data file have no
  snapshots, as the format requires.

### Repair of stale reference counts

QEMU with `lazy_refcounts=on` postpones reference count updates and sets
the dirty bit while the image is open; if it dies, counts may be too low.
A writable open of a dirty image counts every reference from scratch — the
header, the active and snapshot L1 tables and everything they reach (an L2
table shared by two L1 tables gives its clusters two references, as QEMU
counts), the snapshot table, the refcount structures, bitmap directory,
tables and data, and the LUKS header — and compares. If the counts differ,
a fresh refcount table and blocks are written after the end of the file
and the header switched to them in one write; then `COPIED` flags are made
exact and the dirty bit cleared. Nothing but refcount structures and the
header is written before the rebuild is complete.

If the repair cannot be done (a count above the image's reference count
width, a bad pointer, more than 2^27 clusters, an I/O error) the image is
attached read-only. Read-only opens never repair.

`qcow2_check()` exposes the same count as a check, like `qemu-img check`,
reporting corruptions (counts too low, bad pointers, wrong `COPIED`) and
leaks; with `repair` it rebuilds the counts of a writable image.

### Corruption and failed writes

- A metadata violation found in a writable image (misaligned offsets,
  reserved bits, a count that would go below zero, a mapped cluster with a
  count of 0, an invalid subcluster bitmap) sets the corrupt bit, flushes,
  and makes the image read-only for the session. Errors in the guest's
  request, such as a range past the end, do not.
- A failed metadata or data write also makes the image read-only for the
  session, without marking it: an update may be half done, and reopening
  finds a consistent image with at most leaks.
- The image layer then makes the disk read-only and tells the user once,
  naming `qemu-img check -r all` as the remedy for corruption. A disk
  attached read-only because of the corrupt bit or a failed repair is
  announced at load.

### Durability

- `qcow2_flush()` hands buffered writes to the operating system;
  `qcow2_sync()` also waits until they reach stable storage (`fsync`,
  `F_FULLFSYNC` on macOS, `_commit` on Windows), for the data file too.
- `hdd_image_flush()` syncs any loaded image (QCOW2, VHD, raw). The guest's
  ATA FLUSH CACHE and FLUSH CACHE EXT and SCSI SYNCHRONIZE CACHE (10) and
  (16) call it and complete only afterwards; a failure is reported to the
  guest (ABRT, or MEDIUM ERROR / WRITE ERROR). Other formats keep their
  previous behaviour otherwise.
- **Safe writes** (`safe_writes` option, `hdd_NN_safe_writes`): syncs
  between the reference count increment and the data, and between the data
  and the mapping update, of every allocating write, and around refcount
  table and snapshot table switches, so that a host crash cannot reorder
  them. Rewriting allocated data needs no barrier.
- Writable images are synced at close.

### Persistent dirty bitmaps

**Keeping them up to date.** On a writable open with autoclear bit 0 set,
the bitmaps extension and directory are parsed. If every bitmap is
understood (dirty-tracking type, granularity 9–31 bits, known flags, extra
data only with `extra_data_compatible`, a table of the right size), each
enabled (`auto`) bitmap that is not `in_use` is loaded, marked `in_use`
and flushed before the first guest write. Writes, zeroing, discards and
snapshot reverts set the bits of the ranges they change; compaction sets
none, since the guest's data does not change. At close the changed bitmap
clusters are written in place (all-zero and all-one clusters use the
table's shorthand), the table is written before any cluster it no longer
names is freed, `in_use` is cleared and autoclear bit 0 stays set.
Disabled bitmaps and bitmaps already `in_use` are left alone.

If anything is not understood, the bitmaps are not maintained and the
writable open clears autoclear bit 0, as the format requires of a program
without bitmap support; QEMU then drops them and `qemu-img check` reports
their clusters as leaked.

**Managing them** (`qcow2_bitmap_count()`, `_get()`, `_add()`,
`_remove()`, `_enable()`, `_clear()`, `_merge()`, and the *Bitmaps…*
dialog), as `qemu-img bitmap` does:

- *Add*: a name (at most 1023 bytes, unique), a granularity (a power of
  two from 512 bytes to 2 GiB; the cluster size by default, as in QEMU),
  enabled or not. Adding the first bitmap creates the extension and sets
  autoclear bit 0.
- *Enable* and *disable*: an enabled bitmap records every write from then
  on; a disabled one is stored as it is.
- *Clear*: all bits off.
- *Merge*: the target gains the bits of the source; each source granule
  marks the bytes it covers, so granularities may differ.
- *Remove*: removing the last bitmap removes the extension and clears
  autoclear bit 0.

Each change writes the bitmaps it touches to fresh clusters and a new
directory, switches the header extension to it in one write of cluster 0,
and only then frees the old directory and tables; an interruption leaks at
most. Version 2 images have no bitmaps. Bitmaps left `in_use` by another
program, or not understood, can only be removed; while any are there,
nothing else can be changed.

### Backing files

- Formats: QCOW2, raw and VHD (QEMU's `vpc`), from the *backing file
  format* header extension or, without it, probed by signature. VHD
  parents are read through MiniVHD; their size is the footer's current
  size.
- Names are resolved against the image's directory. New differencing
  images store only the parent's file name when it is in the same
  directory, otherwise the full path. Parents with headers that QCOW2
  would read as data (HDI, NHD, HDX) are refused at creation.

#### Commit

`qcow2_commit()` writes every guest cluster the image maps (allocated,
zero or compressed subclusters) into the backing image, opened writable
for the purpose — QCOW2 (grown if smaller), raw, or VHD (which must be
large enough) — syncs it, then empties the image: a zeroed active L1
table first, then the references of what it reached. Snapshots keep their
own data. The disk keeps reading the same data; other images on top of the
same parent no longer do, which the media menu warns about.

#### Relink

`qcow2_set_backing()` opens the new backing file, then rewrites the
backing format extension and the backing file name in cluster 0 in one
write, keeping the other extensions. An image whose backing file is
missing can be opened for this with the `skip_backing` option; such a
handle refuses guest I/O that needs the backing file.

### External data files

The data file is named by the *external data file name* extension and
resolved against the image's directory. It is opened read-write only if it
lies directly in that directory or the caller allows it
(`allow_data_file` callback; the emulator asks the user and remembers the
answer in `hdd_NN_qcow2_data_file`). Guest data goes to the data file at
the offset in the L2 entry (offset 0 is valid with `COPIED`); new clusters
are mapped at their guest offset and are not reference counted. With the
raw external data bit, zeroing and discard write zeroes into the data file
(and punch holes) so that it stays a valid raw image, growing extends it,
and a backing file is refused. Snapshots and compressed clusters are
refused, as the format requires.

### Encryption

- **LUKS** (`crypt_method` 2): the LUKS1 header and key material are read
  from the area the *full disk encryption header pointer* extension names
  (at most 16 MiB). Each active key slot is tried: PBKDF2 with the slot's
  hash, decryption of the key material, anti-forensic merge, and the master
  key digest check. Supported: the AES cipher in XTS, CBC or ECB mode with
  plain, plain64 or ESSIV IVs, and SHA-1, SHA-256 or SHA-512 — QEMU's and
  cryptsetup's defaults (`aes-xts-plain64`, SHA-256) and the common
  alternatives. Data is encrypted per 512-byte sector with the host sector
  number as IV input. SHA-256 uses the x86 SHA instructions where the CPU
  has them: a default QEMU key slot (two seconds of PBKDF2 in QEMU) unlocks
  in about three.
- **Legacy AES** (`crypt_method` 1): AES-128-CBC keyed with the first 16
  bytes of the passphrase, plain64 IVs from the guest sector, as QEMU
  implements it (the format document says 256-bit keys; QEMU's code and
  images use 128). There is no key check, so a wrong passphrase yields
  garbage, as in QEMU. Kept for data recovery; QEMU's emulators refuse
  these images.
- Partial-sector writes are read, patched and re-encrypted. Metadata is
  never encrypted. Reading compressed clusters works as QEMU stores them
  (unencrypted).

### Creating

`qcow2_create()` lays out the header cluster, the refcount table, the
refcount blocks, the L1 table and, with metadata preallocation, every L2
table, sized together so that the refcount structures cover every metadata
cluster, themselves included. Options (`qcow2_create_params_t`): virtual
size or backing file, cluster size (512 bytes to 2 MiB), version 2 or 3,
metadata preallocation, subclusters (version 3, clusters of at least
16 KiB), zstd compression type (when built with zstd), and any reference
count width (16 bits in version 2). The header carries the backing format
extension and, in version 3, the feature name table when cluster 0 has
room.

### Compaction

`qcow2_compact()` (and *Compact image…*) makes the image file as small as
its contents allow; the guest reads the same data before and after.

1. Clusters, or subclusters, whose data is all zeroes lose their host
   clusters and become unallocated (no backing file) or zero clusters
   (version 3 with a backing file); zero clusters that kept a host cluster
   lose it too. Compressed clusters that decompress to zeroes go the same
   way.
2. With the *compress* option, fully allocated clusters are stored
   compressed where that saves at least a sector. Not for encrypted images
   or images with an external data file.
3. The cluster at the end of the file moves into the lowest free cluster,
   again and again, until no free cluster is left below the end or the
   last cluster cannot move; then the file is truncated. Data clusters
   move (also those shared with snapshots: every L2 entry that names them
   is updated, and the reference count travels with them), as do L2
   tables (every L1 entry, active or snapshot, that names them), refcount
   blocks, the refcount table, the active and snapshot L1 tables, the
   snapshot table, and bitmaps (rewritten all together). Compressed
   extents, the header and the LUKS header stay. Data moved in a LUKS image
   is decrypted and encrypted again, since the IV is the host sector.

Passes 1 and 2 change only clusters whose L2 table and host cluster have a
single owner, so nothing is copied out of a snapshot. Leaked clusters are
reclaimed first (by rebuilding the reference counts), and corruption stops
compaction before it starts. Every move writes the copy, then the
references, then frees the original; the whole compaction runs under the
dirty bit, so that an interruption leaves an image the next writable open
repairs. The progress callback can stop it between steps; what was done
stays done and the image is consistent.

## Differences from QEMU

Checked against `qemu-img` and `qemu-io` 8.2.2.

| Behaviour | QEMU | 86Box | Why |
|---|---|---|---|
| Recognition | By signature | By extension and signature | A guest-written header must not name host files (CVE-2008-2004) |
| Relative data file names | Resolved against the current working directory | Resolved against the image's directory | Predictable; the same as backing files |
| Data files outside the image's directory | Followed silently | Need consent | A data file is written to |
| Dirty images | Repaired by writable opens | The same; snapshot operations also set the dirty bit while they run | An interruption must not leave `COPIED` disagreeing with counts |
| Growing after a shrink | Old data in the last cluster shows again | Zeroed | Space past the old end reads as zeroes |
| Compressed writes to encrypted images | Stored compressed and unencrypted | Stored normally, encrypted | Plaintext must not reach the file |
| Version 2 discard over a backing file | Ignored | Ignored | Same |
| Snapshots | With or without VM state | Disk only; VM state of QEMU snapshots ignored on revert | 86Box has no machine state to store |
| Reverting to a snapshot of an image with bitmaps | Refused ("Device has active dirty bitmaps"), even with disabled ones | Allowed; enabled bitmaps mark the whole disk | The format asks enabled bitmaps to reflect snapshot switches |
| Compaction | `qemu-img convert` into a new file | In place, keeping snapshots, bitmaps and encryption | No second copy of the disk is needed |

## Limits

| Limit | Value |
|---|---|
| Virtual size of images 86Box creates or grows | 127 GB (`HDD_MAX_IMAGE_BYTES`); larger images open |
| Cluster size | 512 bytes to 2 MiB; with subclusters at least 16 KiB |
| Reference count width | 1 to 64 bits |
| Backing chain | 16 images |
| Snapshots | 65536, table of at most 64 MiB |
| Bitmaps | 65535, directory of at most 64 MiB |
| LUKS header and key material | 16 MiB |
| Reference count repair | 2^27 clusters (8 TiB of file with 64 KiB clusters), 65535 references per cluster |
| Metadata cache | 16 L2 tables and 16 refcount blocks per open image, one cluster each |

## Tests

`hdd_image_tests` (`tests/disk/qcow2_test.cpp` and
`tests/disk/qcow2_features_test.cpp`) exercises the backend and the image
layer with real files: model-based random I/O, every feature above,
snapshot operations, bitmap changes, compactions and repairs with every
write failing in turn, and the
crypto primitives against published test vectors. When `qemu-img` (and,
for some tests, `qemu-io`) is installed at configure time, images written
by 86Box must pass `qemu-img check` with neither corruptions nor leaks and
read back identically through `qemu-img convert`, and images written by
QEMU must read back identically through 86Box. Without QEMU's tools those
checks are skipped. See `tests/disk/README.md`.

## Not implemented

- **Guest TRIM and UNMAP.** The controllers emulate neither ATA DATA SET
  MANAGEMENT nor SCSI UNMAP, so guests cannot release space.
  `hdd_image_discard()` is ready for them; a controller that adds them
  should claim deterministic zeroes after TRIM (IDENTIFY word 69 bits 14
  and 5) only for QCOW2 disks without a backing file or with version 3.
- **Other ciphers.** LUKS images using Twofish, Serpent, CAST5 or other
  non-AES ciphers, or the `benbi` and `lmk` IV generators, are refused.
- **Creating encrypted images or images with external data files.** Use
  `qemu-img create`; 86Box opens them.
- **Other backing formats.** VMDK, VHDX and other parents, and `json:` or
  protocol backing names, are refused; `qemu-img convert` the parent to
  QCOW2, VHD or raw.
- **Testing on Windows and macOS.** The tests ran on Linux. The Windows
  hole punching and sparse files compile with MinGW but have not run on
  Windows, and the macOS `F_PUNCHHOLE` path has not run at all.
  `FSCTL_SET_ZERO_DATA` frees space only on file systems with sparse
  files (NTFS, ReFS), and elsewhere just writes zeroes.
- **Version 1 (`.qcow`) images.**
- **Translations.** The new dialog strings go through `tr()` but have no
  translations yet.
