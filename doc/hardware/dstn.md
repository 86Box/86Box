# Dual-scan colour STN on the MagicGraph 128ZV

## Trying the panel

Choose a PCI machine and the NeoMagic MagicGraph 128ZV. Install the ThinkPad
380D video BIOS as `roms/video/neomagic/380d.rom`. In the card settings select
panel 7 and **Simulate DSTN panel response**. This switches on an experimental
rendering model. The same setting works on the onboard variant. It changes no
guest-visible registers. Existing configurations default to off.

In Qt, select the panel as the main window monitor and open **View →
DSTN panel settings**. The sliders preview on the next LCD frame. **OK**
saves both values for that card, **Cancel** restores the starting values
and **Restore Defaults** sets both to 50. The card settings expose the
same 0–100 controls as `dstn_brightness` and `dstn_contrast`.

Brightness scales the simulated backlight in linear light. At nominal
drive, white at 0, 50 and 100 is 0.20, 0.73 and 1.00 of host white.
Contrast trims the row and column voltages from 98.5% to 101.5% of
nominal. Increasing it brightens dark pixels too, so maximum contrast
on the slider can wash out the image. At 50/50 the original profile is
unchanged. The ranges are estimates for this panel. Moving either
control preserves optical history and leaves FRC and CRT output alone.

| Panel ID | Native grid | Rows addressed at once |
|---|---|---|
| 1 | 1024 × 768 | y and y + 384 |
| 3, 7 | 800 × 600 | y and y + 300 |
| 4 | 640 × 480 | y and y + 240 |

TFT IDs 0, 2, 5 and 6 bypass the effect. GR20 bit 1 must be set. In simultaneous
mode the emulator's single window represents the LCD. CRT-only output goes
through normal SVGA. Switching away from the LCD discards its optical history.
DPMS and sequencer blanking while the LCD remains selected drive black through
the response model. With scaling disabled, smaller modes are centred 1:1.
Native Panel Scaling enables the existing expansion logic controlled by GR30.
Oversized modes crop at the right and bottom.

## What is known about the ThinkPad

IBM's [380D specifications](https://macdat.net/files/pdf/ibm/psref/thinkpad_380d.pdf)
identify the 2635-2AU as the 12.1-inch, 800 × 600, 65,536-colour dual-scan
model with a 30:1 contrast ratio. The 2635-3AU has a TFT. The
[maintenance manual, printed pp. 108 and 111](https://thinkpads.com/support/hmm/hmm_pdf/vol4hmm.pdf#page=120)
lists **73H9944** for the 380/380D/385/385D DSTN and 12J0138 for the later
380E/380ED fast-response panel. A seller cross-listing the two does not
establish an original module manufacturer. Neither a glass part number,
a strap reading nor an electrical module datasheet was verified for 73H9944.
The 800 × 600, 16-bit interface of ID 7 is the working assumption.

IBM's [announcement of the 380E/ED](https://www.infania.net/misc/pcpartnerinfo/ctstips/acb6.html)
compares the old DSTN's 300 ms with the successor's 150 ms. It does not specify
thresholds or separate transition times. The model interprets 300 ms as the
sum of 180 ms rising and 120 ms falling, measured over 10–90% of the linear
luminance excursion. This split is a hypothesis. The [Sharp LM121SS1T53
summary](https://datasheet4u.com/pdf-down/L/M/1/LM121SS1T53_Sharp.pdf)
gives 150 ms, 40:1 and alternating 1/300 and 1/328 duty. Those values do not
describe the original IBM specification and were excluded.

## Controller and link

The design follows [NeoMagic US 5,805,126](https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/5805126),
figures 4–10, 14 and 16. The patent documents one possible controller.
There is no proof that an NM2093 contains these precise tables. Use six bits
per channel, skip duty 1/64 and complement the upper half. The shade selects
a matrix and multiplier. Spatial phase comes from an 8 × 8 tile derived from
a 4 × 4 seed. Figure 5 gives 34 for C(7,7), while figure 6C appears to print
3. The implementation uses figure 5, which gives a permutation. For 32/64
duty, four-column by two-row blocks swap every field. This reduces switching
compared with an alternating-pixel checkerboard. Changing optical parameters
leaves this digital waveform intact.

The [1996 S-MOS data book, p. 148](https://bitsavers.trailing-edge.com/components/s-mos/_dataBooks/1996_S-MOS_Graphics_Products_Data_Book.pdf#page=148)
illustrates this class of link. Per active shift clock the model sends one
upper byte and one lower byte, MSB first, with continuous RGB triplets.
Sixteen data pins describe bus width, not RGB565 pixels. At 800 × 600 each
LP latches 300 clock pairs and FLM marks the first of 300 row pairs.
At an assumed 120 fields/s this implies 36 kHz line rate and 10.8 MHz of
active data clocks, excluding blanking. The guest retrace and panel field
clocks are distinct. ID 3's alternative 170 Hz mode is not auto-detected.
WF toggles every field with a phase reversal after 64 fields so each static
shade balances over 128. Exact wiring, blanking clocks, AC cadence, analogue
power sequencing and firmware-selected FRC are unverified.

## Electrical and optical model

Following the passive matrix treatment in [Liquid crystal displays](https://eprints.whiterose.ac.uk/120360/7/LCD%20Handbook%20Optoelectronics%20Accepted%20JCJ%20copy.pdf#page=32),
use units of column amplitude D. A half has N rows and selection amplitude
S = sqrt(N). The selected row is +S and the others zero. A lit column is
−1, an unlit column +1. WF reverses both. Integrating (row − column)² over
the N slots gives Eoff = S² + N − 2S and Eon = Eoff + 4S. Voltage RMS is
D sqrt(E/N). For 300 rows the ideal on/off voltage ratio is only 1.0595.
At nominal voltage the excitation is (E − Eoff)/(4S), stored with a
fixed-point bias of one.

### Contrast and drive voltage

The [Advantech PCA-6654 manual, section 2.4](https://advdownload.advantech.com/productfile/Downloadfile4/1-18XW5P/PCA-6654%20manual%20ed1.pdf#page=20)
illustrates separate DSTN VCON and backlight adjustments. The 380D's
regulator circuit and voltage range remain unknown. Assume one bias
ladder, with both polarities and all drive levels scaled by
`k = 1 + 0.0003 × (contrast − 50)`. With N = 300 even a 1.5% adjustment
is appreciable relative to the 5.95% RMS separation of the two states.

The row and column voltage difference becomes k(R − C). Integrated
energy therefore scales by k². The glass retains its nominal thresholds,
so excitation becomes `(k² E − Eoff)/(4S)`. Equivalently, for nominal
excitation x this is `k² x + (k² − 1)(S − 1)/2`. The two renderers use
the same precomputed coefficients for the offset, selection, switching
loss and row feedthrough. RC time and the coupling fraction stay fixed.
The rail is constant within a field. Supply settling and the small extra
transition at a rail change are omitted.

### Switching losses and response

A column transition C(t) = Cnew + (Cold − Cnew) exp(−t/τ) costs 2r of
squared-voltage energy for r = τ / line time, ignoring the exponentially
small tail. Each electrode accumulates its actual switching count independently
in each half. A transition in the selected slot additionally changes the
normalized cross term by +r for off and −r for on. A selected-row kick
proportional to the signed average column step approximates capacitive
feedthrough. See [Scheffer and Nehring](https://www.annualreviews.org/content/journals/10.1146/annurev.matsci.27.1.555).
The default 0.45 µs RC and 0.025 coupling are estimates. This is a lumped
model and omits the distributed electrode network, dielectric dispersion,
temperature dependence and multi-line addressing.

A first-order state integrates the effective squared voltage once per field.
To approximate voltage-dependent switching, assume a torque crossover
halfway between nominal off and on energies. Use each endpoint's distance
from this fixed threshold, relative to its nominal distance, to scale the
inverse time constants. For turn-on the factor is `1 + (k² − 1)(S + 1)`.
For relaxation it is `1 − (k² − 1)(S − 1)`. Both remain positive over
the supported row counts. Higher drive thus speeds turn-on and slows
relaxation. This is a reduced model of [field-dependent LC response](https://www.nature.com/articles/am200925).
Neither the crossover nor the two rate laws have been measured on the FRU.

A logistic transfer with slope 6 and midpoint 0.68 maps it to transmission.
Its endpoints are rescaled to the profile's linear contrast, with display
white set to 0.73 of host luminance. These curve parameters are estimates.
The inverse curve maps optical thresholds into excitation space for computing
the two exponential rates. The renderer encodes sRGB only at presentation.
The source is held across complete fields within the supplied interval.
The fractional field counter is retained. Gaps over 256 fields fast-forward
phase and simulate the last 256 fields unless tracing. Rolling exposure
within one field and separate backlight shutdown are outside this model.

## Validation

Build with `BUILD_TESTING=ON` and run
`ctest -R "Video.DSTN|Video.NeoMagicPanel|Svga.Core" --output-on-failure`.
The GNU integration fixture runs the device hook with a synchronous monitor.
A latch callback exposes all paired bytes and forces the scalar reference
path. Normal playback skips packing, reuses digital decisions for identical
rows eight lines apart, and processes the lower bank on a persistent worker
at VGA or larger. Only disjoint rows are accessed until the join. AVX2
selection is runtime-checked on supported x86-64 compilers. Define
`DSTN_PORTABLE` to force scalar arithmetic.

For widths divisible by 32, the AVX2 path looks up two held fields at
once. It seeds the second field from the last row of the first, counts
column transitions separately, and applies both rounded optical steps in
sequence. A lone final field updates the state only once. The lookup
includes the 63-to-0 phase wrap and the drive handles AC polarity separately.

Within one bank, matching a row and its predecessor eight lines above
allows their drive symbols to be shared. Each occurrence still contributes
to the electrode transition count. An optical row is copied only if its
previous state also matched exactly. Input matches alone cannot erase a
trail. The tests compare the serialized path with normal rendering across
odd field counts, resets, repeated rows, trace changes and polarity wraps.
The drive test applies a voltage trim for six fields and returns to
neutral without clocking another field before reading out the image.
This isolates the effect on stored state from changes in presentation.
It also compares switching-column shadows in the two independent banks.

For calibration, photograph the rear panel label with the FRU sticker and
read the strap. Capture FLM, LP, WF and data for at least 128 fields of
several solid shades. Measure black and white luminance and linear-light
10–90% transitions at fixed temperature and contrast. Compare a static white
column with an alternating-row column, then repeat above and below the seam.
Fit RC and coupling separately before changing the optical curve.
