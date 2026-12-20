# ImmersiveDynamics SCSI disks

Select a SCSI hard disk, a speed preset and **Automatic** audio. The drive
is attached after the SCSI controller resolves the preset. The mechanical
clock, position, winding currents and enclosure drive sound in both modes.
A manual audio profile overrides the mechanism. Mute leaves the model active.

## Seagate ST-225N

The ST225N preset uses the 512-byte format. The 615 × 4 × 17 geometry in
86Box is a physical approximation. The original controller reserves sectors
for defects and advertises 41,720 usable blocks. Existing images retain
their own size. The MFM ST-225 controller ROM is incompatible.

Place these two optional files under `roms/hdd/scsi/` in any 86Box ROM root.
`86BOX_STORAGE_ROMS` can instead point directly to their directory.

| File | Bytes | CRC32 |
|---|---:|---|
| [st-225n_80022-501.bin](https://github.com/schlae/HardDriveInfo/tree/main/st225n/firmware) | 4096 | 0440ff23 |
| [firmware_track_marker_7.bin](https://bitsavers.trailing-edge.com/pdf/seagate/scsi/ST-225N/) | 8192 | 72a61eed |

The 10 MHz 8051 runs from reset. The original ROM tests its controller
registers, SRAM and buffer, drives P3.1/P3.4, watches index on P3.0 and
locates the negative service cylinder. A reduced Adaptec register model
supplies sector IDs and service data. The processor copies 32 sectors into
SRAM starting at 4000h. The engine verifies that copy before running the
overlay. The diagnostic at 4176h seeks to 512, 60 and the saved cylinder.
This model starts on cylinder zero. Its 1,070 clock edges include reversals.

86Box implements SCSI commands and image I/O. At the overlay idle boundary
41A7h, requested cylinders go to the seek handler at 4BA1h through its
27h–29h mailbox. The data separator, SCSI arbitration, defect map and
alternate overlays are outside this processor model. No user image sectors
are used as firmware. Missing or incompatible files select a reduced
three-seek controller. A watchdog also switches to that controller if the
processor fails to complete a move at speed.

See the [ST-225N Rev H manual](https://bitsavers.trailing-edge.com/pdf/seagate/scsi/ST-225N/36015-001H_ST225N_Product_Manual_19860210.pdf)
§§1.2–1.3, figure 1 and §2.6, and the [20427 schematic](https://github.com/schlae/HardDriveInfo/blob/main/st225n/20427/st225_20427.pdf)
sheet 2. Figure 1 places the current drop near 10 seconds. The inferred
spindle load targets this transition. The subsequent seek timing comes
from the processor and simulated medium.

## Cheetah 18LP with IBM B227

Select **ST39103LW**, **ST39103LWV**, **ST318203LW**, or **ST318203LWV**
and **Automatic** audio. Install the original 275,456-byte `b227.lod` in
`roms/hdd/scsi/` under an 86Box ROM root, or point `86BOX_STORAGE_ROMS`
directly at its directory. The loader verifies the container and the two
payloads. With no valid file the model below still works. The Ultra160
ST39133 and ST318233 presets do not accept this firmware.

The [IBM update CD](https://public.dhe.ibm.com/eserver/xseries/Jun07/ibm_fw_scsi_hdd_v119_anyos_i386.iso)
contains this OEM revision. The SHA-256 of the load file is
`848688a5647bf9a6f64e3c85a4b46b703f955f11ecd51daf4a07dd0fdaf91dab`.
The 18LP identifiers match its model table. Retail board revisions can
differ. The engine executes the 256 KiB main image from offset 0x3400.
The 12 KiB auxiliary record at 0x200 is validated and retained. Its
overlay loading conditions have not been established.

### What drives the mechanics

* The [C166 interpreter](https://www.keil.com/dd/docs/datashts/infineon/c166ism.pdf)
  starts at 00:0000. It reaches 09:677E through the ROM's own bank switch.
  The board models banked flash, RAM, GPT timers, interrupts, cache-line
  transfers, sequencer memories, serial transmit timing and a servo mailbox.
  The 25 MHz clock, peripheral delays, address decoding and jumper mapping
  are inferred. Instruction timing omits bus contention and pipeline stalls.
* The board uses the automatic motor start jumper configuration described
  in the [18LP manual](https://www.seagate.com/support/disc/manuals/scsi/83329400f.pdf).
  The motor stays inhibited until B227 issues 0x0100 at the servo port.
  The spindle loop generates winding current, torque, RPM and vibration.
  Completion depends on simulated lock. The split-byte service seek
  writes the head and cylinder fields and waits for mechanical settling.
* Factory service tracks and the separate servo processor are incomplete.
  The first service movement comes from the booting CPU. Subsequent
  per-surface calibration and READY qualification use the mechanical
  model. The startup CPU is parked at READY. Stopping retracts the head
  and brakes the motor. Starting again resets the board.
* For host seeks, 86Box supplies an already translated position.
  An isolated C166 task starts at 00:419E with the CDB opcode and
  cylinder in scratch memory. It runs B227 through the final A031
  write. A032/A033 supply the actuator target. Firmware execution counts
  toward the 200 µs command budget. This adapter assumes head zero, no remapped defects
  and preserves sub-track offsets. It does not execute the full SCSI bus
  stack. Audio uses the same winding and actuator forces as other drives.

With `86BOX_STORAGE_TRACE=1`, ROM 2 means C166 execution. Signal bits
1, 2, 4 and 8 indicate a spindle latch, boot seek, firmware READY and
host seek dispatch respectively. The modeled READY phase does not set
bit 4. A CPU fault or watchdog timeout releases control to the model.
The guard limits are four seconds for a missing motor command and
35 seconds for incomplete startup. A mechanical stall still blocks READY.

For local regression testing, run `ps_scsi_test path/to/b227.lod` or
set the standalone CMake cache entry `PS_B227_IMAGE` to that file.
The optional `cheetah_b227` test covers both fidelity modes, real
startup, the service seek, read and write dispatch, snapshot isolation
and agreement between live travel time and seek prediction.

## Voice-coil models

The Cheetah 18LP mechanism uses the 9,801 accessible cylinders per surface
and 10,016 RPM on page 9 of the [Seagate manual](https://www.seagate.com/support/disc/manuals/scsi/83329400f.pdf).
Image geometry and the host's mapping of LBAs to zones remain unchanged.
Read and write moves use different velocity limits, loop bandwidth and
settling criteria. With command processing, the typical one-track,
average and full-stroke times are 0.7/5.4/12.2 ms for reads and
0.9/6.0/13.2 ms for writes. These are calibration targets. Actual travel
ends when the actuator settles. On nonsequential transfers the controller
uses the predicted phase at lock, the sector offset in its zone, and
one sector of transfer time. Factory skew and interleave are unknown.

The fallback uses **behavioral firmware**. A diagnostic delay precedes
current-limited spinup. Calibration accumulates spindle turns while tracking
is locked. RPM loss or tracking failure interrupts qualification. The
calibration radii, pass counts, electrical parameters and inertia are
estimates. Normal actuator travel uses the 86Box preset.

| Preset | Evidence and limits |
|---|---|
| IBM DPES30540, DPES30810, DPES31080 | [Deskstar XP OEM spec](https://www.ardent-tool.com/IBM_HD/dpes_spw.pdf) §§3.3.6, 4.1, 11.20.1. Typical power-on to ready is 10, 12 and 12 seconds, including diagnostics, servo checks and a seek. |
| Seagate ST39103/39133 and ST318203/318233 | [Cheetah 18LP manual](https://ftp.hydata.com/Downloads/scsitools/scsitools.Lite/Resources/LOD_FactoryMadeLOD-Files/Seagate/Cheetah-18LP/Cheetah-18LP-SCSI-Product-Manual.pdf) §4.3 and figures 3–6. Separate pack acceleration, restraint release and adaptive calibration. The 30-second specification is a bound. |
| Quantum Atlas V XC09L011, XC18L011, XC36L011 | [Atlas V datasheet](https://www.seagate.com/staticfiles/maxtor/en_us/documentation/data_sheets/atlas_v_datasheet.pdf) gives 7,200 RPM, 1/2/4 disks and 2.2 A peak on 12 V. Time to ready is estimated. |
| NEC D38xx and D58xx | Existing 86Box RPM and travel ratings. No verified startup curve or firmware. The family estimates are provisional. |

## Commands and checks

START STOP UNIT controls the spindle asynchronously. Both IMMED settings
return command status immediately. A stopped disk reports sense 02/04/02.
Set `86BOX_STORAGE_SCSI_READY=1` to require physical readiness and report
02/04/01 during startup. This is optional because some BIOSes scan once.
INQUIRY, REQUEST SENSE and START remain available during startup. Enable
`86BOX_STORAGE_TRACE=1` to see phase, ROM selection, PC, overlay and pulses.

Build the standalone engine from this checkout with BUILD_TESTING enabled.
Run `ctest -R scsi_mechanics` in the build directory for the fallback and
voice-coil tests. Run `ps_scsi_test path/to/st-225n_80022-501.bin path/to/firmware_track_marker_7.bin`
for both firmware modes. The test checks the SRAM handoff, edge count,
seek prediction, snapshot isolation, read gate, stop and restart.
