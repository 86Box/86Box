# Continuous CD channel in 86O

The CD stream path reconstructs the recorded **physical** sector separately
from the **logical** bytes delivered to the controller. Damage at one
position on the spiral can affect multiple logical reads. This differs
from the standalone single-sector codec described in
[OPTICAL_CHANNEL.md](OPTICAL_CHANNEL.md), which remains available for
independent test vectors and legacy images.

## Mastering

Each sector contributes 98 frames of 24 bytes. Cooked Mode 1 sectors get
a sync header, address, EDC and product-code parity. Raw sectors with the
CD-ROM sync signature pass through the same scrambler. Audio bypasses it.
Control symbols come from the supplied P–W bytes when present. Otherwise
track metadata selects the track number, control nibble and INDEX 00/01
countdown or elapsed time. The P–W stream runs alongside CIRC.

For absolute frame t and symbol j the encoder follows
[ECMA-130, annex C, figure C.4](https://ecma-international.org/wp-content/uploads/ECMA-130_2nd_edition_june_1996.pdf#page=48).

1. Exchange the byte pairs and permute the words. Delay the first twelve
   symbols by two frames, then insert four C2 check symbols at 12–15.
2. Form column j of the C1 input at t from C2(t − 4j, j). Add four
   C1 check symbols at 28–31.
3. Delay the even columns by one more frame. Invert all check bytes.
   Modulate the resulting 32 symbols and the control byte using EFM
   and insert frame sync and three-bit merge fields.

A physical sector N therefore carries CIRC contributions from N−2, N−1
and N. A track change, storage block boundary or cache miss never wraps
the interleaver back into its own sector. Before the first input frame
the interleaver sees silence. Two virtual tail sectors drain it after
the last input frame. These virtual sectors cannot carry separate image
defects. The image does not synthesize a complete lead-in or lead-out TOC.

The merge planner caches valid alternatives by word, trailing zero count
and preceding 11T-run flag. Each decision minimizes absolute digital sum
and excludes extra sync headers. For bounded random access the DC cost
accumulator starts at zero at absolute eight-sector checkpoints. The
first seek therefore needs at most seven preceding modulation passes.
No frame gap or extra transition is inserted. This approximation can
change merge choices relative to a mastering plant running an unbounded
digital sum. A captured map overrides physical sector transitions after
mastering, without changing how surrounding sectors were mastered.

## Reading

`ps_86o_transitions` returns the packed physical stream for one LBA.
`ps_86o_readback` recovers the logical sector. For logical N, the C2
decoder needs 100 rows, from row 0 through row 99. Column 27 in the last
row reaches C1 row 207. With the final delay, the decoder consumes
physical N, N+1 and the first thirteen frames of N+2. Readback applies
overrides and defects to those physical locations before decoding.
The clean fast path checks the entire dependency window.

A missing sync erases the corresponding 32-symbol frame. The timing
model holds frame alignment until the next scheduled header. Invalid
EFM words become known erasures. C1 repairs available rows before the
four-frame deinterleave. C2 then repairs the scattered residuals. Both
constituent codes use four syndromes in GF(256), with polynomial 0x11d.
Each row can correct up to two unknown errors, four known erasures or
one unknown error plus two erasures. This bound applies per constituent
word. Errors outside the bound can be undetectable. Cooked Mode 1 reads
also check the sector EDC. A failed read returns zero without replacing
the caller's buffer. Raw P–W bytes have no CIRC protection.

The cache belongs to one open image. Its 32 slots retain input data,
C2 rows, mastered frames, demodulated symbols and repaired C1 words.
The cache key is the absolute physical sector. Memory use is independent
of disc size. Closing the image releases the cache.

## Verification

Run the `cd_stream` CTest. It exercises mixed 2048/2352/2448-byte tracks,
random seeks after cache eviction, end-of-disc flushing, 3T–11T spacing,
sync uniqueness, cross-track data propagation, one missing frame,
two erroneous symbols in each of twenty consecutive frames, and a
completely dark physical sector affecting an adjacent logical read.
