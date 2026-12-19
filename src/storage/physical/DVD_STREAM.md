# DVD recording and recovery

The 86O reader uses the DVD recording layout in
[ECMA-267, second edition, clauses 16–21](https://ecma-international.org/wp-content/uploads/ECMA-267_2nd_edition_december_1999.pdf#page=32).
The C implementation is in [ps_dvd_stream.inc](ps_dvd_stream.inc). It shares
the EFMPlus tables and finite-field operations of the optical channel codec.

## From user data to marks

For a 2048-byte input, the drive builds the Data Frame with physical sector
number 0x30000 + LBA, ID error detection, zero CPR_MAI, and an error detection
code over the first 2060 bytes. Only the user bytes are scrambled. All 16
aligned sectors share the same scrambler preset.

Each sector supplies twelve 172-byte rows. The 192 rows across a block
generate 16 outer parity rows. The encoder then appends ten inner parity
bytes to all 208 rows. The outer and inner generators have roots α⁰ through
α¹⁵ and α⁰ through α⁹ respectively, over GF(256) with primitive polynomial
x⁸ + x⁴ + x³ + x² + 1. Each Recording Frame takes its own twelve data rows
and one shared outer parity row. Changing a sector can therefore move edges
in all fifteen neighbors. A supplied 2366-byte Recording Frame retains its
own bytes, including any irregular parity. A short last block uses properly
addressed zero-data frames beyond the declared image end. Padding stays
inaccessible as guest sectors.

Every Recording Frame yields 26 sync frames of 1488 channel cells. The
encoder uses the predecessor's ending EFMPlus state to select the next sync
group, including SY0 at an ECC block boundary. The first disc sync uses
group zero. A greedy digital-sum estimate selects between permitted words
and sync variants. The objective resets after the first sync of each ECC
block to bound the work of a random seek. A physical mastering encoder with
a different DC policy may pick other legal transitions. This model does
not simulate a layer break, opposite track path, or a full lead-out.

## Reading damaged regions

The stream reader obtains the sensed channel, including explicit masters
and surface patches. Demodulation resolves ambiguous words using the next
word's bits, including the first sync word of the following sector. The final
sector has a virtual successor. A missing sync marks its 91 symbols erased.
The model assumes a known sector clock and address when attempting recovery.

For cooked data the drive checks the physical address and descrambled EDC
first. Failed frames trigger PI, then PO, then another PI attempt. Each
shortened Reed–Solomon decoder removes known erasures from the syndromes,
uses Berlekamp–Massey for unknown error locations, solves the error
magnitudes over GF(256), and verifies every syndrome before committing.
The sufficient per-codeword bound is 2 × errors + erasures ≤ parity bytes.
A failed inner row becomes a known erasure in the outer pass. A completely
blank sector costs thirteen of the sixteen available row erasures. Two
blank sectors in a block can exceed that budget. The drive returns cooked
bytes only after the address and EDC pass. Raw-frame callers receive the
demodulated symbols before correction.

The private cache stores three adjacent ECC blocks, sensed and nominal
channels, parity tables and correction scratch space. It stays below
2 MiB per active DVD. Ordinary fast reads skip materialization when the
entire block and following sync sector have no overrides or defects.
The detailed path always models
the channel. The sector-local API remains available for file compression
and earlier recordings.

Run `ps_dvd_stream_test` to validate all PI and PO syndromes independently
of the encoder, cross-sector propagation, correction budget, cache eviction,
partial blocks, and raw Recording Frame preservation.
