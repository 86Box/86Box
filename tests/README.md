86Box tests and benchmarks
=========================
Last updated: 2026-09-11

## Overview

This directory, `tests/`, holds C and C++ tests and benchmarks organized to mirror `src/`. For example, for the Mitsumi emulated device:

Driver:  
`src/cdrom/cdrom_mitsumi.c`

Tests:  
`tests/cdrom/cdrom_mitsumi_test.cpp`
`tests/cdrom/cdrom_mitsumi_benchmark.cpp`

Try to match your code's filename and append the type of test it is.

## Summary of current tests

# IBM EGA secondary display

With GCC and `BUILD_TESTING=ON`, build `ega_secondary_tests` and run
`ctest --test-dir build -R '^EGA.Secondary$' --output-on-failure`.
It checks secondary switch-sense values and monochrome EGA port isolation;
it does not boot a machine or test POST.

# Gravis UltraSound voices

Build `gus_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^gus$' --output-on-failure`.
It sets voices up through the card's ports and checks what the card plays:
a 16-bit sample with a low byte of 0 is as loud as the 8-bit sample of its
high byte, and its low byte counts. The rest of the emulator is stubbed; it
does not boot a machine.

# Everex ISA memory

Build `isamem_everex_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^isamem_everex$' --output-on-failure`.
It exercises the EV-178 controller probe, translation banks, backfill and
installed-memory limits, and EV-158A EMS allocation without overlap with
conventional or extended memory, with stubbed memory mappings and I/O
registration. It does not boot DOS or run Everex software.

# Creative GamePad protocol

Build `joystick_cobra_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^joystick_cobra$' --output-on-failure`.
It checks button-to-wire mappings, mixed Cobra/GamePad-I frames, chain topology,
and gameport isolation.
In the Cobra input configuration, each controller slot has a GamePad model
selector. Slots 3 and 4 chain behind slots 1 and 2 respectively; a GamePad-I
cannot host a chained controller.

# EC 1834 DMA controller (8257)

Build `dma_i8257_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^dma_i8257$' --output-on-failure`.
It drives the 8257 through its ports and through `dma.h`: the EC 1834 BIOS's
register test, refresh and floppy set-up, First/Last, read, write and verify
transfers, terminal count with and without TC STOP, auto load, the page
registers and the CPU clocks charged. Memory, I/O space and CPU are stubs; it
does not boot a machine.

# USRobotics Courier

Build `courier_tests` and `char_courier_sip_tests` with `BUILD_TESTING=ON`, then
run `ctest --test-dir build -R '^Courier' --output-on-failure`.
The first checks the modem's stored settings and the exchange's DTMF receiver.
The second runs the SIP line against a small server on the loopback interface:
signing in, a refused password, calls both ways, sound and hanging up; it is not
built on Windows. Neither needs the modem's ROMs, so neither runs the modem.

# QCOW2 disk images

Build `hdd_image_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^Qcow2' --output-on-failure`.
The tests use the production QCOW2 backend and hard disk image layer on
temporary files: model-based random I/O, metadata growth, backing files,
corrupt metadata, internal snapshots made by `qemu-img`, repair,
subclusters, data files, discard, compressed writes, keeping bitmaps up to
date and relink; encrypted images are refused. With `qemu-img` installed they also check every
image with `qemu-img check` and compare contents with QEMU. See
`tests/disk/README.md`.

# CPU external interrupt polling

Build `cpu_interrupt_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^CpuInterrupt\.' --output-on-failure`.
The tests compare CPU-facing PIC polling with the real controller's pending
predicate across cascaded, non-cascaded and 8018x configurations, and check
APIC live-source and legacy-fallback arbitration with local APIC stubs.
They do not emulate interrupt delivery or measure host performance.

# Dynarec SMC reuse tracking

Build `codegen_reuse_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^CodegenReuse\.' --output-on-failure`.
The tests check that the byte-sized reuse mask requires exactly the configured
number of right shifts, stays zero after payment, and preserves the restored
and unrolled block thresholds. They do not execute generated code or measure
host performance.

# Dynarec register shifts by CL

Build `codegen_shift_cl_tests` with `BUILD_TESTING=ON` and `DYNAREC=ON`, then run
`ctest --test-dir build -R '^CodegenShiftCl\.' --output-on-failure`.
The tests use the production translators for all register operands and
supported shift/rotate encodings at 8, 16 and 32 bits. They check translation
with zero and nonzero compile-time counts, including the first instruction
in a block, and verify a local zero-count branch and conservative lazy-flag
state at the join. Carry rotates retain their existing fallback.
These are IR-generation checks, not generated-code execution tests.

# MMU page translation

Build `mmu_translation_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^PagingModes/MmuTranslationTest\.' --output-on-failure`.
The tests link the production memory implementation and exercise ordinary and
PAE page walks, accessed/dirty updates, missing entries, supervisor write
protection, user permissions, large pages and preservation of prior aborts.
These are translation/state checks, not host-performance measurements.

# Network packet buffering

Build `network_queue_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^network_queue$' --output-on-failure`.
The tests exercise the shared queues, scheduler and SLiRP receive callbacks
with timer, mutex and backend stubs. They cover bounded 255-frame capacity,
wraparound, overflow counters, failed-swap ownership, burst retention,
partial deferred merges, FIFO ordering, backend wakeups and unchanged
16-frame batches and link pacing. They do not measure guest SMB throughput.

# Realtek RTL8139C+ receive flow control

Build `rtl8139_rx_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^rtl8139_rx$' --output-on-failure`.
The test checks that, in C+ mode, a frame arriving with no guest-owned
receive descriptor is refused for later retry instead of being counted as
missed and discarded.

# Realtek RTL8139C+ timer

Build `rtl8139_timer_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^rtl8139_timer$' --output-on-failure`.
The tests use the NIC's private timer implementation and the real timer engine,
with PCI interrupt stubs. They cover counter polling without interrupts,
match deadlines, wraparound, disabling/reprogramming interrupts, counter reset,
clock halt/resume, guest TSC rewrites, speed changes, fractional PCI periods,
late callbacks, and idle callback frequency. They are isolated regressions,
not guest-driver integration tests or a host-performance benchmark.

# TEAC CD-55A

The `mke_cdrom_tests` target includes Panasonic regressions and TEAC protocol
tests. Run `ctest --test-dir build -R '^(Mke|Teac)Test\.' --output-on-failure`.
The optional `cdrom/teac_cda_smoke.py` boots external TEAC DOS drivers against
Creative, standard Panasonic, TEAC 8-bit and TEAC 16-bit interfaces. It checks
exact ISO/BIN file copies and optional CD-DA/MSCDEX operations and PCM output.
See [TEAC hardware and validation notes](../doc/hardware/teac-cdrom.md) for
setup, required external images and validation limits.

# Creative CD-200 / FUNAI CD200F

The `mke_cdrom_tests` target also exercises the seven-byte CMD2 protocol on
both MKE adapter layouts, including the packets used by CRCCD2.ADD in
CRCCD2.ZIP. Run `ctest --test-dir build -R '^(Mke|Mke2|Teac)Test\.'
--output-on-failure`. These are isolated device tests with mocked media and
timers. The optional `cdrom/cd200_smoke.py` boots external Creative DOS
drivers and checks exact CD file copies on both adapter layouts for either
drive model. See [CD-200 protocol and validation notes](../doc/hardware/cd200-cdrom.md)
for the archive evidence and the limits of guest-driver validation.

# NEC uPD7220 display controller

Build `vid_upd7220_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^Upd7220$' --output-on-failure`.
It runs the EC 1834 COL adapter's sync settings and checks SYNC, CURS and WDAT
side effects, the raster lines open to DMA, latched display areas, and wide
display with a text cursor. It compares the WDAT fill and DMA rates with those
measured on the real adapter. The PC-98 graphics tests cover the rest of the
controller.

# EC 1834 COL adapter

Build `vid_ec1834_col_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^EC1834.COL$' --output-on-failure`.
It sets every BIOS video mode through the ports as the BIOS does and compares
each dot of the picture with one worked out from the video RAM: attributes,
blinking, the cursor, colour selection, display areas, wrap and zoom. It also
checks the character generator loader, the status bits the power-on test polls,
the frame rates, the plane selection and DMA in both directions. Run by hand
with a directory, and optionally a 4 KB font, the program writes a PPM picture
of each mode there. Snow and CPU wait states are not covered.

# WD90C31 graphics

Build `wd90c31_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^Wd90c31\.'` for register, BitBLT, host-transfer and hardware-cursor checks. The optional `video/wd90c31_bios_smoke.py` runs the supplied option ROMs in a complete SDL emulator using a synthetic AT BIOS. See [the WD90C31 hardware notes](../doc/hardware/wd90c31.md) for ROM paths, commands, tested modes and validation limits.

# Shared SVGA core

Build `svga_core_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^Svga\.' --output-on-failure`.
The tests compare the renderers of `vid_svga_render.c` and the memory access
functions of `vid_svga.c` with frozen copies of themselves in
`tests/video/svga_ref/`, on random card states: the pixels of the line and of
its neighbours, display memory, the changed pages, the latches, the bus time
and the rest of `svga_t`. They are for optimisation work, which must not
change any of these; they keep the quirks of the copies and are not a hardware
reference. A change of behaviour that is intended has to be made in the copy
as well. `--seed`, `--cases` and `--only` widen or narrow a run, and a failure
prints the state it happened in.

`svga_render_benchmark` is built on request
(`cmake --build build --target svga_render_benchmark`). It times each renderer
and the slow-path memory accesses, the frozen copy next to the current code.
It measures performance and is not a correctness test.

`rgb528_tests` does the same for the renderers of the IBM RGB528 RAMDAC, on
random formats, port widths and swaps; `--benchmark` times them instead.

# S3 911/924 display

Build `s3_display_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^S3.Display$' --output-on-failure`.
The test covers 800x600 and 1024x768 planar BIOS and accelerated Windows 3.x
16-color display states, accelerator drawing, packed pixel uploads/readback,
scanline pitch, rendered pixels and cursor colors, plus VGA, 256-color,
high-color byte-lane and later-chip controls. It uses the HP C.02.02 BIOS and S3 Windows
driver register values; it does not require ROMs or a Windows installation.

# ATI Mach64

Build `mach64_accel_tests` and `mach64_3d_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^Mach64\.'`. Both include the source they test, for its private functions.

`video/vid_ati_mach64_accel_test.c` runs the draw engine's FIFO thread on the test's own thread. It checks the color compare of transparent blits as the 3D Rage II+ DirectDraw driver writes them, `DP_SET_GUI_ENGINE` and the scissors it opens, the overlay's ECP clock division, source edges and YUV blends on the VT2 and the GT-B, and the GT-B's engine timing: its 48-entry FIFO, a CPU write waiting on a full FIFO, the clocks from the PLL, the display's share of the memory and the memory costs of ATI's method (RAGE PRO Programmer's Guide 7.9.7).

`video/vid_ati_mach64_3d_test.c` stubs the draw engine FIFO, the timing model and the render threads, so its card draws on one thread. It checks the 3D registers' fixed-point fields, the texture palette and keys, the texel path's packed forms (the 2x2 filter's blend two components at a time, every 16-bit texel unpacked through the expansion tables, and reads that wrap at the end of video memory), mip level selection, YUV and the scaler, then 1,077 draw cases through the registers against the whole frame and Z buffers: triangles of two trapezoids in ARGB1555, RGB565 and ARGB8888, shaded, textured and additive, in both directions and clipped; all eight Z tests; texel keys, alpha masks and the destination compare; the `DST_BRES_LNTH` commands of RRG-G02700 4-46; signed scissors; color and Z fields that wrap; textured lines; bilinear texel centers; and eight register streams of ATI3DCIF 4.03.2510's triangle setup against the color and depth planes of their vertices. The expected images are closed forms, not the engine's own helpers. The tests establish the documented register behavior and the engine's consistency, not the chip's undocumented rounding or dither.

# 3dfx Voodoo LOD log2

Build `voodoo_lod_log2_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^Voodoo.LodLog2$' --output-on-failure`.
The test includes `vid_voodoo_render.c` for its private functions and checks
the table log2 behind the LOD against libm's `log2()`: the table itself, exact
powers of two, every table entry and the double just below it, and a million
random samples over 129 octaves, each within the error bound the code claims.
It also checks that the 8.8 LOD made from it differs from libm's by at most
one step, and rarely. It does not render anything.

# ATI Rage 128

Build with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^Rage128\.'`. The tools live in `video/rage128/`, one directory each; each directory also builds on its own with its `build.sh`, and its README covers the options. The register and replay tools compile the device sources with host stubs; all of them need GCC or Clang. See [the Rage 128 hardware notes](../doc/hardware/ati-rage128.md) for the boards and their ROMs, what the device models, the render lanes and the environment switches.

`Rage128.Registers.Stock`, `Rage128.Registers.JitVerify` and `Rage128.Registers.GpuVerify` run the register harness (`video/rage128/reg-harness`): the device instantiated on the host, driven through its register, PCI and command-processor handlers, with register readback, reset state and 2D and 3D output checked against the RAGE 128 documentation and the open-source drivers. Fence-order vectors check scratch fences and read-pointer retirement behind deferred draws, including starvation and a resumed draw that keeps the released pointer position. JitVerify compares every span the JIT compiles with the interpreter; GpuVerify compares every GPU segment with it, and the queued 2D operations and composed overlay frames with the CPU path; it needs a Vulkan device: a failed backend start-up check exits 77, which CTest reports as skipped, and `R128_GPU_REQUIRE=1` makes that check a failed row instead. A backend that passes the check and then fails inside the device is a failure, and a build without the Vulkan headers skips the GPU vectors. Some rows measure wall-clock timing, so the three run alone, and a heavily loaded host can still skip or fail them. The harness is a regression tool, not a hardware reference: a pass means the device still behaves as documented and as established before.

`Rage128.JitHost` runs the JIT host harness (`video/rage128/jit-harness`): the ARM64 span emitter, and on an x86-64 host the x86-64 one too, compile a fuzzed matrix of draw states, the blocks the host can execute run on synthetic buffers, and every pixel is compared with a C copy of the interpreter's pixel loop. The full run takes about 20 minutes on one core of an arm64 Mac and about 35 on an x86-64 workstation; `shard.sh` in that directory splits it across cores.

`Rage128.GpuKernels` runs gputri (`video/rage128/gpu`): the production SPIR-V span-shading kernel (all twenty variants) on the host's Vulkan device against a C copy of the interpreter, plus fault injection that every span variant must detect. The 2D and overlay kernels are checked by GpuVerify. It needs the Vulkan loader and `glslc` to build, and reports skipped on a host with no Vulkan device. `fdivtest` in the same directory checks the kernels' correctly rounded divide.

The replay harness (`video/rage128/replay-harness`) is a tool: it replays a command stream recorded with the emulator's `RAGE128_CAPTURE` environment variable through the device sources, offline, so a fix can be tried against a recorded session without running the guest. `Rage128.ReplaySynth` generates its three synthetic captures (`synth/`, Python 3), replays them and checks their pixels, so the example that needs no recorded session keeps working.

# Mitsumi

The Mitsumi tests exercise the device implementation in isolation using mocked CD-ROM, DMA, interrupt and timer dependencies. They are device-level unit tests, not full-emulator or guest-driver integration tests. The benchmark measures performance and is not a correctness test.

# FDC Read ID

Build `fdc_read_id_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^FdcReadId\.'`.

The tests use the real FDC/FDD/IMG/D86F path to check immediate missing-head errors and normal bitstream Read ID completion in DMA and non-DMA modes. They adapt host timers, interrupts and file services; Read ID has no DMA payload, so this is not a DMA-transfer test. The fixture includes FDC/FDD as C-in-C++ for private device access, compiles IMG/D86F/FIFO/CRC as C, and uses portable filesystem temporary directories.

The same fixture checks zero-step SEEK completion with `FDC_FLAG_IRQ_ON_NOOP_SEEK` enabled and disabled, including the DOR interrupt gate and successful Sense Interrupt Status without head movement. The default retains the polled compatibility behavior introduced by commit `e140db7d1` for 386BSD and 1B/V3. The Convertible opts into interrupts because its BIOS power-on recovery waits for IRQ6 even when restoring cylinder zero.

# EC 1834 floppy disk adapter

Build `ec1834_fdc_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^ec1834_fdc$'`.

The tests replay the port sequences of the EC 1834 BIOS of 9 December 1988 on the adapter's own registers (3F0h, 3F1h, 3F4h, 3F6h): reset and sense interrupt, specify, recalibrate, seek, read ID, read, verify, write and format, on generated 720 KB images and on 360 KB images with double stepping. The BIOS also formats the track between two tracks of a 360 KB disk, which must leave the image alone. They also cover the interrupt and DMA gate, the configuration switches, a missing drive, an empty drive, write protection and the fourth drive. The 765 core, the drives and the image code are the real ones; DMA channel 2 is a small model, and the ROM itself is not needed.

# Cartridges

The cartridge tests compile `src/device/cartridge.c` as C and exercise raw and headered image loading, replacement/ejection, overlap and address bounds, and hard-reset reloads. They use real temporary image files with a small external-memory mapping adapter; they do not emulate CPU execution, RAM/BIOS arbitration, or the real memory mapping cache.

Build the `cartridge_tests` target with `BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R '^CartridgeTest\.'
```

# Raw floppy images

Build `img_track_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^ImgTrack\.'`.

The tests check consecutive 40-cylinder image placement in ordinary 3.5-inch 720KB/1.44MB drives, preserved 5.25-inch double stepping, physical-cylinder reload after formatting, and invalid-track/sector isolation. Both flux and turbo paths use real FDC/FDD/IMG/D86F code, with an in-memory DMA transport and host-service adapters. Backing-file comparisons verify formatted contents and unchanged neighboring sectors. The fixture includes FDC/FDD as C-in-C++ for private device access, compiles IMG/D86F/FIFO/CRC as C, and uses portable filesystem temporary directories; it does not emulate a complete machine or physical floppy hardware.

The generic raw-image path does not enable machine-specific skipped-track layouts. A 360KB image alone is not an opt-in to double stepping on 3.5-inch hardware.

In the JX integration, selecting a PC JX machine explicitly enables skipped-track placement for eligible 360KB media and 3.5-inch drives: image cylinders occupy even physical tracks, with odd tracks blank. `PcjxFloppy.PlacementIsScopedToMachineAndEligiblePhysicalDrive` checks the machine-selection boundary on both 720KB and 1.44MB drive types, in flux and turbo modes.

# PC JX board and video

Build `pcjx_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^(PcjxBoard|PcjxFloppy|PcjxNativeVideo)\.'`.

The board tests exercise independently effective decoder-register writes, CPU memory access while display resources are masked, cartridge routing, VP1/VP2 register and display-page separation, and emulated raster feedback. Native-video regressions cover CPU font decoding and ROM protection, gaiji aliases and display persistence, paired full-width codes, font byte lanes, independent CPU/display pages, pre-palette mixing, and combined bitplanes. The fixture includes the board and video implementations with host-service adapters and synthetic glyph data; it does not boot a BIOS or authenticate ROM images.

JX video uses its own `pcjx_video_t` state and `src/video/vid_pcjx.c` implementation. Ordinary PCjr video remains in `src/video/vid_pcjr.c`, without JX-specific branches or state.

The single PC JX machine has three BIOS profiles with fixed video hardware: both English profiles (1985 and 1986) always omit native Japanese video and its font resource; the Japanese profile always includes them and requires the Kanji image for availability. There is no native-hardware override, and stale configuration keys cannot change the BIOS profile's hardware. The standard Display panel shows a disabled **Internal device** selector and a disabled Configure button, following the existing board-owned fixed-video convention. Native hardware adds VP2 rendering, CG2 font access, 2 KiB writable gaiji RAM, and VP1/VP2 mixing including combined 640×200×16 graphics. This does not add the separate optional VP3 extension card.

The native loader requires `machines/ibmpcjx/5601_JBA_JFC_KANJI_PATCHED.BIN`, a checksum-corrected 224 KiB CPU-aperture image. BIOS availability checks require the same filename; there is no old-name fallback or migration. This is not the 128 KiB physical ROM layout described by IBM; the format alone does not establish the physical ROM revision or acquisition method. The image ends at virtual address `B7FFFh`; the unavailable tail reads `FFh`. The loader neither substitutes a host font nor patches bytes at runtime.

The patched resource changes three bytes from the preserved original: file offsets `10FFFh` (`00h` → `5Ah`), `1101Fh` (`00h` → `58h`), and `11FFFh` (`00h` → `5Ah`). These are the last bytes of unassigned Shift-JIS slots `887Fh`, `8880h`, and `88FFh`, not defined glyphs. All four module checksums become zero, and the patched image's SHA-256 is `c175adb334ac3eecca8350861ace1f126d2277ed091452a8b9ba8fc39ea24756`. All defined Shift-JIS/CP932 glyphs and the single-byte bank remain byte-for-byte unchanged. Arbitrary software can still address the unassigned slots; this is a deliberate checksum workaround, not an authenticated replacement ROM.

Earlier native macOS smoke runs with the unpatched image reached I-BASIC 1.02, displayed `日本あ`, completed a BIOS gaiji write/read comparison and displayed the resulting glyph, and rendered all sixteen color bars using BASIC `SCREEN 6`. Both English BIOS profiles reached BASIC with the font device absent. The unpatched font image fails three documented module checksums (`A6h`, `A8h`, `A6h`, expected zero), and cold POST reports `ERROR K`; a delivered Enter continues to BASIC. With the checksum-corrected image, a cold boot reaches I-BASIC 1.02 without `ERROR K` or keyboard input, and BASIC displays `星日本あ`. These observations establish exercised emulator behavior, not authentic ROM provenance or a complete hardware qualification.

For full-emulator profile verification, boot both English profiles with a stale `native_video = 1` entry and the Japanese profile with a stale `native_video = 0` entry in the machine's configuration section. English profiles must still omit the native font device, and Japanese must still expose it. With the Kanji image unavailable, both English profiles must remain available while Japanese must not. Check that machine configuration offers BIOS Version and Clock option but no native-video selector, and that Display shows the disabled Internal device selector and Configure button. The isolated board/video fixtures do not substitute for these profile-loading and UI checks.

Delivery verification on Linux ARM64 (Debian trixie Docker, GCC 14.2) and native macOS ARM64 passed all 42 board/video, floppy, and cartridge tests. Both runs had six failures in the separate 15-test Mitsumi suite; the same six failures reproduced on untouched upstream `c9b1d449ce`. The installed Release application booted all three JX profiles with opposing stale native-video settings, and its disabled Internal device controls were checked through native accessibility and a screenshot.

A live Japanese POST trace with the unpatched image passed the first 32 KiB checksum, then failed the next module with `AL=A6h`, producing diagnostic `2701` (`ERROR K`). All 224 KiB read through the CPU aperture matched the loaded file byte-for-byte at the checksum breakpoint. This rules out byte corruption in that exercised mapping, not a font-revision or image-representation mismatch. The Technical Reference's printed page C-13 (PDF page 493), “Kanji ROM address calculation,” illustrates code `90AFh` (星) with a different raster: its row-six left byte at `A15ECh` is `1Fh`, while the image has `00h`. That comparison is not proof that one glyph causes the module checksum failure; the illustration may be schematic rather than a byte-exact font specimen.
The tests use the real FDC/FDD/IMG/D86F path to check immediate missing-head errors and normal bitstream Read ID completion in DMA and non-DMA modes. They adapt host timers, interrupts and file services; Read ID has no DMA payload, so this is not a DMA-transfer test. The fixture follows the C-in-C++ device-test convention and uses POSIX temporary-directory helpers.

# IBM PC Convertible (5140)

Native full-emulator acceptance uses the unmodified IBM BIOS, the 4.77 MHz 80C88 (`cpu_family = 80c88`), 512 KiB RAM, and the two fixed 720 KiB drives. Keep the Marty CPU and new BIU disabled. These guest checks are separate from the isolated PC JX/FDC fixtures and do not qualify other RAM sizes or CPU engines.

The 80C88 uses the shared 8-bit 808x interpreter. Its IRET interrupt-shadow and taken-branch timing changes are compatibility isolation, not established CMOS-only silicon differences; other CPU models retain their previous behavior. Five-clock I/O and stop-clock handling additionally require the Convertible board. Select `80c88` directly; no Convertible CPU migration or compatibility shim is provided. Ordinary XT machines reject the new package.

The model cutover passed original-ROM POST, DOS boot, and `DIR B:`. A BIOS-valid soft-power save preserved a DOS environment variable across separate emulator processes. An ordinary 8088 XT also booted DOS and completed `DIR B:`; the CPU-only contribution independently built and booted an XT after rejecting an ineligible `80c88` configuration. These checks do not qualify the dormant Marty engine or establish broad legacy CPU timing compatibility.

The ARM64 Qt 5 runtime reached the DOS 3.20 `A>` prompt, resident BASIC C1.10 without media, and the StartUp 1.01 menu. Unmodified POST passed the native PIC, all three PIT counters, DMA channels 1–3, keyboard controller, RAM, both floppy drives, and the onboard printer transmitter's register, buffered 8N2 loopback, and IRQ7 checks. DMA channel 0/PIT channel 1 do not generate motherboard refresh.

Advanced Diagnostics 1.11 exercised the system board/clock, 512 KiB memory, a keyboard subset, LCD attributes/fonts/graphics, and drive B sequential seek, random seek, and nine-sector verification on a writable scratch image. This is not a complete keyboard matrix or optional printer/modem/serial qualification; no such peripherals were installed.

Known failure, reproduced on the final build: drive B **Speed Test** reports `0611 TIME OUT ERROR DRIVE B`. Reproduction: Run Diagnostic Routines, confirm the installed-device list, Run Tests One Time, select `6`, enter `4,b`, and confirm a writable scratch disk. The power-qualified drive-select correction did not resolve this diagnostic; ordinary boot/read and the separate seek/verify checks are not evidence that rotational-speed qualification passes.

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

# Cartridges

The cartridge tests compile `src/device/cartridge.c` as C and exercise raw and headered image loading, replacement/ejection, overlap and address bounds, and hard-reset reloads. They use real temporary image files with a small external-memory mapping adapter; they do not emulate CPU execution, RAM/BIOS arbitration, or the real memory mapping cache.

Build the `cartridge_tests` target with `BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R '^CartridgeTest\.'
```

# EC 1834 system board

Build `kbc_ec1834_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^kbc_ec1834$'`.

The tests build `src/device/kbc_ec1834.c` with the real 8255 of `src/ppi.c` and mocked timers, interrupts and I/O bus. They cover the DIP switch S1 readout, ports B and C, the `/IOCHCK` latch with the NMI address register and the NMI mask, and the keyboard: reset handshake, acknowledgement through PB7, KBCLK hold and the 16-byte FIFO.

# EC 1834 serial adapter (ASK)

Build `serial_board_ask_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^serial_board_ask$'`.

The tests drive the adapter through its ports, with the real Z80 SIO and 8255 and mocked timers and interrupts: the way DCP's ASKORG detects it, the loopback of the test mode, formats, transfers and modem lines of an attached host port, the FIFO overrun, interrupt vectors, priorities and the return from interrupt, the counters, and the ports of the primary and the secondary adapter.

# EC 1834 memory expansion

Build `isamem_ec1834_tests` with `BUILD_TESTING=ON`, then run `ctest --test-dir build --output-on-failure -R '^isamem_ec1834$'`. It checks the bank switch at 1E8h.

# MicroTouch

The MicroTouch tests exercise `src/device/mouse_microtouch_touchscreen.c` in isolation against the MicroTouch Touch Controllers Reference Guide: serial port, timers and host mouse are mocked, commands go in byte by byte and each byte slot of the controller's transmit timer is stepped by hand. They cover the data formats (Tablet, Decimal, Hexadecimal, Binary, Zone, Raw), the operating modes (Stream, Point, Down/Up, Polled, Inactive, Status), calibration acknowledgements, NOVRAM settings across a power cycle, Restore Defaults and the status commands.

Build `mouse_microtouch_tests` with `BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R '^MicroTouch\.'
```

# Sony CDU31A / CDU33A

Build `sony_cdrom_tests` with `BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R '^SonyTest\.'
```

The nineteen tests exercise the Sony and Sony/Creative interfaces through public
I/O handlers, with mocked image access, timers, PIC and DMA. The separate
`tests/cdrom/sony_slcd_smoke.py` boots external DOS drivers in an isolated VM
and compares copied ISO files byte for byte. See the
[Sony hardware guide](../doc/hardware/sony-cdrom.md) for prerequisites, resource
settings, the five-version driver matrix, and validation limits.

# IBM PC 730/750 power controller

Build `ibm_pc700_power_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build --output-on-failure -R '^IbmPc700PowerTest\.'`.
The tests drive the controller through ports 48h-49h the way the LQKT47A BIOS
does: command framing, the power-off command, the BIOS's flag check, the wake
reason reported at power-on, variable writes, and the status bit's busy time
and heartbeat.

# CPU cache and TLB diagnostics

Build `cpu_tr_tests`, `cpu_cache_tests` and `vect486n_tests` with
`BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R 'Cpu(Tlb|Cache)Test\.|Vectra486nBiosTest\.'
```

The six TLB tests exercise production TR6/TR7 accesses, including the HP
Vectra 486N POST patterns. Thirteen cache tests exercise production CPU and
memory dispatch: line fills, eviction, write-through, CR0.CD/NW, PCD and page
walks, partial and cross-line/page accesses, DMA snoops, write protection,
TR3-TR5 cache-as-RAM, and the VLSI cacheability register decoder. The three
BIOS-patch tests check the guarded 486N cache-test bypass, its checksum and
branch target, and rejection of unrecognized images.

These do not prove that the Vectra boots. See the
[experimental machine notes](../doc/hardware/hp-vectra-486n.md) for scope,
performance limitations, and remaining hardware/firmware requirements.

# INI configuration parser

The `ini_tests` target exercises `src/utils/ini.c` on its own, with host stubs
for file opening and UTF-16 conversion. It reads temporary files with section
and entry names too long for their 128-byte fields. Build with
`BUILD_TESTING=ON`, then run:

```sh
ctest --test-dir build --output-on-failure -R '^Ini'
```

Build with AddressSanitizer to check the long-name cases for memory errors.

# Mach64 BIOS monitor detection

`Mach64.Display` checks the on-chip DAC comparator used by ATI BIOS CRT
probing, from CT through VT/GT-B (including the Rage Pro family), and its
read-only output bit. It preserves external-RAMDAC GX behavior. This helper
regression complements the boot and Windows driver tests; it does not model
analog monitor voltages or replace end-to-end display testing.

`Mach64.Palette` also checks Rage Pro `SCALE_OFF_ACC` bitmap expansion
after a palette-cache upload has left a different source and accumulator
state. It checks CI8 output pixels and byte, word and dword register writes.

# cdrdao TOC images

Build `cdrom_mcn_tests` with `BUILD_TESTING=ON`, then run
`ctest --test-dir build -R '^TocTest\.' --output-on-failure`.
The tests load generated `.toc` images whose sectors carry their own position
in the file and check track starts, the lead-out and the sector each LBA reads.
They cover `DATAFILE` lengths given as MSF or bytes, `#byte-offset` arguments
that split one file into tracks, `FILE` starts given in 4-byte samples, CR/LF
line ends, and rejection of offsets that are not whole sectors. They do not
cover WAVE audio files, CD-TEXT or multi-session TOC files.

# WD33C93B controller and SC-98II adapter

`tests/scsi/wd33c93b_test.c` exercises the independent B controller against
physical-bus fixtures: fast-sync eligibility and programmed timing, latched
RAF/revision and explicit protocol-fault termination, FFE direction status
and 12-byte FIFO draining, Set IDI, Identify/tag/tag-ID wire order, and the
Select-without-ATN service-required status for the command phase (`8Ah`).
`tests/scsi/sc98_test.c` exercises the SC-98II board with that core.

Configure either standalone directory with CMake (Debug or Release) and run
its CTest target. The suites report `WD33C93B: 3524 checks, 0 failures` and
`SC-98II: 1081 checks, 0 failures`. The board checks also cover the BIOS
variant selectors, the None ROM address, and board operation without a mapping.
These check the documented functional subset; they are not a conformance claim
for every WD33C93B target-mode command, queued concurrent I/O, or nanosecond
bus timing.
