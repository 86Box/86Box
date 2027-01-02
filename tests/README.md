86Box tests and benchmarks
=========================
Last updated: 2026-12-30 (UTC)

## Overview

Run these commands from the repository root. Most tests exercise a device
or subsystem in isolation. [Manual machine checks](#manual-machine-checks)
require a running guest and the corresponding firmware.

## Build and run

The [development preset](../CMakePresets.json) uses Ninja. Install the
normal 86Box build dependencies and GoogleTest with its CMake package
(`GTestConfig.cmake`). The [regression workflow](../.github/workflows/tests.yml)
lists the Linux packages and uses the [MSYS2 setup action](../.github/actions/setup-msys2/action.yml)
on Windows.

For a quick check of the NEC display controllers, build just two targets.

```sh
cmake --preset development -B build -DUSE_QT6=ON -DBUILD_TESTING=ON -DTIMING_TESTS=ON
cmake --build build --target vid_upd7220_tests pc98_graphics_tests
ctest --test-dir build -R '^(Upd7220|pc98_graphics)$' --output-on-failure --no-tests=error
```

CMake builds executables by target name. CTest selects registered test
names with a case-sensitive regular expression. For example, the target
`vid_upd7220_tests` registers `Upd7220`. Use `ctest --test-dir build -N`
to list tests, or add `-N` to a filtered command to preview the selection.
Build the relevant targets first so that CTest can list individual
GoogleTest cases. An unbuilt executable may appear as `*_NOT_BUILT`.

### Run the Linux and Windows regression sets

With the configuration above, the [CI jobs](../.github/workflows/tests.yml)
also build the CPU timing tests and two Qt tests outside `tests/all`.
They build the available Rage 128 harnesses and leave their longer runs
to developers.

On Windows, use a UCRT64 shell with `mingw-w64-ucrt-x86_64-gtest` and
`mingw-w64-ucrt-x86_64-python` installed. Add `-DSTATIC_BUILD=OFF` to the
configure command to use shared Qt 6. Omit `--parallel 4` below to run the
tests serially as in the Windows job.

```sh
cmake --build build --target tests/all src/cpu/tests/all debugger_commands_tests pc98_118_deviceconfig_tests deviceconfig_depends_tests -- -k 0
QT_QPA_PLATFORM=offscreen ctest --test-dir build --parallel 4 --output-on-failure --no-tests=error -E '^Rage128\.'
```

* `BUILD_TESTING` enables the [main suite](CMakeLists.txt). With Ninja, build a
  single directory using its `all` target, for example `tests/network/all`.
* `TIMING_TESTS` separately enables [CPU timing tests](../src/cpu/tests/CMakeLists.txt)
  and requires `DYNAREC=ON`. Omit `src/cpu/tests/all` when timing is disabled.
* [Qt](../src/qt/CMakeLists.txt) registers `DebuggerCommands` and
  `PC98_118_DeviceConfig`. Omit both Qt build targets for a non-Qt build.
  In PowerShell, set `$env:QT_QPA_PLATFORM = 'offscreen'` before running
  CTest on a headless host.
* `BUILD_BENCHMARKS` requires Google Benchmark and enables
  `mitsumi_cdrom_benchmarks`. The [SVGA benchmark](#shared-svga-core)
  can also be built explicitly in a test build.

When adding tests, mirror the source path where possible. For example,
[src/cdrom/cdrom_mitsumi.c](../src/cdrom/cdrom_mitsumi.c) has a
[test](cdrom/cdrom_mitsumi_test.cpp) and a
[benchmark](cdrom/cdrom_mitsumi_benchmark.cpp). Register the target in
the corresponding `CMakeLists.txt`. See the [test history](https://github.com/86Box/86Box/commits/master/tests/)
for additions and removals.

## PC-98

After building the regression set, run the PC-98 tests and shared controller
tests from the top-level build.

```sh
ctest --test-dir build --output-on-failure --no-tests=error -R '^(pc98_|PC98_118_DeviceConfig$|Upd7220$|sc98$|wd33c9x$)'
```

| Area | CTest names |
| --- | --- |
| [Machine and video mapping](machine/pc98/CMakeLists.txt) | `pc98_machine`, `pc98_video_mapping` |
| [BIOS patches](machine/bios_patch/CMakeLists.txt) | `pc98_bios_patch`, `pc98_bios_patch_sasi_rom` (optional) |
| [CPU bus](cpu/pc98/CMakeLists.txt), [DMA](dma/pc98/CMakeLists.txt) and [mouse](device/pc98/CMakeLists.txt) | `pc98_cpu_bus`, `pc98_dma`, `pc98_mouse` |
| [Floppy controller](floppy/pc98/CMakeLists.txt), [drive lifecycle](floppy/lifecycle/CMakeLists.txt) and [D88](floppy/d88/CMakeLists.txt) | `pc98_floppy`, `pc98_floppy_dma`, `pc98_vx_external`, `pc98_floppy_lifecycle`, `pc98_d88` |
| [SASI configuration](config/pc98/CMakeLists.txt), [disks and IDE](disk/pc98/CMakeLists.txt) | `pc98_sasi_config`, `pc98_disk`, `pc98_ide_channels` |
| [PC-9801-55](scsi/pc98/CMakeLists.txt) and [SC-98II](#wd33c9x-controller-and-sc-98ii-adapter) | `pc98_scsi`, `pc98_scsi_disk`, `sc98`, `wd33c9x` |
| [Graphics and window accelerators](video/pc98/CMakeLists.txt) | `pc98_graphics`, `pc98_wab_cirrus`, `pc98_ga1280a` |
| [Sound](sound/pc98/CMakeLists.txt), [PC-9801-118](sound/pc98_118/CMakeLists.txt) and [MPU](sound/mpu_pc98/CMakeLists.txt) | `pc98_sound`, `pc98_118`, `PC98_118_DeviceConfig` (Qt), `pc98_mpu` |

CMake registers `pc98_bios_patch_sasi_rom` only when
`roms/machines/pc9801/sasi.rom` exists at configure time. The regular
`pc98_bios_patch` test runs without it.

### NEC uPD7220, uPD7220A and uPD72020

`Upd7220` checks model-specific reset, cursor and write-mask behaviour,
extended addressing, external sync and dual-port VRAM timing. Its fill
and DMA rate checks use measurements from the EC 1834 COL. It also
checks what an area drawing leaves in the FIGS registers, as seen on
the real EC 1834 and on a real uPD72020. The separate
`pc98_graphics` test checks both GDCs for each PC-98 model, along with
the character generator, EGC and PEGC. It compares vector and arc cursor
masks with uPD72020 measurements, covering 14-bit wraparound and the order
of the D1 and D2 updates. It also checks that an arc with DM omitted
writes only its last dot when DC is `0x3fff`.

#### Optional uPD7220 and uPD7220A microcode

In **Settings > Display**, click **Configure** beside the internal video
adapter and enable **Use GDC microcode**. This option defaults
to off. It applies to the EC 1834 COL and to both GDCs on the PC-9801VX and
DA. Boards with a uPD72020 always use the high-level processor.

Supply your own `roms/video/upd7220/upd7220.bin` (256 bytes, 128 little-endian
14-bit words). Both chips require CRC32 `b984efea`. If the file is missing,
has the wrong length or fails validation, 86Box logs the failure and uses
the high-level processor. The ROM drives command dispatch, register loads, FIFO
readback, drawing and transfer sequencing, and display partition latching.
The memory arbiter, DMA handshakes and drawing arithmetic remain shared.
SCROLL runs at the board's latch point. Readback strobes are grouped by
memory cycle. These timings are approximate.

The default tests use small synthetic programs to check switching, routing,
SCROLL return, reset and fallback. For the extra ROM checks, set
`UPD7220_TEST_ROM` to an absolute file path. This enables microcode for
both chip models in `Upd7220`, the COL display and DMA tests, and the
PC-98 graphics fixtures. The mapping test checks both PC-98 GDCs after
reset. Without a dump it checks fallback using a synthetic ROM with a
valid layout and an unrecognized CRC32.

With a dump, `Upd7220` runs the same partial register and timing loads,
PIO aliases, WDAT mask steps, FIGD pattern and area checks, and RDAT
addressing tests through both command processors on the 7220 and 7220A.

Checks for reserved commands cover the paths selected by this ROM.
For example, `A8h` returns two bytes per word in both the ROM and
high-level paths. This has not been verified on a physical uPD7220 or
uPD7220A.

```sh
cmake --build build --target vid_upd7220_tests vid_ec1834_col_tests pc98_graphics_tests pc98_video_mapping_tests
UPD7220_TEST_ROM="$PWD/roms/video/upd7220/upd7220.bin" \
  ctest --test-dir build -R '^(Upd7220|EC1834[.]COL|pc98_graphics|pc98_video_mapping)$' --output-on-failure --no-tests=error
```

To build the [PC-98 graphics tests](video/pc98/CMakeLists.txt) on their
own without Qt or GoogleTest, use a separate build directory.

```sh
cmake -S tests/video/pc98 -B build/pc98-video -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/pc98-video
ctest --test-dir build/pc98-video --output-on-failure --no-tests=error
```

## CPU, chipset and memory

| Area | CTest names or prefixes |
| --- | --- |
| [x87](cpu/CMakeLists.txt) | `x87_f2xm1_tests`, `x87_underflow_tests`, `x87_fyl2x_tests`, `x87_8087_status_tests` |
| [POP SS](cpu/CMakeLists.txt) | `pop_ss_tests` |
| [CPU](cpu/CMakeLists.txt) | `iretd_real_mode_386_tests`, `iretd_real_mode_2386_tests`, `call_gate_params_tests`, `enter_test`, `enter_xlat_limit_test` |
| [CPU timing](../src/cpu/tests/CMakeLists.txt) | `timing-regression`, `timing-pairs`, `throughput-control`, `k5-` |
| [Intel 386EX DMA](chipset/CMakeLists.txt) | `Intel386EX.DMA` |
| [TS-3x00 boards](machine/ts3x00/CMakeLists.txt) | `ts3100_rom_card`, `ts3x00_socket` |
| [Memory mapping and threaded access](mem/CMakeLists.txt) | `remap_top_test`, `row_boundary_test`, `phys_read_thread_test`, `phys_write_thread_test`, `written_over_page_test` |
| [ISA memory cards](device/CMakeLists.txt) | `isamem_sixpak286`, `isamem_iab`, `isamem_iab_glue`, `isamem_everex`, `isamem_ec1834` |

### Dynarec SMC reuse tracking

Build `codegen_reuse_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^CodegenReuse\.' --output-on-failure`.
The tests check that the byte-sized reuse mask requires exactly the configured
number of right shifts, stays zero after payment, and preserves the restored
and unrolled block thresholds. They do not execute generated code or measure
host performance.

### Everex ISA memory

Build `isamem_everex_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^isamem_everex$' --output-on-failure`.
It exercises the EV-178 controller probe, translation banks, backfill and
installed-memory limits, and EV-158A EMS allocation without overlap with
conventional or extended memory, with stubbed memory mappings and I/O
registration. It does not boot DOS or run Everex software.

### EC 1834 DMA controller (8257)

Build `dma_i8257_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^dma_i8257$' --output-on-failure`.
It drives the 8257 through its ports and through `dma.h`: the EC 1834 BIOS's
register test, refresh and floppy set-up, First/Last, read, write and verify
transfers, terminal count with and without TC STOP, auto load, the page
registers and the CPU clocks charged. Memory, I/O space and CPU are stubs; it
does not boot a machine.

### EC 1834 memory expansion

Build `isamem_ec1834_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^isamem_ec1834$'`. It checks the bank switch at 1E8h.

## Disks, floppy drives and SCSI

| Area | CMake target | CTest name or prefix |
| --- | --- | --- |
| [Hard disk images](disk/README.md) | `hdd_image_tests` | `HddImage`, `Qcow2` |
| [DiskOnChip images](disk/CMakeLists.txt) | `diskonchip_image_tests` | `diskonchip_image` |
| [Removable disks and MO](disk/removable/CMakeLists.txt) | `removable_disk_tests` | `removable_disk` |
| [PCE, SCP and KryoFlux images](floppy/pce/CMakeLists.txt) | `pce_floppy_tests` | `pce_floppy` |
| [ImageDisk](floppy/imd/CMakeLists.txt) | `fdd_imd_tests` | `fdd_imd` |
| [Floppy tape](floppy/tape/CMakeLists.txt) | `fdd_tape_tests` | `fdd_tape` |
| [NSC floppy controller](floppy/nsc/CMakeLists.txt) | `nsc_fdc_tests` | `nsc_fdc` |
| [SCSI tape](scsi/tape/CMakeLists.txt), not on Windows | `scsi_tape_tests` | `scsi_tape` |
| [Adaptec AIC-6360](../doc/hardware/aic6360.md) | `aic6360_tests` | `Aic6360.` |

### QCOW2 disk images

Build `hdd_image_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^Qcow2' --output-on-failure`.
The tests use the production QCOW2 backend and hard disk image layer on
temporary files: model-based random I/O, metadata growth, backing files,
corrupt metadata, internal snapshots made by `qemu-img`, repair,
subclusters, data files, discard, compressed writes, keeping bitmaps up to
date and relink; encrypted images are refused.
On non-Windows hosts, CMake looks for `qemu-img` and `qemu-io` at configure
time for the optional [interoperability checks](disk/README.md#qcow2-images).

### EC 1834 floppy disk adapter

Build `ec1834_fdc_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^ec1834_fdc$'`.

The tests replay the port sequences of the EC 1834 BIOS of 9 December 1988 on the adapter's own registers (3F0h, 3F1h, 3F4h, 3F6h): reset and sense interrupt, specify, recalibrate, seek, read ID, read, verify, write and format, on generated 720 KB images and on 360 KB images with double stepping. The BIOS also formats the track between two tracks of a 360 KB disk, which must leave the image alone. They also cover the interrupt and DMA gate, the configuration switches, a missing drive, an empty drive, write protection and the fourth drive. The 765 core, the drives and the image code are the real ones; DMA channel 2 is a small model, and the ROM itself is not needed.

### WD33C93B controller and SC-98II adapter

Build `wd33c9x_tests` and `sc98_tests` from the top-level project or
configure their [controller](scsi/wd33c9x/CMakeLists.txt) and
[board](scsi/sc98/CMakeLists.txt) directories separately. In the top-level
build, run both with `ctest --test-dir build -R '^(wd33c9x|sc98)$' --output-on-failure`.

The [WD33C93B tests](scsi/wd33c9x_test.c) check fast synchronous transfer
timing, the latched RAF and revision values, protocol errors, FFE direction
and 12-byte FIFO draining. They also check Set IDI, Identify/tag/tag-ID
wire order and the Select-without-ATN command-phase status (`8Ah`).
The [SC-98II tests](scsi/sc98_test.c) cover [BIOS variant selection](../doc/hardware/iodata-sc98ii.md),
the None ROM address and operation without a ROM mapping. These tests
do not cover all target-mode commands, concurrent I/O or nanosecond bus timing.

## CD-ROM drives and images

The [CD-ROM targets](cdrom/CMakeLists.txt) cover drive protocols, media
changes, image formats and host interfaces. The DOS smoke scripts in
[cdrom/](cdrom/) require a configured guest and external media.

| CMake target | CTest names or prefixes |
| --- | --- |
| `cdrom_mcn_tests` | `McnTest.`, `CurrentPosition.`, `TocTest.`, `NrgTest.` |
| `cdrom_media_tests` | `MediaTest.`, `DiscEndTest.`, `DriveTableTest.` |
| `cdrom_ioctl_toc_tests` | `IoctlTocTest.`, `IoctlIdTest.`, `IoctlQTest.` |
| `cdrom_ioctl_scsi_tests` (Unix) | `IoctlScsiTest.`, `IoctlWorkerTest.` |
| `cdrom_burn_tests` (Unix) | `BurnTest.`, `DriveTest.`, `ReadOnlyDriveTest.` |
| `cm100_core_tests`, `cm153_uart_tests` | `CM100.Core`, `CM153.UART` |
| `philips_cdrom_tests`, `hitachi_cdrom_tests` | `PhilipsTest.`, `HitachiTest.`, `HitachiMcaTest.` |
| `mitsumi_cdrom_tests` | `MitsumiConversion.`, `MitsumiTest.` |
| `mke_cdrom_tests` | `MkeTest.`, `Mke2Test.`, `TeacTest.` |
| `sony_cdrom_tests` | `SonyTest.` |

### Mitsumi

The Mitsumi tests exercise the device implementation in isolation using mocked CD-ROM, DMA, interrupt and timer dependencies. They are device-level unit tests, not full-emulator or guest-driver integration tests. The benchmark measures performance and is not a correctness test.

### TEAC CD-55A

The `mke_cdrom_tests` target includes Panasonic regressions and TEAC protocol
tests. Run `ctest --test-dir build -R '^(Mke|Teac)Test\.' --output-on-failure`.
The optional [`tests/cdrom/teac_cda_smoke.py`](cdrom/teac_cda_smoke.py) boots external TEAC DOS drivers against
Creative, standard Panasonic, TEAC 8-bit and TEAC 16-bit interfaces. It checks
exact ISO/BIN file copies and optional CD-DA/MSCDEX operations and PCM output.
See [TEAC hardware and validation notes](../doc/hardware/teac-cdrom.md) for
setup, required external images and validation limits.

### Creative CD-200 / FUNAI CD200F

The `mke_cdrom_tests` target also exercises the seven-byte CMD2 protocol on
both MKE adapter layouts, including the packets used by CRCCD2.ADD in
CRCCD2.ZIP. Run `ctest --test-dir build -R '^(Mke|Mke2|Teac)Test\.'
--output-on-failure`. These are isolated device tests with mocked media and
timers. The optional [`tests/cdrom/cd200_smoke.py`](cdrom/cd200_smoke.py) boots external Creative DOS
drivers and checks exact CD file copies on both adapter layouts for either
drive model. See [CD-200 protocol and validation notes](../doc/hardware/cd200-cdrom.md)
for the archive evidence and the limits of guest-driver validation.

### Sony CDU31A / CDU33A

Build `sony_cdrom_tests` with `BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R '^SonyTest\.'
```

The tests exercise the Sony and Sony/Creative interfaces through public
I/O handlers, with mocked image access, timers, PIC and DMA. The separate
[`tests/cdrom/sony_slcd_smoke.py`](cdrom/sony_slcd_smoke.py) boots external DOS drivers in an isolated VM
and compares copied ISO files byte for byte. See the
[Sony hardware guide](../doc/hardware/sony-cdrom.md) for prerequisites, resource
settings, the five-version driver matrix, and validation limits.

### cdrdao TOC images

Build `cdrom_mcn_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^TocTest\.' --output-on-failure`.
The tests load generated `.toc` images whose sectors carry their own position
in the file and check track starts, the lead-out and the sector each LBA reads.
They cover `DATAFILE` lengths given as MSF or bytes, `#byte-offset` arguments
that split one file into tracks, `FILE` starts given in 4-byte samples, CR/LF
line ends, and rejection of offsets that are not whole sectors. They do not
cover WAVE audio files, CD-TEXT or multi-session TOC files.

## Video

The [video targets](video/CMakeLists.txt) also include `Mindset.Overscan`,
`Mindset.TV`, `OGC.DEB`, `TMS34010`, `GB1024` and `GB1024.PlainVGA`.
The [PC-98 section](#pc-98) covers the shared NEC GDC and window accelerators.

For video input, build `tests/video/all` with Ninja and select
`ctest --test-dir build -R '^VideoInput\.' --output-on-failure`.
These tests cover shared input, capture cards, tuners, video decoders and
audio processors. `VideoInput.QtImage` requires the Qt frontend.

### IBM EGA secondary display

With GCC and `BUILD_TESTING=ON`, build `ega_secondary_tests` and run
`ctest --test-dir build -R '^EGA\.Secondary$' --output-on-failure`.
It checks secondary switch-sense values and monochrome EGA port isolation;
it does not boot a machine or test POST.

### EC 1834 COL adapter

Build `vid_ec1834_col_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^EC1834\.COL$' --output-on-failure`.
It sets every BIOS video mode through the ports as the BIOS does and compares
each dot of the picture with one worked out from the video RAM: attributes,
blinking, the cursor, colour selection, display areas, wrap and zoom. It also
checks the character generator loader, the status bits the power-on test polls,
the frame rates, the plane selection and DMA in both directions. Run by hand
with a directory, and optionally a 4 KB font, the program writes a PPM picture
of each mode there. Snow and CPU wait states are not covered.

### WD90C31 graphics

Build `wd90c31_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^Wd90c31\.'` for register, BitBLT, host-transfer and hardware-cursor checks. The optional [`tests/video/wd90c31_bios_smoke.py`](video/wd90c31_bios_smoke.py) runs the supplied option ROMs in a complete SDL emulator using a synthetic AT BIOS. See [the WD90C31 hardware notes](../doc/hardware/wd90c31.md) for ROM paths, commands, tested modes and validation limits.

### Shared SVGA core

Build `svga_core_tests` and `rgb528_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^Svga\.' --output-on-failure`.
The tests compare the renderers of `vid_svga_render.c` and the memory access
functions of `vid_svga.c` with frozen copies of themselves in
`tests/video/svga_ref/`, on random card states: the pixels of the line and of
its neighbours, display memory, the changed pages, the latches, the bus time
and the rest of `svga_t`. They are for optimisation work, which must not
change any of these; they keep the quirks of the copies and are not a hardware
reference. A change of behaviour that is intended has to be made in the copy
as well. A quarter of the memory cases write straight to display memory, as
compiled code does, where `svga_window_set()` allows it. `--seed`, `--cases`
and `--only` widen or narrow a run, and a failure
prints the state it happened in.

`svga_render_benchmark` is built on request
(`cmake --build build --target svga_render_benchmark`). It times each renderer
and the slow-path memory accesses, the frozen copy next to the current code.
It measures performance and is not a correctness test.

`rgb528_tests` does the same for the renderers of the IBM RGB528 RAMDAC, on
random formats, port widths and swaps; `--benchmark` times them instead.

### S3 911/924 display

Build `s3_display_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^S3\.Display$' --output-on-failure`.
The test covers 800x600 and 1024x768 planar BIOS and accelerated Windows 3.x
16-color display states, accelerator drawing, packed pixel uploads/readback,
scanline pitch, rendered pixels and cursor colors, plus VGA, 256-color,
high-color byte-lane and later-chip controls. It uses the HP C.02.02 BIOS and S3 Windows
driver register values; it does not require ROMs or a Windows installation.

For accelerator and ViRGE tests, build `s3_accel_tests` and `s3_virge_tests`.
Run `ctest --test-dir build -R '^S3\.' --output-on-failure` after building
all three targets.

### ATI Mach64

Build all five targets before selecting the full `Mach64.` group.

```sh
cmake --build build --target mach64_accel_tests mach64_3d_tests mach64_busmaster_tests mach64_idct_tests mach64_display_tests
ctest --test-dir build --output-on-failure -R '^Mach64\.'
```

[`Mach64.Accel`](video/vid_ati_mach64_accel_test.c) checks transparent
blits, `DP_SET_GUI_ENGINE` and scissors, VT2 and GT-B overlay scaling and
YUV blending. Its GT-B timing checks include stalls on the 48-entry FIFO,
PLL clocks, display bandwidth and memory costs.

[`Mach64.3D`](video/vid_ati_mach64_3d_test.c) draws on one thread and
compares whole frame and depth buffers with independently calculated
results. Cases include clipped triangles and textured lines, all eight
depth tests, texel keys, alpha masks, signed scissors, address wrap and
register streams from ATI3DCIF 4.03.2510. The same executable registers
separate cases for palette uploads, vector quantization, mip levels,
dithering, compositing, bilinear filtering, modulation and Rage II.
`Mach64.BusMaster` and `Mach64.IDCT` have their own executables.

`Mach64.Display` checks the on-chip DAC comparator used by ATI BIOS CRT
probing, from CT through VT/GT-B (including the Rage Pro family), and its
read-only output bit. It preserves external-RAMDAC GX behavior. This helper
regression complements the boot and Windows driver tests; it does not model
analog monitor voltages or replace end-to-end display testing.

`Mach64.Palette` also checks Rage Pro `SCALE_OFF_ACC` bitmap expansion
after a palette-cache upload has left a different source and accumulator
state. It checks CI8 output pixels and byte, word and dword register writes.

### 3dfx Voodoo LOD log2 and recompiler

Build `voodoo_lod_log2_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^Voodoo\.LodLog2$' --output-on-failure`.
The test includes `vid_voodoo_render.c` for its private functions and checks
the table log2 behind the LOD against libm's `log2()`: the table itself, exact
powers of two, every table entry and the double just below it, and a million
random samples over 129 octaves, each within the error bound the code claims.
It also checks that the 8.8 LOD made from it differs from libm's by at most
one step, and rarely. On 64-bit hosts it then draws random triangles with the
recompiler and with the interpreter: the pixels, the depth and alpha planes
and the pixel count have to be the same. A comment in the test lists the modes
that are left out because the two still differ there.

### ATI Rage 128

Build with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^Rage128\.'`. The tools live in [`tests/video/rage128/`](video/rage128/), one directory each; each directory also builds on its own with its `build.sh`, and its README covers the options. The register and replay tools compile the device sources with host stubs; all of them need GCC or Clang. See [the Rage 128 hardware notes](../doc/hardware/ati-rage128.md) for the boards and their ROMs, what the device models, the render lanes and the environment switches.

`Rage128.Registers.Stock`, `Rage128.Registers.JitVerify` and `Rage128.Registers.GpuVerify` run the [register harness](video/rage128/reg-harness/README.md): the device instantiated on the host, driven through its register, PCI and command-processor handlers, with register readback, reset state and 2D and 3D output checked against the RAGE 128 documentation and the open-source drivers. Fence-order vectors check scratch fences and read-pointer retirement behind deferred draws, including starvation and a resumed draw that keeps the released pointer position. JitVerify compares every span the JIT compiles with the interpreter; GpuVerify compares every GPU segment with it, and the queued 2D operations and composed overlay frames with the CPU path; it needs a Vulkan device: a failed backend start-up check exits 77, which CTest reports as skipped, and `R128_GPU_REQUIRE=1` makes that check a failed row instead. A backend that passes the check and then fails inside the device is a failure, and a build without the Vulkan headers skips the GPU vectors. Some rows measure wall-clock timing, so the three run alone, and a heavily loaded host can still skip or fail them. The harness is a regression tool, not a hardware reference: a pass means the device still behaves as documented and as established before.

`Rage128.JitHost` runs the JIT host harness ([`tests/video/rage128/jit-harness`](video/rage128/jit-harness/README.md)): the ARM64 span emitter, and on an x86-64 host the x86-64 one too, compile a fuzzed matrix of draw states, the blocks the host can execute run on synthetic buffers, and every pixel is compared with a C copy of the interpreter's pixel loop. The full run takes about 20 minutes on one core of an arm64 Mac and about 35 on an x86-64 workstation; `shard.sh` in that directory splits it across cores.

`Rage128.GpuKernels` runs gputri ([`tests/video/rage128/gpu`](video/rage128/gpu/README.md)): the production SPIR-V span-shading kernel (all twenty variants) on the host's Vulkan device against a C copy of the interpreter, plus fault injection that every span variant must detect. The 2D and overlay kernels are checked by GpuVerify. It needs the Vulkan loader and `glslc` to build, and reports skipped on a host with no Vulkan device. `fdivtest` in the same directory checks the kernels' correctly rounded divide.

The replay harness ([`tests/video/rage128/replay-harness`](video/rage128/replay-harness/README.md)) is a tool: it replays a command stream recorded with the emulator's `RAGE128_CAPTURE` environment variable through the device sources, offline, so a fix can be tried against a recorded session without running the guest. `Rage128.ReplaySynth` generates its three synthetic captures (`synth/`, Python 3), replays them and checks their pixels, so the example that needs no recorded session keeps working.

## Input, peripherals and sound

| Area | CTest names or prefixes |
| --- | --- |
| [NAND flash](device/CMakeLists.txt) | `nand` |
| [DiskOnChip](device/CMakeLists.txt) | `diskonchip`, `isarom` |
| [Keyboard and serial devices](device/CMakeLists.txt) | `VectraKbcTest.`, `SerialBackend.`, `serial_board_ask`, `kbc_ec1834` |
| [USB hubs](device/CMakeLists.txt) | `usb_hub_reset`, `usb_hubs` (GCC) |
| [PCMCIA](pcmcia/CMakeLists.txt) | `Pcmcia.pcic`, `Pcmcia.pd6729`, `Pcmcia.cis`, `Pcmcia.mfc`, `Pcmcia.slots`, `Pcmcia.cf` |
| [Printers](printer/CMakeLists.txt) | `prt_kanji`, `prt_text`, `prt_ps`, `prt_escp` |
| [CT2720 IRQ and DMA](sound/ct2720/CMakeLists.txt), [MIDI handlers](sound/midi_handlers/CMakeLists.txt) | `ct2720`, `midi_handlers` |
| [IBM M-ACPA/A interrupt acknowledgement and analog loopback](sound/acpa/CMakeLists.txt) | `acpa` |

### Creative GamePad protocol

Build `joystick_cobra_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^joystick_cobra$' --output-on-failure`.
It checks button-to-wire mappings, mixed Cobra/GamePad-I frames, chain topology,
and gameport isolation.
In the Cobra input configuration, each controller slot has a GamePad model
selector. Slots 3 and 4 chain behind slots 1 and 2 respectively; a GamePad-I
cannot host a chained controller.

### Cartridges

The cartridge tests compile `src/device/cart_media.c` and `src/device/cart_pcjr.c` as C and exercise raw and headered image loading, replacement/ejection, overlap and address bounds, and hard-reset reloads. They use real temporary image files with a small external-memory mapping adapter; they do not emulate CPU execution, RAM/BIOS arbitration, or the real memory mapping cache.

Build the `cartridge_tests` target with `BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R '^CartridgeTest\.'
```

### MicroTouch

The MicroTouch tests exercise `src/device/mouse_microtouch_touchscreen.c` in isolation against the MicroTouch Touch Controllers Reference Guide: serial port, timers and host mouse are mocked, commands go in byte by byte and each byte slot of the controller's transmit timer is stepped by hand. They cover the data formats (Tablet, Decimal, Hexadecimal, Binary, Zone, Raw), the operating modes (Stream, Point, Down/Up, Polled, Inactive, Status), calibration acknowledgements, NOVRAM settings across a power cycle, Restore Defaults and the status commands.

Build `mouse_microtouch_tests` with `BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R '^MicroTouch\.'
```

### EC 1834 system board

Build `kbc_ec1834_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^kbc_ec1834$'`.

The tests build `src/device/kbc_ec1834.c` with the real 8255 of `src/ppi.c` and mocked timers, interrupts and I/O bus. They cover the DIP switch S1 readout, ports B and C, the `/IOCHCK` latch with the NMI address register and the NMI mask, and the keyboard: reset handshake, acknowledgement through PB7, KBCLK hold and the 16-byte FIFO.

### EC 1834 serial adapter (ASK)

Build `serial_board_ask_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^serial_board_ask$'`.

The tests drive the adapter through its ports, with the real Z80 SIO and 8255 and mocked timers and interrupts: the way DCP's ASKORG detects it, the loopback of the test mode, formats, transfers and modem lines of an attached host port, the FIFO overrun, interrupt vectors, priorities and the return from interrupt, the counters, and the ports of the primary and the secondary adapter.

### IBM PC 730/750 power controller

Build `ibm_pc700_power_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build --output-on-failure -R '^IbmPc700PowerTest\.'`.
The tests drive the controller through ports 48h-49h the way the LQKT47A BIOS
does: command framing, the power-off command, the BIOS's flag check, the wake
reason reported at power-on, variable writes, and the status bit's busy time
and heartbeat.

### Gravis UltraSound voices

Build `gus_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^gus$' --output-on-failure`.
It sets voices up through the card's ports and checks what the card plays:
a 16-bit sample with a low byte of 0 is as loud as the 8-bit sample of its
high byte, and its low byte counts. The rest of the emulator is stubbed; it
does not boot a machine.

## Networking and modems

The [network tests](network/CMakeLists.txt) cover the Intel 8255x and
3Com 3C501 and 3C503 adapters, and the number each card is attached under
after a hard reset. Their CTest names are `net_i8255x`, `net_3c501`,
`net_3c503` and `network_reset`.

```sh
cmake --build build --target tests/network/all
ctest --test-dir build -R '^(net_(i8255x|3c501|3c503)|network_reset)$' --output-on-failure --no-tests=error
```

The [modem tests](device/modem/CMakeLists.txt) include the serial modem,
voice and sound handling, PPP, SLIP and virtual network services.
`modem_softmodem_tests` runs on its own. GCC builds also register
`char_modem_tests` and `char_modem_tests_advanced`. For the GoogleTest
suites, build a specific target such as `modem_ppp_tests` and select
`^ModemPpp` for PPP cases. The separate
[configuration test](config/modem/CMakeLists.txt) `net_modem_migration`
checks migration from the network card to the COM port device.

On Unix, enabling `VNC` with LibVNCServer available adds the
[VNC socket test](vnc/CMakeLists.txt) (`VNC`).

## Utilities and frontend

The [utility tests](utils/CMakeLists.txt) cover paths (`Path.`), random
numbers (`RandomTest.`), execution blocks (`PcBlock.`), pacing (`Runctl.`),
I/O handlers (`Io.Handlers`) and media dispatch and series (`Media.`).
[Logging tests](logging/CMakeLists.txt) check both `logging_debug` and
`logging_release` in the same build.

For the Qt tests, use the headless setup in
[Build and run](#build-and-run).

```sh
cmake --build build --target debugger_commands_tests pc98_118_deviceconfig_tests deviceconfig_depends_tests
ctest --test-dir build -R '^(DebuggerCommands|PC98_118_DeviceConfig|DeviceConfig_Depends)$' --output-on-failure --no-tests=error
```

### INI configuration parser

The `ini_tests` target exercises `src/utils/ini.c` on its own, with host stubs
for file opening and UTF-16 conversion. It reads temporary files with section
and entry names too long for their 128-byte fields. Build with
`BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R '^Ini'
```

Build with AddressSanitizer to check the long-name cases for memory errors.

### Automation I/O log

The optional `automation/iolog_smoke.py` runs a headless emulator build with
`AUTOMATION=ON` against a UNIX socket and checks the `iolog` command: the
port filter, the 24-byte record layout, `read`/`clear`/`off`, the `reads`
keyword and, with `--wrap`, the ring's wrap-around. It needs no guest OS:
the `iow`/`ior` commands make the port accesses themselves. Run:

```sh
python3 tests/automation/iolog_smoke.py --emulator <build>/src/86Box --roms <roms>
```

## Manual machine checks

These checks run in the emulator outside CTest. The results below describe
previous runs with the indicated firmware and machine settings.

### PC JX board and video

JX video uses its own `pcjx_video_t` state and `src/video/vid_pcjx.c` implementation. Ordinary PCjr video remains in `src/video/vid_pcjr.c`, without JX-specific branches or state.

The single PC JX machine has three BIOS profiles with fixed video hardware: both English profiles (1985 and 1986) always omit native Japanese video and its font resource; the Japanese profile always includes them and requires the Kanji image for availability. There is no native-hardware override, and stale configuration keys cannot change the BIOS profile's hardware. The standard Display panel shows a disabled **Internal device** selector and a disabled Configure button, following the existing board-owned fixed-video convention. Native hardware adds VP2 rendering, CG2 font access, 2 KiB writable gaiji RAM, and VP1/VP2 mixing including combined 640×200×16 graphics. This does not add the separate optional VP3 extension card.

The native loader requires `machines/ibmpcjx/5601_JBA_JFC_KANJI_PATCHED.BIN`, a checksum-corrected 224 KiB CPU-aperture image. BIOS availability checks require the same filename; there is no old-name fallback or migration. This is not the 128 KiB physical ROM layout described by IBM; the format alone does not establish the physical ROM revision or acquisition method. The image ends at virtual address `B7FFFh`; the unavailable tail reads `FFh`. The loader neither substitutes a host font nor patches bytes at runtime.

The patched resource changes three bytes from the preserved original: file offsets `10FFFh` (`00h` → `5Ah`), `1101Fh` (`00h` → `58h`), and `11FFFh` (`00h` → `5Ah`). These are the last bytes of unassigned Shift-JIS slots `887Fh`, `8880h`, and `88FFh`, not defined glyphs. All four module checksums become zero, and the patched image's SHA-256 is `c175adb334ac3eecca8350861ace1f126d2277ed091452a8b9ba8fc39ea24756`. All defined Shift-JIS/CP932 glyphs and the single-byte bank remain byte-for-byte unchanged. Arbitrary software can still address the unassigned slots; this is a deliberate checksum workaround, not an authenticated replacement ROM.

Earlier native macOS smoke runs with the unpatched image reached I-BASIC 1.02, displayed `日本あ`, completed a BIOS gaiji write/read comparison and displayed the resulting glyph, and rendered all sixteen color bars using BASIC `SCREEN 6`. Both English BIOS profiles reached BASIC with the font device absent. The unpatched font image fails three documented module checksums (`A6h`, `A8h`, `A6h`, expected zero), and cold POST reports `ERROR K`; a delivered Enter continues to BASIC. With the checksum-corrected image, a cold boot reaches I-BASIC 1.02 without `ERROR K` or keyboard input, and BASIC displays `星日本あ`. These observations establish exercised emulator behavior, not authentic ROM provenance or a complete hardware qualification.

For full-emulator profile verification, boot both English profiles with a stale `native_video = 1` entry and the Japanese profile with a stale `native_video = 0` entry in the machine's configuration section. English profiles must still omit the native font device, and Japanese must still expose it. With the Kanji image unavailable, both English profiles must remain available while Japanese must not. Check that machine configuration offers BIOS Version and Clock option but no native-video selector, and that Display shows the disabled Internal device selector and Configure button.

A live Japanese POST trace with the unpatched image passed the first 32 KiB checksum, then failed the next module with `AL=A6h`, producing diagnostic `2701` (`ERROR K`). All 224 KiB read through the CPU aperture matched the loaded file byte-for-byte at the checksum breakpoint. This rules out byte corruption in that exercised mapping, not a font-revision or image-representation mismatch. The Technical Reference's printed page C-13 (PDF page 493), “Kanji ROM address calculation,” illustrates code `90AFh` (星) with a different raster: its row-six left byte at `A15ECh` is `1Fh`, while the image has `00h`. That comparison is not proof that one glyph causes the module checksum failure; the illustration may be schematic rather than a byte-exact font specimen.

### IBM PC Convertible (5140)

Native full-emulator acceptance uses the unmodified IBM BIOS, the 4.77 MHz 80C88 (`cpu_family = 80c88`), 512 KiB RAM, and the two fixed 720 KiB drives. Keep the Marty CPU and new BIU disabled.

The 80C88 uses the shared 8-bit 808x interpreter. Its IRET interrupt-shadow and taken-branch timing changes are compatibility isolation, not established CMOS-only silicon differences; other CPU models retain their previous behavior. Five-clock I/O and stop-clock handling additionally require the Convertible board. Select `80c88` directly; no Convertible CPU migration or compatibility shim is provided. Ordinary XT machines reject the new package.

The model cutover passed original-ROM POST, DOS boot, and `DIR B:`. A BIOS-valid soft-power save preserved a DOS environment variable across separate emulator processes. An ordinary 8088 XT also booted DOS and completed `DIR B:`; the CPU-only contribution independently built and booted an XT after rejecting an ineligible `80c88` configuration. These checks do not qualify the dormant Marty engine or establish broad legacy CPU timing compatibility.

The ARM64 Qt 5 runtime reached the DOS 3.20 `A>` prompt, resident BASIC C1.10 without media, and the StartUp 1.01 menu. Unmodified POST passed the native PIC, all three PIT counters, DMA channels 1–3, keyboard controller, RAM, both floppy drives, and the onboard printer transmitter's register, buffered 8N2 loopback, and IRQ7 checks. DMA channel 0/PIT channel 1 do not generate motherboard refresh.

Advanced Diagnostics 1.11 exercised the system board/clock, 512 KiB memory, a keyboard subset, LCD attributes/fonts/graphics, and drive B sequential seek, random seek, and nine-sector verification on a writable scratch image. This is not a complete keyboard matrix or optional printer/modem/serial qualification; no such peripherals were installed.

On an earlier build, the drive B **Speed Test** reported `0611 TIME OUT ERROR DRIVE B`. Reproduction: Run Diagnostic Routines, confirm the installed-device list, Run Tests One Time, select `6`, enter `4,b`, and confirm a writable scratch disk. The power-qualified drive-select correction did not resolve this diagnostic; ordinary boot/read and the separate seek/verify checks are not evidence that rotational-speed qualification passes.

For SRAM continuation, run a program with a changing in-memory counter, wait until disk activity has stopped, and use **Action → Power off (soft)** or the toolbar power button. The approximately two-second supply cutoff now invokes normal host VM shutdown, saves NVR, and closes 86Box without an exit-confirmation prompt. Relaunch the same VM and verify that the program continues. Repeat the shutdown/relaunch cycle: the exercised counter advanced `1 → 2 → 3` across separate emulator processes, with BIOS-owned `5678h` save signatures. Resume enters RESET/POST and lets the BIOS validate and restore its own context; no CPU snapshot or synthesized BIOS data is used. Pending IRQs may hold the CPU clock awake without invalidating standby SRAM. A genuinely active disk can make the BIOS reject suspend with `0172`; do not bypass that check.

There is one power action, not a separate soft and hard pair. It uses ACPI when the machine has it, otherwise a registered non-ACPI device callback. A machine with neither has no soft-power method, so the action simply exits 86Box: a hard power off is equivalent to quitting the emulator, and the ordinary exit confirmation is the only prompt. Requesting the button before the guest has settled produces a plain supply cutoff with the `5678h` signature cleared, not a resumable save; the firmware, not the host, decides that.

`MOV AL,2` / `OUT 7Fh,AL` requests power-off but clears the suspend-NMI enable bit (`04h`). It must still close the VM after the supply delay; retained physical RAM alone does not imply a BIOS-valid saved context. For a BIOS-managed forced-resume shutdown, use `MOV AX,4201h` / `INT 15h`, which also quiesces disk activity and enables the suspend NMI. The raw request, BIOS call, and UI button all closed the tested VM in approximately 2.5–2.8 seconds including host input and teardown.

Convertible persistence uses one `<machine>.nvr` file: the normal 64-byte RTC prefix, a 16-byte `IBM5140R` version/installed-RAM-size header, all installed main SRAM, then the video SRAM/font payload containing the BIOS's shadow. The existing vendor-save hook appends the payload after every RTC rewrite; shutdown's repeated NVR saves must not truncate it away. With 512 KiB and the internal LCD, the completed file is 548945 bytes. The old `.5140-sram` sidecar is no longer written or read; existing sidecars are left untouched, and the new build should be cold-started before creating a new-format save.

On startup, restore SRAM before POST and consume the appended image while preserving the RTC prefix, so a later hard exit cannot resurrect an old suspend. A one-byte-truncated copy of a proven valid save was rejected, left a 64-byte NVR with its profile intact, and cold-started the probe at `STEP 0`; a subsequent BIOS shutdown saved a valid new image. These are real guest/runtime smoke checks, not isolated CPU or lifecycle unit tests.

Power cutoff is terminal for that emulator instance: late button/alarm activity must not reset the board and invalidate its saved NVR during frontend teardown. Ordinary RTC alarms still run while the VM is running, but automatically starting a closed VM on an RTC alarm would require host/manager scheduling; no such scheduler is provided here.

All three LCD profiles present the same 640×200 binary controller output but with distinct panel colours. Off/background and on/foreground sRGB endpoints, mixed in linear light across 64 optical levels:

| Display selection | Off/background | On/foreground |
|---|---|---|
| `LCD` (original reflective) | `#929C91` | `#515560` |
| `Improved-contrast LCD` | `#A3AD98` | `#494B65` |
| `Backlit LCD` | `#5357A6` | `#B5CECB` |

The backlit panel is effectively the reverse of the reflective panels; that follows from its own endpoints, not from a polarity flag. These are hand-selected healthy-panel approximations from `IBM5140_REF/HANDBOOK_5140/LCD_APPEARANCE.md`, not instrument readings, and they do not model power-off, ambient light, a contrast/brightness control, or panel ageing. 320-mode `01`/`10` remain opposite pixel pairs, not two calibrated intermediate levels.

Panel persistence is modelled as an exponential response in both directions, stepped once per 20 ms frame because the controller is driven at 50 Hz. The time constants start at 100 ms each way: the LGR frame measurement supports roughly 106 ms for darkening on one reflective panel, while lightening and both later panels remain unmeasured tuning parameters rather than IBM specifications. A 100 ms constant gives a 220 ms 10–90% transition. Each pel keeps its own quantized level, so interrupted transitions and software temporal dithering keep their history instead of restarting from the endpoint. Quantizing the level would otherwise stall one level short of an endpoint, so the tables force progress while a pel is short; that costs a bounded one-level-per-frame deviation in the tail. The panel has no separate power-off, backlight-switch or contrast control in the emulator.

A 50×50 native square occupied 100×100 host pixels at 2× scale, with a 1280×400 active rectangle (16:5) by default. The panel is presented as an ordinary 640×200 display: the standard **Force 4:3 display ratio** option applies to it exactly as it does to other 640×200 machines, and no machine-specific aspect handling is imposed. All five external selections cold-booted visibly into BASIC and rendered graphics: 5144 monochrome, 5145 RGB, and old/new/PCjr composite. External selection disconnects the detachable panel's sense input rather than leaving the BIOS drawing to a hidden LCD. Old/new composite colors differed measurably; the PCjr-specific border distinction and physical optical calibration were not established.
