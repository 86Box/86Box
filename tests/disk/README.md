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

## QCOW2 images

`tests/disk/qcow2_test.cpp` is part of the same `hdd_image_tests` binary:

```sh
cmake --build build --target hdd_image_tests
ctest --test-dir build --output-on-failure -R '^Qcow2\.'
```

It compiles the production `src/disk/qcow2.c` and `src/disk/hdd_image.c`
and works on temporary image files. It covers:

- random reads, writes and zeroing against an in-memory model with 512-byte,
  4 KiB and 64 KiB clusters, before and after reopening;
- growing the refcount table (512-byte clusters filled past the first
  table's reach) and moving the L1 table when the image grows;
- QCOW2 and raw backing files: reads, partial copy-on-write, zeroing over
  backing data, growing past the backing file, an unchanged backing file,
  backing loops and remote backing names;
- header feature handling: encryption, external data files, extended L2
  entries and unknown incompatible bits are refused; dirty and corrupt
  images open read-only; autoclear bits are cleared only by writable opens;
- corrupt mappings reported instead of followed, and hand-built deflate
  clusters that decode to a whole cluster or, wrongly, to half of one;
- the image layer: creating, probing and loading `.qcow2` disks, sector
  I/O, zeroing, growing for a larger configured geometry, write
  protection, recreating a missing image on top of its remembered parent,
  differencing images that name a parent in the same directory relatively,
  refusing VHD parents, recognizing QCOW2 by extension only, and
  detaching a disk whose image cannot be opened.

When `qemu-img` is found at configure time, every image written by 86Box
must also pass `qemu-img check` without errors or leaks and read back
identically through `qemu-img convert`, and these QEMU-made images must
read back identically: compressed images (zlib and zstd) including
partial rewrites of compressed clusters; images with every refcount width
from 1 to 64 bits; images with an internal snapshot, which must still
revert to their original contents with `qemu-img snapshot -a` after 86Box
writes; version 2 (compat 0.10) images and backing chains. With `qemu-io`
also present, an image left dirty by QEMU with lazy refcounts must open
read-only. Without these tools those tests are skipped.

