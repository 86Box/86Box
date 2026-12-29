# GAL16V8 programmable logic

The GAL16V8 is a 20-pin programmable logic device with an AND array, sum-of-products logic and eight output logic macrocells. A board can use it to decode an address, qualify a bus cycle, select a ROM buffer, or retain a registered state. Its behavior depends on the fuse map and selected operating mode.

The [86Box implementation](../../src/device/gal16v8.c) and [public interface](../../src/include/86box/gal16v8.h) model the logic needed by the [Advanced Core AC-520](ac520.md), together with the simple, complex and registered modes of the device. The AC-520 supplies a reconstructed equivalent JEDEC map in [its board data](../../src/scsi/ac520_data.h).

## Fuse organization

The implementation expects 2,194 fuses. The product-term array has 64 rows of 32 literal inputs, followed by output polarity, architecture and product-term-disable information. Eight product terms belong to each macrocell, ordered from pin 19 towards pin 12. The exact input-column and feedback assignment changes with operating mode.

A zero fuse selects a literal. Selecting both the true and complement form of one input makes that product term false. Selecting no literals makes it true, subject to its product-term enable. Product terms are ORed to produce each output equation, then combined with polarity and output-enable control. Treating fuse zero as an unselected connection reverses the meaning of the entire logic array.

The JEDEC reader accepts the small subset used by the supplied programmer data. `QF2194` declares the fuse count, `F0` or `F1` supplies the default value, and `L` records supply fuse addresses and bit strings. This is a functional subset parser. Its acceptance of a file does not establish the provenance or authenticity of that file.

## Modes, feedback and output enable

| Mode | Behavior important to emulation |
| --- | --- |
| Simple | Combinational outputs and mode-specific feedback through adjacent pins |
| Complex | Product-term output enables and feedback from the relevant I/O pins |
| Registered | Pin 1 clock, pin 11 output enable, registered macrocells and combinational I/O as selected by architecture fuses |

The simulator tracks externally supplied pin levels, resolved pin levels, whether an output is driven, and the internal register state separately. A tri-stated registered output keeps its internal feedback. Removing feedback when `/OE` is inactive would change subsequent registered behavior.

The register state is represented as the logical `/Q` pin level. At power-up the underlying Q state is clear, giving a high `/Q` value. The registered state and output polarity cannot be collapsed into one combinational XOR expression without changing reset behavior.

Combinational feedback is settled iteratively, with a bounded 32-pass loop. This models stable digital equations and prevents an unstable network from looping forever in the emulator. It does not calculate metastability, oscillation frequency or nanosecond propagation delays.

## Evidence from the AC-520

The AC-520 GAL is secured. Its supplied equivalent map was reconstructed from 4,096 T48 truth-table observations. The board connects address A14–A19, `/SMEMR` and jumper levels to the GAL, then uses pin 12 as the ROM transceiver enable. The current AC-520 integration evaluates that enable. It leaves the board activity-light and BSY wiring outside its modeled behavior.

An exhaustive observed truth table can establish functional equivalence over its sampled input combinations. It does not recover the original vendor equations, unused internal choices, original fuse programming order or electrical characteristics. The separate board page records the actual measured address table so it can be reviewed independently of the generic GAL evaluator.
