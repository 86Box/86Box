# CD and DVD optical channel

The channel is a packed map of **transitions**. Bit 7 of the first byte
is the first cell. A set bit changes the surface level at the start of
its cell. To draw a span, start with the previous level and XOR each bit
in order. `ps_channel_level` assumes an initial land and returns the level
of one cell. A reader streaming many cells should keep its own running
level. The absolute starting polarity is conventional.

| Format | Cells per sector | Channel clock at 1× | Cell time | Nominal trackwise cell length |
| --- | ---: | ---: | ---: | ---: |
| CD | 98 × 588 | 4.3218 MHz | 231385 ps | 301 nm at 1.30 m/s |
| Single-layer DVD | 26 × 1488 | 26.15625 MHz | 38232 ps | 133 nm at 3.49 m/s |

`ps_channel_period_ps` rounds the period to picoseconds. For long spans
use the clock ratio directly. At another linear velocity scale the time
by nominal velocity divided by actual velocity. The marks stay fixed.

## Sector representations

* CD accepts a 2048-byte Mode 1 payload, a raw 2352-byte sector or
  2352 bytes with 96 interleaved P–W bytes. Cooked data receives sync,
  BCD address (LBA + 150), EDC and P/Q product parity. A raw sector
  beginning with the CD-ROM sync pattern is scrambled as data. Raw
  audio lacking this pattern bypasses scrambling.
* The CD path performs byte-pair exchange, CIRC encoding, symbol
  interleaving, inversion of parity, S0/S1 subcode sync, 8-to-14
  modulation and DSV-based selection of merge bits. The two special
  sync patterns replace the first two control symbols. Each remaining
  P–W input byte is one frame's control symbol. Without these bytes,
  `ps_channel_encode_track` synthesizes a position Q packet with CRC
  from the track number, control nibble and signed offset from INDEX 01.
  A negative offset asserts P and counts down INDEX 00. The simpler
  LBA interface assumes track 1 starting at LBA 0.
* A DVD input can be a 2048-byte payload or a 2366-byte physical
  Recording Frame. The payload path constructs a single-layer data-zone
  address beginning at physical sector 0x30000, IED, zero CPR_MAI, EDC,
  scrambled data and the inner and outer check rows. Each 91-byte
  half-row is modulated through the four-state EFMPlus tables with
  two candidate DSV histories. DVD sync contains a deliberate 14T
  interval. Ordinary marks on both formats span 3T through 11T.
* The C interfaces return bit counts for successful encoding, and one
  for successful decoding. Invalid input or an uncorrectable read gives
  zero. Output capacity is always measured in bytes. Use
  `PS_CD_CHANNEL_BYTES` or `PS_DVD_CHANNEL_BYTES` for storage.

## Single-sector codec and compression predictor

These boundary conditions apply to `ps_channel_encode*` and
`ps_86o_nominal`. For continuous mastering use `ps_86o_transitions`
and `ps_86o_readback`. See [CD](CD_STREAM.md) and [DVD](DVD_STREAM.md).

The nominal encoder works on one randomly addressed sector. It wraps
the CD CIRC delay lines over 98 frames. For a DVD payload, the other
15 members of its ECC block are modeled as repetitions of the same
scrambled frame. Their outer parity coefficients are combined in
GF(256) ahead of time. This saves decoding adjacent sectors on a seek.
Supplying a DVD Recording Frame carries the actual outer parity.
The final EFMPlus symbol uses the initial SY0 group as its circular
lookahead. DC-control state also starts afresh for each sector. These
choices can differ from a continuous commercial mastering pass.

Readback checks frame sync and demodulates channel words. The CIRC
checker corrects one erroneous symbol per constituent row when the
syndromes agree. The DVD payload path does the same on inner rows
and checks EDC. A request for 2366 raw bytes returns the demodulated
Recording Frame before PI correction. Full multi-symbol erasure
recovery, optical copy protection and an analog PLL are outside this
implementation. Imported channel overrides must match the decoder's
framing and boundary convention for sector readback.

## Local damage and readback

`ps_channel_alter` applies a cell interval to a working copy of the
packed signal. The shift is signed in units of 1/256 cell. Nominal
reflectivity is 32768. The read spot is approximated by a Gaussian
whose full width at half maximum matches the central diffraction lobe,
approximately 0.514 λ / NA. The reference pickups are 780 nm at NA
0.45 for CD and 650 nm at NA 0.60 for DVD. This gives σ of about
1.258 and 1.772 cells respectively.

For previous and next edge distances L and R, set
G(d) = exp(−d²/(2σ²)) and A(d) = σ sqrt(π/2) erfc(d/(sqrt(2)σ)).
The local normalized slope is g = 1 − G(L) − G(R). Linearizing the
half-level crossing gives an additional displacement
(A(R) − A(L)) / g. The implementation tabulates these terms in Q15,
uses only the nearest opposing transitions and rounds to the closest
channel cell. A transition is lost if normalized reflectivity times g
falls below 0.25. This threshold is an engineering choice. Colliding
edges cancel by parity. Changes outside the sector are clipped.
A nominal, undamaged interval is unchanged.

## References and checks

* [ECMA-130, second edition](https://ecma-international.org/wp-content/uploads/ECMA-130_2nd_edition_june_1996.pdf)
  specifies CD sector coding, the CIRC delay arrangement in figure C.4,
  the conversion mapping in table D.1 and merge selection in annex E.
* [ECMA-267, first edition](https://ecma-international.org/wp-content/uploads/ECMA-267_1st_edition_december_1997.pdf)
  includes the scrambler diagram in figure 19 and sync order in
  figure 23. The [second edition](https://www.ecma-international.org/wp-content/uploads/ECMA-267_2nd_edition_december_1999.pdf)
  gives the modulation mappings in tables G.1 and G.2, sync words in
  table 4 and the DSV selection rules in clause 22.
* `ps_optical_channel_test` checks all five representations, sync and
  run limits, control data, damage and single-symbol recovery. Internal
  round trips test consistency and do not certify a mastering encoder.
