# Shared Vérité core profiles

The shared configuration API lives in `include/rvux/profile.h`. The current
V2x00 device, build targets and saved settings retain their existing names.
Both presets populate the same structures. The executing core does not
inspect a preset name. Install the profile before releasing reset. Board
adapters can supply their own memory and clock configuration.

Configure the standalone core with `-DRDV2X_BUILD_TRACE_TOOL=ON` to build
`rdv2x_trace`. It lists both presets and the evidence behind each setting.
Select a preset first, then override any individual value.

```powershell
out/rvux-core/rdv2x_trace.exe --list-profiles
out/rvux-core/rdv2x_trace.exe --native --profile v1000 --raw program.bin --set opcode.18.latency=7 --set opcode.18.resources=3 --set opcode.18.occupancy=5
out/rvux-core/rdv2x_trace.exe --profile v2200 --raw program.bin --fabric --set fabric.i-sets=0 --set fabric.shared-line-bytes=0
out/rvux-core/rdv2x_trace.exe --profile v1000 --raw program.bin --fabric --native --set fabric.enabled=1
```

In C, call `rvux_profile_load`, change a typed field or call `rvux_profile_set`,
then pass it to `rdv_risc_set_profile` before host start. Pass the fabric member
to `rdv_fabric_init` for standalone use, or initialize both together with
`rdv_board_bus_init_profile`.
An external board can provide its own memory access and timing callbacks.
The RISC takes a copy so a running command cannot see a partially edited
profile. Reset clears in-flight state and preserves the installed profile.

| Area | Representation |
| --- | --- |
| Issue and forwarding | Issue width, GPR and special-register forwarding policies, independent hazard masks |
| Control flow | Delay-slot legality mask with separate bits for conditional transfers, unconditional transfers, HALT and GETPC |
| Instruction timing | Per-opcode launch clocks, result and odd-lane latency, resource mask and occupancy. Zero retains the existing timing. The resource mask selects units that share the configured reservation. |
| Pipeline timing | Additional clocks at fetch, decode, execute, memory and writeback. The implemented topology has five stages. |
| Instruction capabilities | Per-opcode RISC and pixel capability entries can disable existing instructions. An opcode without a decoder or implementation still faults. |
| FIFO and ALU | Separate queue depths and decode/status thresholds, reservation of pending writes, zero seed index and float conversion, SORT and SEED shift policies |
| Pixel engine | Per-command startup wait and beat interval, repeated draw writeback, scissor fields and coordinate limit, parallel operation mask, packed color and plane-mask rules, YUV boundary and rounding rules, fog, decal, modulation, alpha dither and perspective overflow |
| Cache and DRAM | Local address wrapping policy, independent I/D set counts and line sizes, shared data-line size, transfer beat, write snooping, DRAM bank/row mapping, refresh, burst timing and clock ratio. Zero sets bypass the corresponding private cache. |
| Clocks | `rdv_board_bus_set_clocks` accepts effective clocks and bus widths from a board provider. PLL register encoding and pixel scanout remain board responsibilities. |

The dynarec uses generated X1 kernels under the shared clock scheduler when a
profile sets per-opcode launch clocks, result latency, odd-lane latency, or
resource reservations. The scheduler carries the deadlines across guest clock
slices and control transfers. Memory, FIFO and pixel-engine effects still run
at their scheduled stages. Every implemented opcode has an x86-64 and ARM64
kernel, including instructions with an overridden launch duration in delay slots.

The basic-block backend remains available for profiles without opcode timing
overrides. Installing a profile invalidates the previous backend's code and
native links before execution resumes. Use `--native` to print the same
per-clock trace with generated X1 operations and show the native operation count
on stderr.

## RISC fault reports

When the Vérité RISC stops on a fault, 86Box logs the instruction and pipeline
state, registers, FIFO and DMA state, and any relevant graphics command. The
same report is appended to `verite-fault.log` in the VM folder. Release builds
report faults automatically. A guest `HALT` instruction and routine waits do
not produce fault reports.

## Cache geometry

`CTRL3221.ZIP` contains V1000 and V2K headers that specify 2 KiB of instruction
cache with 32-byte lines. Both presets model 64 direct-mapped instruction
sets. The set mapping is an emulator assumption.

The V1000 preset models a private 2 KiB data cache with 8-byte lines and a
separate 16-byte fabric transfer beat. The cache dimensions come from
`W95S0920.ZIP`, `UCMAN/MYVPCI.H`, and the flush loop in `MYVPCI.C`. The
V2200 preset uses one 16-byte line shared by RISC loads and PCI reads, as
specified for production chips in V2200 Rev B §2.4.

V1000 RISC cache timing is opt-in under **Configure → Model experimental RISC
cache timing**. With the dynarec enabled, the shared scheduler runs compiled
X1 operations and handles the cache requests. Its direct mapping, write
invalidation and minimal EDO timing are model choices. Physical associativity,
store policy, PCI coherence and refill timing still need hardware verification.

## Direct replay checkpoint

The 4 MiB RELDIAG5 DIAG4M9 harness ran the original 114 payloads through
the current board test interface and drained output while the RISC ran.
The V1000 preset halted on all 114 and matched all 321,900 checked words,
including the 2,790 `TRALU` FIFO words and all 436 `PTST18A` pixels.

`PTST18A` exercises the same extreme perspective coordinates with each
combination of U and V clamping. For Q `0x00fedcba`, the weighted coordinate
`0x80013400` projects to `-0x808ecaa5`. With a texture mask of 7, wrapping
selects texel 1 while clamping selects texel 0. The V1000 preset keeps the
wide signed projection until each axis applies its address mode.
`perspective-overflow` accepts 0 for saturation, 1 for 32-bit wrapping at
projection, and 2 for the wide projection.

The V2200 preset matched the pre-change replay row for row in the
interpreter and x86-64 recompiler, including every differing word. These
results check execution and rendering under the direct harness. Guest
handshake and physical V1000 cycle timing require separate validation.
