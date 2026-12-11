# QCOW2 hard disk images

86Box reads and writes QCOW2 images, QEMU's native disk format, as hard
disk images. This document describes what the backend
(`src/disk/qcow2.c`, interface in `src/include/86box/qcow2.h`) and its
integration in the image layer (`src/disk/hdd_image.c`) do, and specifies
the parts of the format that are not implemented, in enough detail to
implement them.

The format reference is QEMU's
[`docs/interop/qcow2.rst`](https://gitlab.com/qemu-project/qemu/-/blob/master/docs/interop/qcow2.rst).
"The format" below means that document; section names refer to it.

## Contents

- [Using QCOW2 images](#using-qcow2-images)
- [Behaviour of the implemented parts](#behaviour-of-the-implemented-parts)
- [Tests](#tests)
- [Not implemented: specifications](#not-implemented-specifications)
  - [What QEMU supports](#what-qemu-supports)
  1. [Repairing images with stale reference counts](#1-repairing-images-with-stale-reference-counts)
  2. [Marking images corrupt](#2-marking-images-corrupt)
  3. [Internal snapshot management](#3-internal-snapshot-management)
  4. [Extended L2 entries (subclusters)](#4-extended-l2-entries-subclusters)
  5. [External data files](#5-external-data-files)
  6. [Reusing free space, discard and shrinking](#6-reusing-free-space-discard-and-shrinking)
  7. [Durability: flushing to stable storage](#7-durability-flushing-to-stable-storage)
  8. [Persistent dirty bitmaps](#8-persistent-dirty-bitmaps)
  9. [Other backing formats and chain operations](#9-other-backing-formats-and-chain-operations)
  10. [Encryption](#10-encryption)
  11. [Creation options and image information](#11-creation-options-and-image-information)
  12. [Writing compressed clusters](#12-writing-compressed-clusters)

## Using QCOW2 images

- **New disks.** Settings → Hard disks → New…, then *QCOW2 image
  (.qcow2)* or *Differencing QCOW2 image (.qcow2)*. A differencing image
  asks for its parent, a QCOW2 or raw image, and takes its size from it.
  New images are version 3 with 64 KiB clusters, 16-bit reference counts,
  deflate as compression type and no preallocation.
- **Existing disks.** Settings → Hard disks → Existing… accepts `.qcow2`
  and `.qcow` files. Images made by `qemu-img` work whatever their
  cluster size (512 bytes to 2 MiB) or reference count width, compressed
  or not, with internal snapshots or backing files, except for the
  features listed under [Not implemented](#not-implemented-specifications).
- **Configuration.** Nothing new: `hdd_NN_fn` names the image. For an
  image with a backing file, 86Box records the resolved backing file in
  `hdd_NN_vhd_parent`, as it does for differencing VHDs, so that a deleted
  image is recreated empty on top of the same parent at the next start.

## Behaviour of the implemented parts

### Recognition

An image is QCOW2 when its name ends in `.qcow2` or `.qcow` **and** it
starts with the QCOW2 signature (`QFI\xfb`). The signature alone never
decides. A guest can write anything into the first sector of a raw image,
including a QCOW2 header that names a host file such as `~/.ssh/id_rsa`
as backing file; if 86Box then opened that raw image as QCOW2, the guest
would read the host file at the next start (this was CVE-2008-2004 in
QEMU). VHD and HDX images are already recognized by extension and
signature the same way. A QCOW2 file named `.img` is therefore a raw image
to 86Box.

Version 1 images (QEMU's old "qcow" format) share the signature and are
refused. QEMU still reads and writes them with its separate `qcow` driver;
`qemu-img convert -O qcow2` turns one into a QCOW2 image 86Box can use.

The format of a backing file comes from the *backing file format name*
header extension (`qcow2` or `raw`; others are refused). Without the
extension it is probed by signature, as QEMU used to do. Images created by
86Box always carry the extension.

### Geometry and size

QCOW2 stores a virtual size in bytes and no geometry.

- Probing (the Existing… dialog) derives a geometry from the size with the
  same rules as for raw images (`calc_raw_chs()`).
- Loading keeps the configured geometry if it fits within the virtual
  size. If it is larger, the image is grown to match (`qcow2_grow()`) when
  it is writable and has no internal snapshots; otherwise the geometry is
  derived from the size and written back to the configuration.
- Images are never shrunk. A trailing partial sector of a size that is not
  a multiple of 512 is ignored.

### Opening

| Header condition | Result |
|---|---|
| Version other than 2 or 3 | Refused (unsupported) |
| `cluster_bits` below 9 | Refused (corrupt) |
| `cluster_bits` above 21 (2 MiB) | Refused (unsupported; QEMU's limit) |
| `crypt_method` not 0 | Refused (unsupported) — [§10](#10-encryption) |
| Unknown incompatible feature bit (5–63) | Refused (unsupported) |
| External data file (incompatible bit 2) | Refused (unsupported) — [§5](#5-external-data-files) |
| Extended L2 entries (incompatible bit 4) | Refused (unsupported) — [§4](#4-extended-l2-entries-subclusters) |
| Compression type other than 0 (deflate) or 1 (zstd) | Refused (unsupported) |
| Compression type bit (3) set with type 0, or clear with type 1 | Refused (corrupt) |
| Dirty bit (incompatible bit 0) | Attached read-only — [§1](#1-repairing-images-with-stale-reference-counts) |
| Corrupt bit (incompatible bit 1) | Attached read-only |
| Autoclear bits | Cleared by a writable open, as the format requires. QEMU then drops any dirty bitmaps and reports their clusters as leaked — [§8](#8-persistent-dirty-bitmaps) |
| Lazy refcounts (compatible bit 0) | Ignored: reference counts are always updated at once, so the dirty bit is never set |
| L1 table too small for the virtual size, misaligned table offsets | Refused (corrupt) |
| L1 table above 32 MiB, refcount table above 8 MiB | Refused (too large; QEMU's limits) |
| Backing chain longer than 16 images (this includes loops) | Refused (backing file) |
| Backing file named `json:…` or with a `://` protocol | Refused (unsupported) |

The header length of version 3 images must be at least 104 bytes and at
most one cluster; that it is a multiple of 8 is not checked.

A disk whose image cannot be opened is detached with a message box; the
log names the exact reason. In the Existing… dialog the image is reported
as unsupported or unreadable.

### Reading

Each cluster of a request is mapped through the L1 and L2 tables:

- *Unallocated*: read from the backing file; zeroes past its end or
  without one.
- *Zero flag* set: zeroes, whether or not a host cluster is attached.
- *Standard*: read from the host cluster. Runs of contiguous host
  clusters are read in one request. Data past the end of the host file
  reads as zeroes, as from a sparse file.
- *Compressed*: the extent described by the entry is read and inflated
  (raw deflate) or decoded (zstd); the result must be exactly one cluster.
  The last decompressed cluster is cached.

Metadata that violates the format (misaligned offsets, reserved bits set,
the zero flag in a version 2 image, a compressed extent inside the header
cluster) fails the request with `QCOW2_ERR_CORRUPT`, which the guest sees
as a disk error. The image is not marked corrupt — [§2](#2-marking-images-corrupt).

### Writing

- A cluster whose reference count is 1 is written in place. Bit 63 of the
  L2 entry (`COPIED`) says so; when it is clear the reference count is
  read, and the flag is set if the count is 1.
- Any other cluster is replaced by a new one: the parts of the cluster
  outside the request are filled from the old contents (a cluster shared
  with a snapshot, a compressed cluster), the backing file, or zeroes; the
  L2 entry is pointed at the new cluster; then the old cluster's reference
  is dropped, or the compressed extent released (one reference from every
  host cluster it touches).
- L2 tables are treated the same way: allocated when missing, copied when
  an internal snapshot shares them (`COPIED` in the L1 entry, or the
  reference count).
- Writes happen in the order *reference count increment → data → L2 entry
  → L1 entry → reference count decrement of what was replaced*. An
  interrupted sequence can leave a cluster whose reference count is higher
  than its references (a leak, which `qemu-img check -r leaks` reclaims),
  but never a mapped cluster with a reference count of 0.
- **Allocation** is at or after the end of the file as it was when opened;
  clusters there whose reference count is not 0 are skipped. Clusters
  freed while the image is open are not reused — [§6](#6-reusing-free-space-discard-and-shrinking).
- A new **refcount block** that covers itself counts itself before it is
  linked into the refcount table; otherwise the block that covers it is
  updated first.
- **Refcount table growth**: the table is moved to the end of the file
  with at least 1.5 times its size and room to cover itself and the blocks
  it needs; the header is switched to it only after it and the reference
  counts of its own clusters are written and flushed; then the old table
  is freed.
- **Zeroing** (`qcow2_write_zeroes()`, reached through `hdd_image_zero()`
  by the controllers' format commands):
  - version 3, whole clusters: the zero flag. An allocated cluster with
    reference count 1 keeps its host cluster (`host | ZERO | COPIED`, a
    preallocated zero cluster); a shared cluster becomes a plain zero
    cluster and loses a reference; a compressed cluster becomes a plain
    zero cluster and its extent is released; an unallocated cluster over a
    backing file becomes a plain zero cluster.
  - partial clusters and version 2 images: zeroes are written.
  - ranges that already read as zeroes are left alone; without a backing
    file, a missing L2 table is skipped whole, so zeroing an empty disk
    costs nothing.
- **Growing** extends the L1 table in place when its last cluster has
  room; otherwise a new L1 table is written at the end of the file. The
  size, L1 size and L1 offset are then updated in one header write and
  the old table is freed. Images with internal snapshots are not grown —
  [§3](#3-internal-snapshot-management).
- The image layer flushes the stdio buffer after every request. There is
  no `fsync()` — [§7](#7-durability-flushing-to-stable-storage).

### Creating

`qcow2_create()` lays out the header cluster, the refcount table, the
refcount blocks and the L1 table, sized together so that the refcount
structures cover every metadata cluster, themselves included. The header
carries the backing file format extension (differencing images) and the
feature name table when the header cluster has room for it.

The backing file name is stored as given. The image layer passes only the
parent's file name when the parent is in the same directory as the new
image, so the pair can be moved together; otherwise the full path.
Parents with headers of their own (HDI, NHD, HDX, VHD) are refused at
creation: QCOW2 would read their headers as disk data.

### Limits

| Limit | Value |
|---|---|
| Virtual size of images 86Box creates or grows | 127 GB (`HDD_MAX_IMAGE_BYTES`); larger images open |
| Cluster size | 512 bytes to 2 MiB |
| Reference count width | 1 to 64 bits |
| Backing chain | 16 images |
| Metadata cache | 16 L2 tables and 16 refcount blocks per open image, one cluster each |

## Tests

`hdd_image_tests` (`tests/disk/qcow2_test.cpp`) exercises the backend and
the image layer with real files. When `qemu-img` (and, for one test,
`qemu-io`) is installed at configure time, images written by 86Box must
pass `qemu-img check` with neither corruptions nor leaks and read back
identically through `qemu-img convert`, and images written by QEMU must
read back identically through 86Box. Without QEMU's tools those checks are
skipped. See `tests/disk/README.md` for the list.

## Not implemented: specifications

Each item gives today's behaviour, requirements, a design, the tests that
should prove it and when it is done. They are ordered by value to 86Box
users. Items 1, 2, 6 and 7 make QCOW2 more robust for everyone; 3 is the
feature users are most likely to ask for; the rest matter mainly for
images shared with QEMU-based tooling.

Common rules for every item:

- Keep the write ordering of [Writing](#writing): an interruption may leak
  clusters but must never leave a mapped cluster with a reference count of
  0, or a reference count that is too low.
- Every structure written must pass `qemu-img check` without errors or
  leaks, and QEMU must read the same guest data as 86Box. (Images with
  dirty bitmaps are the one exception today; see [§8](#8-persistent-dirty-bitmaps).)
- New failure modes degrade to read-only access or a refused image with a
  message, never to a crash or silent data loss.
- Extend `tests/disk/qcow2_test.cpp`; tests that need QEMU's tools skip
  without them.

### What QEMU supports

Checked with `qemu-img` and `qemu-io` 8.2.2 (Ubuntu 24.04) on scratch
images; QEMU's system emulator was not run, so guest-side behaviour is
taken from the format document where noted.

| Item | QEMU | Observed |
|---|---|---|
| 1. Stale reference counts | Yes | A read-write open of an image left dirty (`qemu-io … -c 'sigraise 9'` with lazy refcounts) prints *Rebuilding refcount structure*, repairs it and clears the dirty bit. A read-only open reads the data and leaves the bit set. |
| 2. Corrupt bit | Yes | A misaligned L2 pointer fails the write with *Marking image as corrupt: L2 table offset … unaligned* and sets the bit; read-write opens are then refused (*Image is corrupt; cannot be opened read/write*). `qemu-img check -r all` clears the bit only when no errors remain; it cannot repair a misaligned table pointer. |
| 3. Internal snapshots | Yes | `qemu-img snapshot -c/-l/-a/-d`; IDs count up from 1. Version 3 images with snapshots can be grown and shrunk; version 2 ones cannot (*Can't resize a v2 image which has snapshots*). Reverting restores the snapshot's virtual size. Snapshots with VM state need the emulator. |
| 4. Subclusters | Yes | `-o extended_l2=on`, clusters of at least 16 KiB. A 512-byte write over a backing file allocates one 2 KiB subcluster (`qemu-img map`); compressed writes work in such images. |
| 5. External data files | Yes | `-o data_file=…,data_file_raw=on`: guest data at its own offset in the data file, zeroing writes zeroes there. Snapshots and compressed writes are refused (*Operation not supported*); raw mode with a backing file is refused at creation; an image whose data file name is missing needs a `data-file` option. Data file paths in other directories are accepted without asking. |
| 6. Free space, discard, shrinking | Yes | Clusters freed by a discard are reused (writing 4 MiB after discarding 4 MiB does not grow the file) and the discard punches holes. Over a backing file, discard leaves a zero cluster in version 3 and does nothing in version 2. `qemu-img resize --shrink` works. |
| 7. Flushing | Yes | Cache modes: with `-t writethrough` one 64 KiB write made 5 `fsync`/`fdatasync` calls; with the default `writeback` the image is synced on flush and close only. |
| 8. Dirty bitmaps | Yes | `qemu-img bitmap --add --enable`. After a program clears autoclear bit 0 (as 86Box does), QEMU warns *a program lacking bitmap support modified this file, so all bitmaps are now considered inconsistent*, drops the bitmaps on its next read-write open and `qemu-img check` reports their clusters as leaked (3 in the test; `check -r leaks` reclaims them). |
| 9. Other parents, commit, relink | Yes | VHD (`vpc`), VMDK and VHDX parents; `json:` backing names; `qemu-img commit` (which also empties the overlay); `qemu-img rebase -u`. |
| 10. Encryption | LUKS: yes. AES: tools only | LUKS images default to AES-256 in XTS mode with plain64 IVs and SHA-256, and a wrong passphrase is refused. `qemu-img` and `qemu-io` still create and write AES images; the format document says QEMU's emulators refuse them (not tested). |
| 11. Creation options | Yes | Cluster sizes 512 bytes to 2 MiB (4 MiB refused); `preallocation=metadata` also preallocates data clusters as zero clusters (sparse on disk); `compat=0.10`; any `refcount_bits`. The L1 table is capped at 32 MiB: 127 GiB with 512-byte clusters is accepted, 129 GiB refused. |
| 12. Compressed writes | Yes, whole clusters | `qemu-io -c 'write -c …'` and `qemu-img convert -c`; a compressed write of 512 bytes fails with *Invalid argument*. |

Not checked: QEMU's limits of 65536 snapshots and a 64 MiB snapshot table
(from its source), and guest TRIM in the emulator.

### 1. Repairing images with stale reference counts

**Today.** An image with the dirty bit (incompatible bit 0) is attached
read-only.

**Background.** QEMU with `lazy_refcounts=on` sets the dirty bit while the
image is open and postpones reference count updates. If QEMU dies, the bit
stays set and reference counts may be too low: a mapped data cluster can
have a reference count of 0, which 86Box's allocator would hand out again
and overwrite. The format says to "scan L1/L2 tables to repair refcounts
before accessing the image". `QemuDirtyImageIsAttachedReadOnly` makes such
an image with `qemu-io … -c 'sigraise 9'`; `qemu-img check` then reports
`ERROR cluster 5 refcount=0 reference=1`.

**Requirements.**

1. A writable open of an image with the dirty bit and without the corrupt
   bit rebuilds the reference counts, clears the dirty bit and attaches
   the image writable.
2. Nothing but refcount structures and the header is written before the
   rebuild is complete.
3. If the rebuild cannot be done (memory cap, a reference count that
   overflows `refcount_bits`, I/O error), the image stays read-only, as
   today, and the log says why.
4. Read-only opens do not repair.

**Design.** A new static `rebuild_refcounts(qcow2_t *q)` called from
`open_internal()` after the tables are loaded:

1. *Count references.* Allocate one counter per host cluster up to the
   end of the file (16-bit counters with saturation detection are enough
   for every real image; fail with requirement 3 above 2^16 − 1 or when
   the array would exceed 256 MiB, which is 2^27 clusters, i.e. 8 TiB of
   file with 64 KiB clusters). Add one reference for:
   - cluster 0 (the header);
   - every cluster of the active L1 table;
   - for the active L1 table and for the L1 table of every snapshot
     (see [§3](#3-internal-snapshot-management) for parsing the snapshot
     table): every L2 table it points to, once per L1 entry, and every
     host cluster its L2 entries point to, once per L1 table reaching the
     L2 table. Standard entries with a host offset count one; this
     includes zero entries that keep a host cluster. Compressed entries
     count one for every host cluster that
     `[offset & ~511, (offset & ~511) + sectors * 512)` touches. This is
     how QEMU counts: an L2 table shared by two L1 tables gives its data
     clusters two references;
   - every cluster of the snapshot table and of every snapshot's L1
     table;
   - every cluster of the refcount table and every refcount block it
     points to;
   - with the bitmaps extension present: the bitmap directory, every
     bitmap table and every allocated bitmap data cluster
     ([§8](#8-persistent-dirty-bitmaps));
   - with the encryption header extension (not reachable today, [§10](#10-encryption)):
     the encryption header clusters.
2. *Compare.* If every stored reference count equals the computed one,
   go to step 5.
3. *Write new reference counts.* Simplest correct scheme, as QEMU's
   `rebuild_refcount_structure()`: build a fresh refcount table and fresh
   blocks in memory from the computed counts, place them at the end of the
   file, add their own clusters to the counts, and repeat until the
   placement no longer changes (it converges after one or two rounds).
   Write blocks, then the table, flush, then update
   `refcount_table_offset` and `refcount_table_clusters` (bytes 48–59) in
   one header write and flush. The old structure's clusters are then free
   (their computed count is 0).
4. *Fix `COPIED`.* In the active L1 table and the L2 tables it reaches,
   set bit 63 exactly where the reference count is 1 (never for compressed
   entries), and clear it elsewhere. Write the changed entries.
5. Clear bit 0 of `incompatible_features`, flush, continue opening
   writable.

**Tests.**

- The `qemu-io` dirty image: opened writable, repaired, `qemu-img check`
  clean, the 0x5a sector intact, a new write does not land on cluster 5.
- Handmade cases: zero the reference count of a mapped data cluster, of
  an L2 table and of a refcount block, set the dirty bit, expect a clean
  repair. A snapshot image (`qemu-img snapshot -c`) with its counts zeroed
  must come back with shared clusters at 2.
- Overflow: a 1-bit refcount image with a cluster referenced twice is left
  read-only.
- Fault injection (see [§3](#3-internal-snapshot-management), *Tests*):
  stopping after any single write of the rebuild leaves an image that is
  still dirty or fully repaired, never worse.

**Done when** every test above passes and a lazy-refcount image left dirty
by QEMU becomes writable in 86Box with no data loss.

### 2. Marking images corrupt

**Today.** A metadata violation found during I/O fails the request, but
the image stays writable and unmarked.

**Background.** QEMU sets the corrupt bit (incompatible bit 1) when it
finds corruption in a writable image, so that later writes cannot spread
the damage, and then refuses read-write opens. `qemu-img check -r all`
clears the bit once its repair leaves no errors; some damage, such as a
misaligned table pointer, it cannot repair.

**Requirements.**

1. When a writable image returns `QCOW2_ERR_CORRUPT` from a metadata check
   (misaligned table or cluster offsets, reserved bits, reference count
   underflow, a mapped cluster with reference count 0, a compressed extent
   in the header cluster), set the corrupt bit in the header, flush, and
   make the image read-only for the rest of the session.
2. The image layer marks the disk read-only (`hdd_images[id].read_only`)
   and tells the user once, naming `qemu-img check -r all` as the remedy.
3. Errors in the guest's request (out of range) do not mark the image.

**Design.** A `mark_corrupt(qcow2_t *q, const char *what)` that sets bit 1
in `q->incompatible`, writes bytes 72–79, flushes, sets `q->read_only` and
`q->ro_reason |= QCOW2_RO_CORRUPT`, and logs `what`. Call it where the
public write paths turn a `QCOW2_ERR_CORRUPT` into their result (not in
the low-level helpers, which are shared with read-only opens). Add a
`qcow2_get_read_only_reason()` check in `hdd_image_write()` and
`hdd_image_zero()` after a failure to update `hdd_images[id].read_only`.

Optional, as QEMU's `overlap-check`: before writing guest data into a host
cluster, check that the cluster is not metadata (header, L1, refcount
table and blocks, cached L2 tables, snapshot table). Cheap for the cached
structures; a full check needs the reference walk of
[§1](#1-repairing-images-with-stale-reference-counts).

**Tests.** `CorruptMappingIsReportedNotFollowed` extended: after the
failed write the header has the corrupt bit and further writes return
`QCOW2_ERR_READ_ONLY`. Once the pointer is restored by hand,
`qemu-img check -r all` clears the bit.

**Done when** no metadata violation can be followed by a write to the
same image within the session.

### 3. Internal snapshot management

**Today.** Images with internal snapshots work: the active image is read
and written with copy-on-write and the snapshots keep their contents
(`InternalSnapshotsKeepTheirContents` reverts with `qemu-img snapshot -a`
and compares). 86Box cannot list, take, revert to or delete snapshots,
and refuses to grow an image that has snapshots.

**Use.** Disk-only snapshots of a hard disk ("before installing that
driver"), taken and reverted from the media menu. 86Box has no machine
state to store, so snapshots carry no VM state (size 0).

**Requirements.**

1. List, take, revert to and delete snapshots of a writable QCOW2 hard
   disk.
2. Taking and deleting may happen while the machine runs, between
   requests on the emulation thread with the image flushed. Reverting
   changes the disk under the guest, so it is only offered with the
   machine powered off, or performs a hard reset after confirmation.
3. Snapshots made by 86Box are listed, reverted to and deleted correctly
   by `qemu-img snapshot`, and the reverse.
4. Growing an image with snapshots (version 3) is allowed; each snapshot
   keeps its own size.

**Snapshot table** (format section *Snapshots*). `nb_snapshots` entries,
contiguous at `snapshots_offset`, each 8-byte aligned:

| Bytes | Field |
|---|---|
| 0–7 | L1 table offset (cluster aligned) |
| 8–11 | L1 table entries |
| 12–13 | ID string length |
| 14–15 | Name length |
| 16–19, 20–23 | Creation time, seconds and nanoseconds |
| 24–31 | Guest run time in nanoseconds |
| 32–35 | VM state size (ignored when the extra data has the 64-bit one) |
| 36–39 | Extra data size |
| 40–… | Extra data: 64-bit VM state size (40–47), virtual disk size (48–55), icount (56–63, −1 if unused); version 3 needs at least up to byte 55 |
| … | ID string, then name, neither NUL-terminated, then padding to 8 |

Validate on parse: offsets aligned and inside 2^56, sizes consistent with
the table length, at most 65536 snapshots and a table of at most 64 MiB
(QEMU's limits), unknown extra data kept verbatim when rewriting.

**Interface.**

```c
typedef struct qcow2_snapshot_info_t {
    char     id[128];
    char     name[1024];
    uint64_t date_sec;
    uint32_t date_nsec;
    uint64_t vm_state_size;
    uint64_t disk_size;
} qcow2_snapshot_info_t;

int qcow2_snapshot_count(qcow2_t *q);
int qcow2_snapshot_get(qcow2_t *q, int index, qcow2_snapshot_info_t *info);
int qcow2_snapshot_create(qcow2_t *q, const char *name);
int qcow2_snapshot_revert(qcow2_t *q, const char *id_or_name);
int qcow2_snapshot_delete(qcow2_t *q, const char *id_or_name);
```

**Take.**

1. Flush.
2. Allocate clusters for a copy of the active L1 table and write it.
3. Add one reference to every L2 table the active L1 table reaches and to
   every host cluster those tables reach (standard entries with a host
   offset; for compressed entries, every touched host cluster).
4. Clear `COPIED` in the active L1 entries and in the L2 entries they
   reach, and drop those tables from the cache (or update them).
5. Build the new snapshot table: the old entries plus one with a new ID
   (one more than the largest numeric ID, in decimal, as QEMU does), the
   name, the time, run time 0, VM state 0, extra data of 24 bytes (VM
   state 0, disk size `q->size`, icount −1 as the format says for "no
   icount"; `qemu-img snapshot -c` writes 0 there, so readers must accept
   either). Allocate clusters for it at the end of the file, write it,
   flush.
6. Write `nb_snapshots` and `snapshots_offset` (bytes 60–71) in one header
   write, flush.
7. Free the old snapshot table's clusters.

An interruption before step 6 leaves raised reference counts and no
snapshot: leaks only. Step 4 may be partial: a clear `COPIED` only makes
the write path read the reference count.

**Revert.**

1. Flush; parse the snapshot's L1 table.
2. If the snapshot's disk size differs from the current size, the
   virtual size becomes the snapshot's (QEMU's behaviour); grow the active
   L1 table first if the snapshot's L1 table is longer.
3. Add references for the snapshot's tree (as in *Take*, step 3, for the
   snapshot's L1 table).
4. Write the snapshot's L1 entries into the active L1 table, write the
   header if the size changed, flush.
5. Drop references for the old active tree. Clusters that reach 0 become
   free.
6. Recompute `COPIED` in the active L1 table and the L2 tables it
   reaches, from the reference counts. Clear the L2 and decompression
   caches.
7. The image layer closes and reloads the disk (geometry may change) at
   the next hard reset.

**Delete.** Drop one reference from every L2 table and host cluster the
snapshot's L1 table reaches, and free the snapshot's L1 clusters; write a
new snapshot table without the entry (or set `nb_snapshots` and
`snapshots_offset` to 0 when it was the last), switch the header, free the
old table. Optionally set `COPIED` where an active entry's reference count
fell to 1; the write path otherwise does it on the next write.

**Growing with snapshots.** Remove the refusal in `qcow2_grow()` for
version 3 images whose snapshots all record their disk size; the active L1
table grows as today and snapshots keep their L1 tables. Version 2 images
keep the refusal.

**User interface.** In the media menu of a QCOW2 hard disk, *Snapshots…*
opens a dialog listing name and date with *Take*, *Revert* and *Delete*.
*Revert* explains that the machine will be hard reset and asks for
confirmation. Strings go through `tr()`.

**Tests.**

- Take with 86Box, list with `qemu-img snapshot -l`, `qemu-img check`
  clean, write more, revert with 86Box, contents equal the snapshot; the
  same in the other direction with snapshots made by `qemu-img`.
- Delete, then `qemu-img check` without leaks; deleting the last snapshot
  clears the header fields.
- Revert to a snapshot of a different size; grow an image with snapshots
  and revert to the smaller one.
- *Fault injection:* add a test-only hook in `q_write()` that fails the
  N-th write. For every N during take, revert and delete, the image must
  pass `qemu-img check` (leaks allowed) and read as either the old or the
  new state. The same hook serves [§1](#1-repairing-images-with-stale-reference-counts).

**Done when** snapshots taken and reverted in 86Box behave identically in
QEMU, and the fault-injection test passes for every N.

### 4. Extended L2 entries (subclusters)

**Today.** Refused at open.

**Format** (section *Extended L2 Entries*). Incompatible bit 4. Each L2
entry is 128 bits, so an L2 table holds `cluster_size / 16` entries
(`l2_bits = cluster_bits − 4`). The first 64 bits are a normal L2 entry
except that bit 0 (the cluster-wide zero flag) is always 0. The second 64
bits split a standard cluster into 32 subclusters of `cluster_size / 32`
bytes: bit *x* (0–31) means subcluster *x* is allocated in the host
cluster; bit 32 + *x* means it reads as zeroes; both set is invalid;
neither means backing file or zeroes. For compressed clusters the second
word is 0. Subclusters must be at least 512 bytes, so the cluster is at
least 16 KiB; `qemu-img` refuses to create smaller ones ("Extended L2
entries are only supported with cluster sizes of at least 16384 bytes").

**Requirements.**

1. Read and write such images; writes allocate only the subclusters they
   touch, so a partial write over a backing file copies at most two
   subclusters, not a whole cluster.
2. Keep the cluster-granular rules for compressed clusters and `COPIED`.

**Design.**

- `lookup_l2_entry()` returns both words; the entry stride and `l2_bits`
  depend on the feature.
- `classify()` becomes per subcluster: *allocated* (host offset plus
  subcluster offset), *zero*, or *unallocated*. Invalid combinations
  (both bits; allocated bit with offset 0; non-zero bitmap on a compressed
  cluster; bit 0 of the first word set) are corrupt.
- The read loop advances by runs of subclusters of the same kind instead
  of whole clusters.
- Writes into a cluster with reference count 1: write the request; fill
  the rest of partially covered subclusters from the host cluster
  (allocated), zeroes (zero) or the backing file (unallocated); set their
  allocation bits and clear their zero bits.
- Writes into an unallocated cluster: allocate a host cluster, write only
  the touched subclusters (filled as above), mark only those allocated.
- Writes into a shared cluster: copy the whole host cluster to a new one,
  keep the bitmap, then apply the write as above.
- Writes into a compressed cluster: decompress, write the whole cluster to
  a new host cluster with all 32 allocation bits set.
- Zeroing: whole subclusters get the zero bit and lose the allocation bit
  (the host cluster stays); whole clusters may drop the host cluster when
  its reference count is 1 and no subcluster stays allocated; partial
  subclusters get zeroes written.
- `prepare_l2()`, `free_compressed()` and the refcount code are unchanged.

**Tests.** Images from `qemu-img create -o extended_l2=on,cluster_size=64k`
with and without a backing file; random partial writes against a model as
in `RandomWritesMatchModelAfterReopen`; `qemu-img map --output=json`
shows data only in touched subclusters; `qemu-img check` clean; contents
equal through QEMU.

**Done when** those tests pass and a 512-byte write over a backing file
allocates one subcluster's worth of data.

### 5. External data files

**Today.** Refused at open.

**Format.** Incompatible bit 2. Guest data lives in a separate file, named
by the *external data file name* header extension (`0x44415441`, a string
resolved like a backing file name). The L2 host offset of every standard
cluster equals its guest offset (offset 0 is valid when `COPIED` is set);
data clusters are not reference counted (an implicit count of 1, so
`COPIED` is set on every allocated entry); compressed clusters and
internal snapshots are not allowed. Autoclear bit 1 (*raw external data*)
says the data file is a valid raw image on its own: zeroing must then write
zeroes into the data file, and backing files cannot be used.

**Requirements.**

1. Read and write such images, with or without the raw external data bit.
2. The data file name must not let a crafted image write to an arbitrary
   host file.

**Design.**

- At open, read the extension; refuse images without it (QEMU then needs
  a command-line option 86Box does not have), with `nb_snapshots` not 0,
  or with compressed entries (corrupt when met).
- Accept the data file only if it resolves to the image's own directory,
  or ask the user once and remember the answer in the configuration (a
  new `hdd_NN_qcow2_data_file` key). A data file is opened read-write, so
  this is stricter than for backing files, which are only read, and
  stricter than QEMU, which follows any path the header names.
- Reads of allocated clusters and writes go to the data file at the guest
  offset. Allocating a guest cluster writes the data and sets the L2 entry
  to `guest_offset | COPIED`, with no reference count change.
- Zeroing with the raw external data bit: write zeroes into the data file,
  keep the entry allocated. Without it: the zero flag, or deallocation
  (entry 0) without a backing file.
- Refuse images that have both the raw external data bit and a backing
  file; the format says the two conflict.
- Metadata (header, L1, L2, refcounts of metadata clusters) stays in the
  QCOW2 file.

**Tests.** `qemu-img create -o data_file=data.raw,data_file_raw=on`: write
with 86Box, compare `data.raw` directly with the model, `qemu-img check`
clean; a data file in another directory is refused without consent.

**Done when** both modes pass and a crafted image cannot name a data file
outside its directory without the user agreeing.

### 6. Reusing free space, discard and shrinking

**Today.** Clusters freed while the image is open (copy-on-write of shared
or compressed clusters, deleted snapshots once [§3](#3-internal-snapshot-management)
exists) are never allocated again, and space inside the file that is free
when it is opened is not reused either: allocation always starts at the end
of the file. The file only grows. 86Box emulates neither ATA DATA SET
MANAGEMENT (TRIM) nor SCSI UNMAP, so guests cannot release space.

**Requirements.**

1. Allocation prefers free clusters inside the file over growing it.
2. A cluster freed during a request is not reused before the mapping that
   replaced it is written.
3. Optionally return freed space to the host file system.
4. When the controllers gain TRIM or UNMAP, the image layer can deallocate
   ranges.

**Design.**

- Keep `free_hint`, the lowest offset that may be free, initialised to the
  end of the metadata written by `qcow2_create()` or to 0 on open. Before
  appending, `reserve_clusters()` scans reference counts from `free_hint`
  to the end of the file for a run of free clusters (refcount blocks are
  cached; stop after a bounded number of blocks to cap latency and append
  instead). Freeing a cluster lowers `free_hint`.
- Requirement 2 holds because frees happen after the mapping update in
  every path; keep it that way.
- Holes: when a reference count reaches 0, a new
  `plat_punch_hole(FILE *, offset, length)` (Linux `fallocate` with
  `FALLOC_FL_PUNCH_HOLE`, macOS `F_PUNCHHOLE`, Windows
  `FSCTL_SET_ZERO_DATA` on a sparse file) may release the space; truncate
  the file when the clusters at its end become free.
- `qcow2_discard(q, offset, length)`: whole clusters only; without a
  backing file set the entry to 0 and free the cluster; with one, set the
  zero flag (version 3) so that the backing data does not reappear, or do
  nothing (version 2, which has no zero flag), as QEMU does.
  Report deterministic zeroes after TRIM to the guest only if the
  emulated drive claims it (IDENTIFY word 69 bits 14 and 5).
- `qcow2_shrink()` (not needed by the UI, which never shrinks images):
  free clusters mapped beyond the new size, shrink the L1 table, update
  the header.

**Tests.** Rewrite a compressed image fully with 86Box: the file must not
grow by more than the metadata it needs. A snapshot image after
[§3](#3-internal-snapshot-management) delete reuses the freed space. On
Linux, holes appear in `stat` block counts after frees.

**Done when** repeated copy-on-write in a long session no longer grows the
file without bound.

### 7. Durability: flushing to stable storage

**Today.** As for every other image format in 86Box, writes go through
stdio and are flushed to the operating system after each request; nothing
calls `fsync()`. The guest's FLUSH CACHE (ATA E7h/EAh) completes without
touching the image, and `hdd_image_sync_all()` runs only at power off. A
host crash or power loss can lose writes still in the page cache, and can
store a mapping update without the data or refcount update written before
it.

**Requirements.**

1. The guest's cache flush commands (ATA FLUSH CACHE and FLUSH CACHE EXT,
   SCSI SYNCHRONIZE CACHE) reach stable storage before they complete.
2. An optional "safe writes" setting keeps the metadata ordering of
   [Writing](#writing) across host crashes, at a cost in speed.
3. The default behaviour and speed of other formats is unchanged.

**Design.**

- A new `hdd_image_flush(id)` calling `fflush()` and `plat_fsync(FILE *)`
  (`fsync`/`fdatasync`, `FlushFileBuffers` on Windows) on the image and,
  for QCOW2, through `qcow2_flush()`; call it from the IDE FLUSH CACHE
  handlers and the SCSI SYNCHRONIZE CACHE handler.
- In safe-write mode `qcow2_t` gets a `barrier()` step that flushes and
  syncs between the refcount increment and the data write, and between the
  data write and the L2 update, so that the host file system cannot
  reorder them.
- A per-disk configuration key (`hdd_NN_safe_writes`) and a checkbox in
  the hard disk settings.

**Tests.** A counting stub for `plat_fsync()` in the test build: one sync
per guest flush, and the expected barriers per allocating write in safe
mode.

**Done when** a guest's flush is durable for every image format.

### 8. Persistent dirty bitmaps

**Today.** A writable open clears the autoclear bits, as the format
requires of a program that does not maintain bitmaps. With the bitmaps
extension (`0x23852875`) present and autoclear bit 0 clear, QEMU warns
that the bitmaps are inconsistent, drops them on its next read-write
open, and `qemu-img check` reports the bitmap clusters as leaked;
`qemu-img check -r leaks` reclaims them. Incremental backups based on
those bitmaps must start over.

**Format** (sections *Bitmaps extension* and *Bitmaps*). The extension
gives the number of bitmaps and the offset and size of the bitmap
directory. Each directory entry names a bitmap table (one level, entries
like L1 entries, bit 0 meaning "all ones" when the offset is 0), flags
(`in_use`, `auto`, `extra_data_compatible`), type 1 (dirty tracking),
granularity bits and a name. An `auto` bitmap must record every write; a
bitmap is `in_use` while its stored copy is out of date.

**Requirements.** Keep `auto` dirty-tracking bitmaps consistent instead of
invalidating them; leave disabled bitmaps untouched.

**Design.**

1. On a writable open with autoclear bit 0 set: parse the extension and
   directory. If anything is outside what follows (unknown flags, extra
   data without `extra_data_compatible`, granularity outside 9–31,
   malformed tables), fall back to today's behaviour.
2. Load each `auto` bitmap that is not `in_use` into memory
   (`ceil(size / granularity)` bits), set `in_use` in its directory entry,
   write and flush before the first guest write.
3. Every write and zeroing marks the bits of the ranges it touches,
   including copy-on-write of a whole cluster for a partial write.
4. On flush at close: write the bitmap data, allocating clusters for table
   entries that were 0 when a bit got set (all-ones clusters may use the
   bit-0 encoding), clear `in_use`, keep autoclear bit 0 set.
5. Count bitmap clusters in [§1](#1-repairing-images-with-stale-reference-counts).

**Tests.** `qemu-img bitmap --add --enable` on an image; write with 86Box;
`qemu-img info` shows the bitmap not in use; `qemu-img convert
--bitmaps` or a `qemu-io` read of the bitmap shows exactly the written
ranges.

**Done when** a QEMU incremental backup taken after an 86Box session
copies exactly what 86Box wrote.

### 9. Other backing formats and chain operations

**Today.** Backing files must be QCOW2 or raw. Images whose backing format
extension names anything else (`vpc`, `vmdk`, `vhdx`, …) are refused;
`json:` and protocol names are refused. 86Box can neither merge an overlay
into its parent nor change the stored parent path.

**Design.**

- **VHD parents** (format name `vpc`, QEMU's name for VHD): open with
  MiniVHD read-only and read through `mvhd_read_sectors()`. Use the
  footer's current size as the backing size. For VHDs that 86Box creates
  (creator `mVHD`) the CHS geometry and the current size agree, and QEMU
  reports the same size (checked at 306/4/17 and 1000/16/63). QEMU sizes
  VHDs from some other creators, its own included, by their CHS geometry
  instead: its own 10 MiB VHD is 10,514,432 bytes to QEMU. Test with VHDs
  from both. Accept VHD parents in `qcow2_parent_supported()` once this
  works.
- **Commit** (merge an overlay into its parent, a *Merge into parent*
  menu item, also useful for differencing VHDs): for every guest cluster
  the overlay maps (standard, zero, compressed), write its contents into
  the backing image, flush the backing image, then empty the overlay:
  zero its L1 table and free its L2 tables and data clusters, or delete
  and recreate it. The parent must be writable and not shared with
  another open disk.
- **Relink** (the parent moved): rewrite the backing file name in the
  header cluster after the header extensions. It must fit inside cluster
  0; update bytes 8–19 in one write with the name.

**Tests.** A VHD parent made by 86Box and one by `qemu-img`; commit then
compare the parent with the model; relink then reopen.

### 10. Encryption

**Today.** Images with `crypt_method` 1 (AES) or 2 (LUKS) are refused.

**Recommendation.** Leave AES unsupported: the format notes its design
flaws and says QEMU's emulators no longer accept it (its tools still
create and write it, for data recovery). Implement LUKS only if
users ask; `qemu-img convert` produces an unencrypted copy meanwhile.

**LUKS design, if needed.**

- The *full disk encryption header pointer* extension (`0x0537be77`)
  gives the offset (cluster aligned) and length of a LUKS1 header and its
  key material inside the image. Key material offsets are relative to that
  area.
- Unlock: ask for the passphrase when the disk is loaded (never store it
  in the configuration), derive the key of each active key slot with
  PBKDF2, merge the anti-forensic stripes, check the master key digest.
- Data clusters are encrypted per 512-byte sector with the cipher, mode
  and IV generator named in the LUKS header (typically
  `aes-xts-plain64`); the format specifies the *host* sector number
  (offset in the image file / 512) as the IV input. Metadata is never
  encrypted. Copy-on-write and backing reads work on plaintext;
  re-encrypt at the new host offset.
- It needs AES-XTS, SHA-1/SHA-256 and PBKDF2, i.e. a new build dependency
  (for example nettle or OpenSSL); CONTRIBUTING.md asks for the project
  documentation to be updated with it.

**Tests.** `qemu-img create --object secret,… -o encrypt.format=luks`
images: read, write, compare through QEMU; a wrong passphrase leaves the
disk detached.

### 11. Creation options and image information

**Today.** New images always use 64 KiB clusters, 16-bit reference
counts, version 3 and no preallocation. `qcow2_create_params_t` already
takes a cluster size and `hdd_image_create_params_t` passes
`qcow2_cluster_size`; the dialog does not offer it.

**Design.**

- For the QCOW2 formats, reuse the dialog's *Block Size* row as *Cluster
  size* (64 KiB default, 4 KiB to 2 MiB) and pass it through
  `params.qcow2_cluster_size`.
- Optional *Preallocate metadata*: allocate every L2 table at creation, so
  the image never allocates tables later (QEMU's
  `preallocation=metadata` also allocates data clusters; 86Box needs
  only the tables).
- Optional version 2 output for very old QEMU versions: header length 72,
  no version 3 fields, no zero flags (zeroing then writes zeroes, as the
  write path already does for version 2 images).
- In the hard disk list, a tooltip with the format, cluster size and
  backing chain (`qcow2_get_backing_path()` along the chain).

### 12. Writing compressed clusters

**Today.** Compressed clusters are read; a write into one stores the
cluster uncompressed.

**Recommendation.** Not needed for emulation; useful only for a *Compact
image* tool, for which `qemu-img convert -c` already exists. If
implemented: compress whole clusters only (never partial updates),
deflate with a 4 KiB window (`deflateInit2(…, -12, …)`, as QEMU) or zstd
per `compression_type`, keep the result only if it is smaller than the
cluster minus one sector, append it at byte granularity after the last
compressed extent, write the descriptor (offset and additional sector
count), add one reference to every host cluster the extent touches, and
never set `COPIED` on a compressed entry.
