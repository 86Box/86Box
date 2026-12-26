# Disk image snapshots and compaction

**Status: specification, not implemented.** This document specifies three
hard disk image operations that 86Box does not have yet:

- [Internal snapshots of QCOW2 images](#qcow2-internal-snapshots): take,
  revert to and delete;
- [Compaction of QCOW2 images](#qcow2-compaction);
- [Compaction of VHD images](#vhd-compaction), dynamic and differencing.

What 86Box already does with QCOW2 images, including keeping the
snapshots that `qemu-img` made, is in `qcow2-disk-images.md`; this
document builds on it and uses its terms. The format references are
QEMU's
[`docs/interop/qcow2.rst`](https://gitlab.com/qemu-project/qemu/-/blob/master/docs/interop/qcow2.rst)
and Microsoft's *Virtual Hard Disk Image Format Specification* (version
1.0, 2006).

## Contents

- [Common rules](#common-rules)
- [QCOW2 internal snapshots](#qcow2-internal-snapshots)
- [QCOW2 compaction](#qcow2-compaction)
- [VHD compaction](#vhd-compaction)
- [Tests](#tests)

## Common rules

These apply to every operation below.

- **Loaded disks.** The operations work on the image the machine has open.
  The user interface parks the CPU thread (`runctl_sync_pause()`), waits
  for IDE reads already handed to a channel's read thread
  (`ide_wait_for_async_reads()`), looks the image up again (it may have
  gone away meanwhile), runs the operation and resumes the CPU thread. No
  guest request runs in between.
- **Entry points.** The media menu gets one submenu per hard disk whose
  image supports at least one of the operations: *Snapshots…* (QCOW2) and
  *Compact image…* (QCOW2, dynamic and differencing VHD). Items that need
  a writable image are disabled for read-only ones. Merging an image into
  its parent and managing bitmaps stay with `qemu-img commit` and
  `qemu-img bitmap`.
- **Image layer.** `hdd_image.c` gets
  `hdd_image_compact(uint8_t id, const hdd_compact_options_t *, hdd_compact_result_t *)`,
  which dispatches on the image type, so that the user interface does not
  call a format backend directly for compaction. Snapshots stay
  QCOW2-specific (`qcow2_snapshot_*()`).
- **Failures.** A failed write makes the image read-only for the rest of
  the session, as for guest writes; a metadata violation found on the way
  marks a QCOW2 image corrupt. The user is told once, with the remedy.
- **Interruptions.** A host crash, power loss or killed process at any
  point leaves an image that opens and reads as either the old or the new
  state, with at most leaked space. Where the format has a dirty bit
  (QCOW2 version 3) the operation runs under it and the next writable
  open repairs the image; elsewhere the order of the writes guarantees it.
  As for guest writes, this holds against a host crash only when sync
  points wait for the host disk (`QCOW2_SYNC_TO_DISK`).
- **Strings.** New dialog strings go through `tr()`, use the Unicode
  ellipsis (`…`), and build any file dialog filter with `util::DlgFilter()`.

## QCOW2 internal snapshots

### Interface

```c
typedef struct qcow2_snapshot_info_t {
    char     id[128];
    char     name[1024];
    uint64_t date_sec;
    uint32_t date_nsec;
    uint64_t vm_state_size;
    uint64_t disk_size;
} qcow2_snapshot_info_t;

int qcow2_snapshot_count(const qcow2_t *q);
int qcow2_snapshot_get(const qcow2_t *q, int index, qcow2_snapshot_info_t *info);
int qcow2_snapshot_create(qcow2_t *q, const char *name);
int qcow2_snapshot_revert(qcow2_t *q, const char *id_or_name);
int qcow2_snapshot_delete(qcow2_t *q, const char *id_or_name);
```

`id_or_name` matches an ID first, then a name. An unknown one returns a
new error code, `QCOW2_ERR_NOT_FOUND`. `disk_size` is the snapshot's
recorded size, or the image's size for old snapshots without one.

All three changing operations refuse read-only images
(`QCOW2_ERR_READ_ONLY`) and images with an external data file
(`QCOW2_ERR_UNSUPPORTED`; the format forbids snapshots there).

### Take

`qcow2_snapshot_create()`:

1. Refuses a name that is empty, longer than 65535 bytes or already used,
   and a table that already holds 65536 snapshots (QEMU's limit).
2. Writes a copy of the active L1 table to new clusters.
3. Adds one reference to every L2 table and host cluster the active L1
   table reaches (an L2 table shared by two L1 tables gives its clusters
   two references, as QEMU counts), then recomputes the `COPIED` flags of
   the active tables: none is set any more for shared clusters.
4. Writes a new snapshot table to new clusters with the new entry
   appended, switches the header to it in one write (bytes 60–71: number
   of snapshots and table offset), then frees the old table.

The entry's ID is one more than the largest numeric ID in the table, as in
QEMU. The entry stores the current date, no VM state (size 0), and
24 bytes of extra data: VM state size 0, the disk size, and an icount of
−1 ("none"; QEMU writes 0 there and both must be accepted). Unknown extra
data of other entries is kept when the table is rewritten.

The user interface flushes the image before taking a snapshot, so that
the snapshot holds every write the guest made.

### Revert

`qcow2_snapshot_revert()`:

1. Determines the new size: the snapshot's `disk_size`. If it differs from
   the current size while the image has bitmaps 86Box does not understand,
   the revert is refused (`QCOW2_ERR_UNSUPPORTED`): those bitmaps cannot be
   resized.
2. Loads the snapshot's L1 table and adds one reference to everything it
   reaches.
3. Writes it as the new active L1 table to new clusters, grown with zero
   entries if it is shorter than the new size needs.
4. Switches size, L1 size and L1 offset in one header write
   (`qcow2_write_size_l1()`).
5. Drops the references of the old active tree, frees the old L1 table and
   recomputes `COPIED`.
6. Resizes the bitmaps if the size changed, and marks the whole disk in
   every enabled bitmap: the guest-visible data may have changed anywhere.

This differs from QEMU, which refuses to revert an image that has any
bitmaps ("Device has active dirty bitmaps"), even disabled ones; the
format asks enabled bitmaps to reflect snapshot switches, which marking
the whole disk does.

Reverting changes the disk under the guest, which must not go on with
what it cached. After a successful revert the user interface:

- if the size changed, gives the disk the geometry that an image of the
  new size gets when attached (`calc_raw_chs()` on the size), so that the
  next load neither grows the image back to the old geometry nor hides
  part of it (`hdd_image_qcow2_fit_geometry(id)`);
- sets `config_changed = 2` and hard resets the machine
  (`pc_reset_hard()`).

It asks for confirmation first, naming the snapshot and saying that the
machine will be reset and that data written since is lost unless another
snapshot holds it.

### Delete

`qcow2_snapshot_delete()` writes a snapshot table without the entry,
switches the header to it and frees the old table first; then drops the
references of everything the snapshot's L1 table reaches (including a QEMU
snapshot's VM state, which lies in the same tree past the disk size),
frees its L1 table and recomputes `COPIED`. Deleting the last snapshot
sets the header's snapshot count and table offset to 0.

### Interruptions

Reference counts and `COPIED` flags are updated in separate writes. Each
operation therefore sets the dirty bit (incompatible bit 0) before its
first change, flushing around the header write, and clears it at the end
(`qcow2_set_dirty()`). An interrupted operation leaves a dirty image that
the next writable open repairs (reference counts rebuilt, `COPIED` made
exact), instead of flags that disagree with the counts. An operation that
is refused before it changes anything clears the bit again and leaves the
image clean.

Version 2 images have no dirty bit. There the order of the steps above
keeps every interruption to leaks: references are added before anything
points at the new structures, and dropped only after nothing does.

With *safe writes*, the snapshot table switch and the header write each
have a sync point before and after them.

### User interface

*Snapshots…* opens a dialog titled *Snapshots of hard disk N: file*, with
a table (ID, Name, Taken, Disk size in MiB) and the buttons *Take…*
(asks for a name, the current date and time in ISO format by default),
*Revert* and *Delete* (both need a selected row; *Delete* asks for
confirmation) and *Close*. For a read-only image the table is shown and
the buttons are disabled. Errors are shown with the backend's message;
for `QCOW2_ERR_UNSUPPORTED` the dialog explains that images with an
external data file cannot have snapshots, and that a snapshot of another
disk size cannot be reverted to while the image has bitmaps that 86Box
does not understand.

The hard disk tooltip already shows the number of snapshots.

## QCOW2 compaction

### Interface

```c
typedef struct qcow2_compact_options_t {
    int compress;                                  /* Also store clusters compressed. */
    int (*progress)(void *opaque, int percent);    /* Nonzero return stops early. */
    void *opaque;
} qcow2_compact_options_t;

typedef struct qcow2_compact_result_t {
    uint64_t file_size_before;
    uint64_t file_size_after;
    uint64_t zero_clusters;       /* Released because they held only zeroes. */
    uint64_t compressed_clusters; /* Now stored compressed. */
    uint64_t moved_clusters;      /* Moved towards the start of the file. */
    int      stopped;             /* The progress callback stopped it. */
} qcow2_compact_result_t;

int qcow2_compact(qcow2_t *q, const qcow2_compact_options_t *options,
                  qcow2_compact_result_t *result);
```

`qcow2_compact()` makes the image file as small as its contents allow,
in place. The guest reads the same data before and after; snapshots and
bitmaps are kept. (QEMU compacts only by `qemu-img convert` into a new
file, which needs space for a second copy.)

### Steps

0. **Preparation.** A corrupt image is refused before anything changes.
   Leaked clusters are reclaimed first by rebuilding the reference counts,
   as a repair would. The dirty bit is set (version 3).
1. **Zero data.** Clusters, or subclusters, whose data is all zeroes lose
   their host clusters and become unallocated (no backing file) or zero
   clusters (version 3 with a backing file; version 2 cannot express zero
   over a backing file, so such clusters are kept). Zero clusters that
   kept a host cluster lose it too. Compressed clusters that decompress to
   zeroes go the same way.
2. **Compression** (only with `compress`). Fully allocated clusters are
   stored compressed (`qcow2_write_compressed()`, the image's compression
   type) where that saves at least a sector. Not for images with an
   external data file, which the format forbids to compress.
3. **Moving.** The cluster at the end of the file moves into the lowest
   free cluster, again and again, until no free cluster is left below the
   end or the last cluster cannot move; then the file is truncated after
   its last used cluster. What moves:
   - data clusters, also those shared with snapshots: every L2 entry that
     names them is updated, and the reference count travels with them;
   - L2 tables: every L1 entry, active or snapshot, that names them;
   - refcount blocks, and the refcount table itself;
   - the active and snapshot L1 tables, and the snapshot table;
   - persistent bitmaps: their tables and directory are rewritten together
     to the lowest free clusters, as resizing the image does.

   Compressed extents and the header cluster stay where they are.

Steps 1 and 2 change only clusters whose L2 table and host cluster have a
single owner (reference count 1), so nothing is ever copied out of a
snapshot. Bitmaps record nothing during compaction: the guest's data does
not change.

### Interruptions and stopping

Every move writes the copy, then the references to it, then frees the
original. The whole compaction runs under the dirty bit, so an
interruption leaves an image that the next writable open repairs; in
version 2 the order of the writes keeps it to leaks. The progress
callback is called between steps with 0 to 100 and can stop the
compaction there: what was done stays done, the dirty bit is cleared and
the image is consistent. The file is truncated after a stop too.

### User interface

*Compact image…* asks *Make the image file of hard disk N as small as its
contents allow?*, with a *Also compress the data (smaller, slower to
rewrite)* check box, then shows a modal progress dialog with a *Stop*
button and finally the file size before and after in MiB, prefixed with
*Stopped early.* if it was stopped.

## VHD compaction

### Scope

- **Dynamic** and **differencing** VHDs are compacted.
- **Fixed** VHDs are refused: their size is fixed by the format. (Making
  their zeroed ranges sparse on the host file system is a separate
  feature, not specified here.)
- The image is read and written through MiniVHD, which 86Box carries in
  `src/disk/minivhd/`; compaction is added there as
  `mvhd_compact(MVHDMeta *vhdm, const MVHDCompactOptions *, MVHDCompactResult *, int *err)`,
  with the same progress and stop semantics as for QCOW2, and called from
  `hdd_image_compact()`.

### Layout

A dynamic or differencing VHD is:

- a copy of the footer at offset 0 (512 bytes);
- the dynamic disk header (1024 bytes), naming the BAT's offset, the
  number of BAT entries and the block size (2 MiB by default);
- the BAT: one big-endian 32-bit sector offset per block, `0xFFFFFFFF`
  for a block that is not allocated;
- for differencing images, the parent locators' platform data, at offsets
  their entries in the dynamic header name;
- blocks, in any order: each is a sector bitmap (one bit per sector of the
  block, padded to a 512-byte boundary) followed by the block's data;
- the footer (the last 512 bytes of the file).

Nothing but the BAT points at a block, so a block can move by copying it
and rewriting its BAT entry. Everything before the first block, the
parent locator data, and the footer stay where they are.

### Steps

1. **Flush MiniVHD's state.** The cached sector bitmap of the current block
   is written, and the cache is invalidated after the compaction.
2. **Releasing blocks.**
   - *Dynamic images.* A block whose data is all zeroes gets the BAT entry
     `0xFFFFFFFF`; it then reads as zeroes, as before. A block with any
     non-zero sector stays whole: the format has no unit smaller than a
     block.
   - *Differencing images.* A sector whose bitmap bit is set reads from the
     child; a clear bit reads from the parent chain. A set bit is cleared
     when the child's sector holds exactly what the parent chain reads
     there, which needs reading the parent. A block whose bitmap becomes
     empty gets the BAT entry `0xFFFFFFFF`. A child sector of zeroes over a
     non-zero parent sector must stay: it hides the parent's data.
   - The bitmap of a block that stays is rewritten only if bits were
     cleared, before anything else of that block changes.
3. **Moving blocks.** Free space below the end is any gap between the end
   of the fixed metadata (footer copy, dynamic header, BAT, parent locator
   data) and the blocks, or between blocks. The block that ends last moves
   into the lowest gap large enough to hold it (bitmap and data), at an
   offset that keeps the image's block alignment (the largest power of
   two, at most 1 MiB and at least 512 bytes, that divides the offset of
   every block already in the image), again and again until no such gap
   is left below it. Each move:
   1. copies the bitmap and data to the gap, and syncs;
   2. writes the block's BAT entry, and syncs.

   At every point the BAT names one complete copy of each block; an
   interrupted move leaves at most an unreferenced copy, which the next
   compaction reclaims. VHD has no reference counts, so nothing leaks for
   good.
4. **Truncating.** Let *end* be the end of the last block (or of the
   metadata, if no block is left). The footer is written at *end*, which
   lies in space no BAT entry names any more, then synced; then the file
   is truncated to *end* + 512. Until the truncation the old footer is
   still the last 512 bytes, so an interruption leaves a valid image; the
   truncation itself switches to the new footer. The footer's contents do
   not change (it records the disk's size, not the file's), so the copy at
   offset 0 stays valid.
5. **Keeping the modification time.** A differencing child records its
   parent's host modification time and MiniVHD checks it when the child
   opens (`MVHD_ERR_TIMESTAMP`). Compaction does not change the data, so
   it restores the file's modification time afterwards (`utimensat()`,
   `SetFileTime()` on Windows), so that children of the compacted image
   still open without the timestamp prompt.

The progress callback is called between blocks; a stop finishes the
current block, then truncates as in step 4.

### Result

```c
typedef struct MVHDCompactResult {
    uint64_t file_size_before;
    uint64_t file_size_after;
    uint32_t released_blocks; /* BAT entries set to 0xFFFFFFFF. */
    uint32_t cleared_sectors; /* Differencing: bitmap bits cleared. */
    uint32_t moved_blocks;
    int      stopped;
} MVHDCompactResult;
```

### User interface

The *Compact image…* entry is offered for dynamic and differencing VHDs
too, with the same question and progress dialog as for QCOW2, without the
compression check box (VHD has no compression). For differencing images
the question adds that the parent image is read and not changed.

## Tests

Each operation gets tests in `tests/disk` (`hdd_image_tests`) on real
files, as the existing QCOW2 tests do:

- **Snapshots:** take, list, revert and delete, also on snapshots made by
  `qemu-img`, with the image grown and shrunk in between; with every write
  of a take, revert or delete failing in turn (the image must then hold the
  old or the new state and be consistent, or be dirty and repaired by the
  next writable open); refused operations leaving the image clean;
  reverts over enabled bitmaps marking the whole disk; and the image
  layer keeping the size of a reverted snapshot across a reload.
- **QCOW2 compaction:** zero clusters released, compression, clusters moved
  towards the start of the file with snapshots, bitmaps, subclusters over
  a backing file, version 2 and data files, stopping early, and every write
  of a compaction failing in turn.
- **VHD compaction:** dynamic and differencing images made by MiniVHD and
  by `qemu-img` (`-f vpc`), with zero blocks, blocks that duplicate the
  parent, holes in the middle of the file, and stopping early; every write
  failing in turn; children of a compacted parent still opening without a
  timestamp error; fixed images refused.

With `qemu-img` installed, every image must afterwards pass `qemu-img
check` (QCOW2) and read back identically through `qemu-img convert`
before and after the operation; `qemu-img snapshot -l` and `-a` must see
the snapshots 86Box took.
