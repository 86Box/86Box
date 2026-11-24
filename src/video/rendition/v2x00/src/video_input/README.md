# Vérité V2200 video input

The board core accepts a decoded digital field through
`rdv_board_video_input_field`. Each scanline supplies active bytes and a
vertical-blank flag. This implements the VIn register-controlled VRAM write
path described by V2200 Technical Specification Rev. B §8 (RDV-EVID-216).

| PCI I/O | RISC MMIO | Register |
| --- | --- | --- |
| `0xd0` | `0xffe00680` | `VInEvenBase`, field height and stride |
| `0xd4` | `0xffe006a0` | `VInOddBase`, byte order, signal polarity, field selection and capture mode |
| `0xd8` | `0xffe006c0` | `WriteIntr0Adr` for CPU- or RISC-driven VRAM writes |
| `0xdc` | `0xffe006e0` | `WriteIntr1Adr` for CPU- or RISC-driven VRAM writes |

The capture path writes complete four-byte groups, honors the byte permutation
and per-field limits, and uses twice the programmed stride for VBI rows.
It updates VRAM cache coherence and latches even or odd field completion in
the host and RISC interrupt registers. `VInNoOdd` suppresses odd-field
storage while field events can still be observed, following the distinction
between storage and interrupt enable in the specification.

Call the function at a board scheduling boundary. A future source can decode
HSync, VSync and Active using the polarity bits, provide field timing, and
drive the board on the emulation thread. A host capture source, pin timing,
partial final words and store-queue contention remain outside this stage.