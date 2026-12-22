# Continuous magnetic tracks in 86Box

This build enables a circular medium for 512-byte, image-backed ST-506/ST-412 hard drives. The first controller tested end to end is the AT WD1003. The DLL also exposes a blank medium and a timed pulse interface independent of 86Box. Only MFM/RLL disks use 86D recordings.

## Compact storage and viewer

Current 86D sidecars use the [86H binary format](86H.md). [Convert legacy SQLite recordings](86D.md#migrating-an-older-disk) before mounting them. The historical measurements below describe the 86D database formats.

On the formatted 615 × 4 ST-225 example, 146,617,258 boundaries in 157,440 tiles occupied 2,501,398,528 bytes in the original database and 648,810,496 bytes in the compact copy. The WAL was excluded. The reverse conversion matched the original tile rows and metadata. Exact file sizes vary with the recording. Keep the snapshot separate from the live VM. It is a point-in-time copy.

## Try it locally

Build 86Box with `-DPHYSICAL_STORAGE=ON`. Set these variables before starting the emulator.

| Variable | Value | Effect |
| --- | --- | --- |
| 86BOX_STORAGE_FLUX | tracks | Opt in to continuous MFM or RLL tracks and the faster magnetic solver |
| 86BOX_STORAGE_FLUX | tracks-detailed | Use the more expensive pulse response |
| 86BOX_STORAGE_MODE | realtime or detailed | Set mechanical and sound fidelity separately |
| 86BOX_STORAGE_TRACE | 1 | Log transfers, decoded physical slots, pulse counts and error codes |
| 86BOX_STORAGE_BLANK | 1 | Start new track stores with no imported IDs or data. Only use on disposable media for low-level formatting |

The normal player retains the previous sector path unless a tracks mode is selected. Keep using tracks mode once a VM has been converted. A 26-sector ST-506 geometry selects RLL(2,7). This is a channel selection and does not establish that a given physical MFM drive is qualified for RLL.

Both track modes honor **Hard disks → Properties → Create 86D sidecar**. With the box unchecked and no existing recording, sector writes go to the image. Track-specific details such as interleave, malformed IDs and magnetic damage are lost on unmount. If you also set `86BOX_STORAGE_BLANK=1`, the next mount starts blank again. Enable sidecar creation before formatting if you need to keep those details.

**Keep the disk image and its existing .86d together.** Close the VM before copying. The native journal is part of the sidecar. The sidecar holds the authoritative written arcs. A logical disk image alone loses malformed IDs, ECC discrepancies, interleave, adjacent damage and residual magnetization. Avoid concurrent writers, external changes to the backing image, old players, or toggling to a sector-only mode. Blank origin is recorded on creation. Changing the environment later does not reformat the medium.

## How a transfer works

1. The AT controller schedules mechanical travel, angular wait and field transfer time. It uses READY and SEEK COMPLETE, the requested direction and step timing, write precompensation and the FORMAT TRACK table. Even on the first access after restart, the controller scans recorded IDs in order from the predicted arrival phase. If an ID repeats, the next matching slot wins. The controller caches up to 64 header observations on one track. Writes, coating damage, retention changes and separator changes invalidate the observations. Timing uses a centered nominal header read and projects motion at current RPM. The transfer checks the selected header again under live head conditions.
2. The adapter in physical_st412.h owns sector framing. On a cold legacy track the first uncovered arc takes one backing-image snapshot. The medium reconstructs the requested arcs and finds the incoming domain, walking back across erasures when necessary. Saved tiles supersede imported data even when empty. Writes materialize the entire touched tiles and outgoing splice, including at the index seam. Fully recorded tracks load in one ordered scan without importing the image. An ordinary write replaces a data arc while preserving the header and outer gap. A format writes the whole revolution. A bad-sector mark lives in the recorded ID. No payload fingerprint is used to accept a guest track read.
3. The medium in physical_track.h stores ordered boundaries in 64-bit Q16.48 turns with signed Q15 remanence, transition width and an age origin. PS_TURN is one revolution. There is no filesystem or codeword interpretation here. An arbitrary gate can cross index. Set powered shorter than length to cut the write early. The current rise, field strength, old polarity, pass count and radial footprint determine what changes. Residual fields, partial erasure and multi-track or multi-surface scars survive reopening.
4. Pickup combines nearby tracks and accounts for spacing, local age and offset. The detector passes timed pulses to a separate clock recovery loop. Retry passes can adjust envelope gain and threshold. The AT adapter checks the ID and data field. MFM writes use four WD ECC bytes. An ordinary read can correct one burst up to five bits. READ LONG returns the recorded data and check bytes. WRITE LONG preserves supplied check bytes. Imported legacy MFM records can still pass their two-byte CRC with a zero postamble. RLL uses the existing CRC framing.
5. The host keeps four tracks in the angular cache, capped at 200,000 boundaries each. Each revolution has 64 sparse tiles. Touched tiles and a pending compatibility-image update commit together. The adapter applies and flushes the image write before clearing the pending record. Reopening for write replays an unfinished mirror operation. The writer appends a checksummed transaction to the recording. Without a sidecar, the index keeps the current records in memory.

For a **native magnetic store**, call ps_platter_open with a filename, geometry, bounded track count, writable mode and NULL seed and user arguments. Feed ps_platter_pulses strictly increasing picosecond offsets inside the gate. ps_platter_read_data returns picosecond times relative to the read gate and signed peak voltages at the detector tap. ps_platter_scan exposes the actual stored levels. See ps_port_test.c and ps_platter_test.c for complete examples. The native API requires no sector backing file. The 86Box settings dialog still selects a conventional disk image.

The ST-506 family runs on an internal 48 kHz mechanical clock. Firmware cycles accrue at the selected processor rate. ps_advance_ns can advance without an audio buffer. ps_drive_clone and ps_drive_restore reproduce drive state in process. The medium and host machine must be managed separately.

## Checking a recording

Run `ps_image_bench` in a writable scratch directory with 0 for real-time mode or 1 for detailed mode. It imports tracks, overwrites selected sectors, reopens the medium and checks the result against the expected bytes. The benchmark removes its disposable image and sidecar on success.

An optional second argument runs 1-16 sequential write passes with new data on each pass. Use `ps_image_bench 0 8` for sustained throughput across multiple sidecar syncs. Each line shows sectors per second, p99 latency in milliseconds, pulse checksum, sectors per second including close and maximum operation latency in milliseconds. Use the rate including close when comparing different journal sizes. A short run can leave a disk sync until close.

## Build the standalone C11 library

From the repository root, use a C11 compiler, CMake 3.16 or later, libzstd development files and a build tool. The Windows build used MSYS2 UCRT64 and Ninja.

~~~sh
cmake -S src/storage/physical -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/ps_clock_test "$ROMS/hdd/st506"
~~~

The optional final clock check exercises all four [drive firmware files](https://github.com/neetburst/86Box-DriveDynamics-ROMs). Set `ROMS` to the 86Box ROM root first. The ST-225 firmware reconstruction awaits verification against a dump.

## Scope of the model

- The [Seagate ST-506/ST-412 OEM manual](https://minuszerodegrees.net/manuals/Seagate/Seagate%20ST506%20ST412%20-%20OEM%20Manual.pdf#page=25) describes the interface. The adapter uses command-level timing and a sector-slot search. It does not expose every pin edge or implement arbitrary-position ID acquisition on all boards. Other MFM cards share the media adapter. The selectable XT loop has no board-specific guest validation. Interrupted gates are exposed at the magnetic API. A VM shutdown cannot interrupt every individual pulse of a synchronous PIO transfer.
- The [WD42C22C databook](https://www.bitsavers.org/components/westernDigital/_dataBooks/1992_SystemLogic_Imaging_Storage/26_WD42C22C.pdf#page=24) informs the ECC model. The [WD1002-SHD manual](https://bitsavers.org/pdf/westernDigital/WD100x/79-000004_WD1002-SHD_OEM_Manual_Aug1984.pdf#page=23) informs the 6Ch fill assumption. Specific WD1003 revision behavior remains unverified. Acquisition and tracking follow the two-gain approach in [US4231071A](https://patents.google.com/patent/US4231071A/en). Loop constants are estimates.
- The [ST-506 service manual](https://www.minuszerodegrees.net/manuals/Seagate/Seagate%20ST506%20-%20Service%20Manual%20-%20May82.pdf#page=11) and [EP0129973B1](https://patents.google.com/patent/EP0129973B1/en) inform the clearance and expansion model. Runout, thermal and regulator coefficients are reduced-order estimates. Per-gate speed is held fixed. Continuous head trajectories, progressive stiction and wear, firmware-driven off-track recovery and embedded servo remain incomplete.
- Journal replay recovers complete transactions after an interrupted write. Durability after sudden host power loss depends on the backing storage and its flush policies. Whole-machine rewind, cross-host bit identity, every historical diagnostic and hardware calibration remain unverified.
