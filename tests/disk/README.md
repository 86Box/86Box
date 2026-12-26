# Hard disk image sizing regression

Build and run the tests in a build configured with `BUILD_TESTING=ON`:

```sh
cmake --build build/tests --target hdd_image_tests
ctest --test-dir build/tests --output-on-failure -R '^HddImage\.'
```

The tests compile the production `src/disk/hdd_image.c` as C, link the real
MiniVHD library, and use temporary image files. Platform services are adapted;
the loader, file operations, and file sizing are real. They do not boot a guest
or automate the Qt dialog.

## Fixed bug: raw image truncation on Unix

A user can select **Add Existing Hard Disk**, choose a raw `.img` image, and
increase **Cylinders** before starting the VM. When the configured capacity
exceeds the file size, `prepare_new_hard_disk()` must extend the image while
preserving its contents. Its Unix branch used to pass the number of missing
bytes to `ftruncate()` as the final file size, which truncated the existing
filesystem and erased user data simply by loading the VM. Any build that
defines `__unix__` was affected; the non-Unix branch appends zero-filled
blocks and was not.

`HddImage.IncreasingRawImageGeometryPreservesDataAndZeroFillsAddedCapacity`
covers this with a patterned three-cylinder image and a four-cylinder
configuration, both with four heads and 17 sectors per track:

| Quantity | Bytes |
| --- | ---: |
| Original image | 104448 |
| Expected image after loading | 139264 |
| Image after loading on Linux, before the fix | 34816 |
| Original bytes erased before the fix | 69632 |

The regression expects the configured capacity, unchanged original bytes, and
zero-filled added capacity. The two controls cover creating a new raw image
and loading an existing image whose geometry already matches.

The Unix branch now passes the absolute length, `full_size + base`, to
`ftruncate()`, and all three tests pass. Note that the regression only
exercises the fixed code on Unix builds; on Windows it runs the append path.

`HddImage.GuestFlushSyncsOnlyWithSafeWrites` checks that a guest cache flush
is a sync point only on a disk with safe writes, and otherwise still hands
the write to the operating system.

## QCOW2 images

`tests/disk/qcow2_test.cpp` and `tests/disk/qcow2_features_test.cpp` are
part of the same `hdd_image_tests` binary and share the fixture in
`tests/disk/qcow2_fixture.hpp`:

```sh
cmake --build build --target hdd_image_tests
ctest --test-dir build --output-on-failure -R '^Qcow2'
```

They compile the production backend (`src/disk/qcow2.c`, `qcow2_open.c`,
`qcow2_meta.c`, `qcow2_bitmap.c`) and `src/disk/hdd_image.c` and work on
temporary image files.

`qcow2_test.cpp` (suite `Qcow2`) covers:

- random reads, writes and zeroing against an in-memory model with 512-byte,
  4 KiB and 64 KiB clusters, before and after reopening;
- growing the refcount table and moving the L1 table when the image grows;
- QCOW2 and raw backing files: reads, partial copy-on-write, zeroing over
  backing data, growing past the backing file, backing loops and remote
  backing names;
- header feature handling: encryption, a data file without a name, unknown incompatible bits and invalid subcluster sizes are refused;
  corrupt images open read-only; dirty images are repaired by writable
  opens only; autoclear bits are cleared only by writable opens;
- corrupt mappings: reported instead of followed, and marking the image
  corrupt and read-only (QEMU's `check -r all` clears the bit once the
  pointer is fixed); hand-built deflate clusters that decode to a whole
  cluster or, wrongly, to half of one;
- the image layer: creating, probing and loading `.qcow2` disks, sector
  I/O, zeroing, growing for a larger configured geometry, write
  protection, recreating a missing image on top of its remembered parent,
  relative parent names, recognizing QCOW2 by extension only,
  and detaching a disk whose image cannot be opened.

`qcow2_features_test.cpp` (suite `Qcow2Features`) covers:

- internal snapshots made by `qemu-img`: kept intact while the image is
  written, zeroed, grown and shrunk here (`qemu-img snapshot -a` must
  still return the snapshot's contents), and counted by reference count
  rebuilds;
- rebuilding stale reference counts, also with every write of the rebuild
  failing in turn, and staying read-only when a count would overflow;
- subclusters over a backing file and in images made here, with random
  writes, zeroing and discards against a model;
- external data files, raw and not, the consent needed for a data file
  outside the image's directory (and none for probing or describing the
  image), and a discard over a raw data file's zero cluster;
- discard (holes in the file once synced, reuse of the freed space,
  version 2 and 3 behaviour over a backing file), rewriting a compressed
  image without growing it, and shrinking;
- freed clusters punched only after a sync point, with and without safe writes,
  through growth, compressed rewrites, discard and bitmap resizes;
- compressed writes with deflate and zstd;
- sync points: none for plain writes, at least two for an allocating
  write in safe-write mode;
- persistent dirty bitmaps, added by a test fixture or by `qemu-img
  bitmap`: kept up to date, read back independently, resized with the
  image, with every write of a resize or store failing in turn, and checked
  against QEMU's own copy (`qemu-img convert --bitmaps`); disabled bitmaps
  and bitmaps left in use are left as they are, and bitmaps whose autoclear
  bit was cleared by another program are ignored and never freed, even once
  their clusters are reused;
- VHD parents made by MiniVHD and by `qemu-img`, relinking to a moved
  parent, and removing the parent of an image that holds all its data;
- LUKS and legacy AES images made by `qemu-img` are refused;
- creation options: reference count widths, subclusters and cluster sizes
  up to 2 MiB;
- version 2 images and images with preallocated metadata, which 86Box does
  not create but reads, writes and grows, made by a test fixture and by
  `qemu-img`.

When `qemu-img` is found at configure time, every image written by 86Box
must also pass `qemu-img check` without errors or leaks and read back
identically through `qemu-img convert`, and QEMU-made images (compressed,
every refcount width, snapshots, version 2, backing chains, subclusters,
data files, with bitmaps) must read back identically. Tests that need
`qemu-io` (dirty images) also need it found. Without
these tools those tests are skipped.

