# Reciprocal-seed ROM research — patent-derived, **not** a silicon ROM dump

**Source documents in the user's patent archive**

- `US/US6240338_Seed_ROM_for_reciprocal_computation.pdf`: US 6,240,338 B1, *Seed ROM for reciprocal computation*, Fig. 1–2 and detailed description, columns 3–5.
- `PCT/WO1997008615A1_Seed_ROM_for_reciprocal_computation.pdf`: WO 1997/008615, corresponding PCT disclosure and Fig. 2.
- `V2200 Technical Specifications`, Rendition document 1159-001, ECN#0058, Rev B (January 1998), §2.3 pp8–9, §3.5 p26.

## What the sources establish

The **patent** discloses a normalized reciprocal computation using:

1. A 12-bit normalized operand, generated after shifting its leading `1` to bit31 of a 32-bit input; input bits30..19 represent the 12-bit fraction.
2. A **256 × 13-bit** estimated reciprocal ROM addressed by the upper 8 fraction bits.
3. A **256 × 6-bit** correction ROM addressed by the upper 4 and lower 4 fraction bits.
4. Two high-order output bits from an MSB generator, the low 13 bits from the first ROM, and addition of the correction term.
5. Conservative estimation: the combined approximation does not exceed the true reciprocal for the input group under the stated construction.

The patent **does not provide a machine-readable production table** in the PDFs supplied here. It refers to appendices containing generation/emulation programs; those appendices were not present in the 7-page US PDF or the 20-page PCT PDF inspected. The PCT scan's closing pages contain claims and two figures, not program listings.

The **V2200 specification** says that `seed S2` normalizes its input, writes `scale`, and exposes a **13-bit normalized seed index** in `Seg[31:19]`, with a left-aligned 32-bit `Seed` result. `seedsr` right-shifts the seed value by `scale(S2) - S1`. It documents the logical interface, **not the 8,192 precise output constants**. The physical V2100's ROM may differ; no equality has been established.

## What this implementation generates

`scripts/generate_seed_rom.py` deliberately has two separate, explicitly **research-only** outputs.

### A. Reconstructed patent *method* (12-bit fraction)

Outputs:

- `patent_reconstruction_estimate256_be16.bin` — 256 research estimate values, in a 16-bit container.
- `patent_reconstruction_error256_u8.bin` — 256 conservative correction values, in an 8-bit container.

Addressing uses the documented high-8 and high-4/low-4 patterns. The generator chooses an **explicitly project-defined fixed-point Q14 reference reciprocal** and computes each shared estimate as the minimum over its possible input values; it then chooses each correction as a minimum over the matching correction group.

The resulting numerical values are **not** the patent's specific 13-bit ROM contents, and the 16-bit container is **not** the patent's exact electrical encoding. Its fixed-point origin and MSB-generation encoding have not been reconstructed. This output demonstrates the shared-address and conservative-error mechanism, not an authentic ROM image.

In the current example model: the correction table maximum is 54 (fits six bits), the maximum residual error is 6 Q14 units, and 1,866/4,096 inputs are exact under the chosen reference. These are **model results**, not measured hardware performance.

### B. Exploratory 13-bit-addressed `seedsr` candidate

Output: `seedsr_candidate_8192_be32.bin` (32,768 bytes; 8,192 big-endian 32-bit words).

The code reproduces the **documented normalization/index rule** for a nonzero input:

```
scale = floor(log2(input)) + 1
index = (input << (32 - scale)) >> 19
```

For each reachable index `0x1000..0x1fff`, it picks a deliberately conservative reciprocal using the **highest** normalized input value in that index bucket, computes an exact rational Q32 value by integer division, then quantizes **down** to 15 significant bits in a left-aligned 32-bit word. Unreachable indices `0..0xfff` are set to zero. The chosen Q32 scaling and 15-bit quantization are **not hardware-derived**. They are an explicit modeling hypothesis based on the patent's 15-bit normalized-result discussion.

Properties verified by exhaustive Python tests:

- All 8,192 words are deterministic; the output is monotonic non-increasing in the reachable region.
- Entries are conservative relative to the project's own mathematical reference.
- Each emitted word has zero bits 16..0 under the 15-bit choice.
- The raw file's SHA-256 is recorded in `seedsr_candidate_metadata.json`.

**Do not identify this file as a V2100/V2200 seed ROM dump or infer correctness from its smoothness or plausibility.** Generic RISC initialization never attaches generated data. The caller may explicitly generate and bind the C candidate with `rdv_risc_bind_seed_rom_candidate`; it is labeled `RDV_SEED_PATENT_CANDIDATE`. Without a table, `seedsr` still fails explicitly.

## Integration boundary

`rdv_seed_rom_decode_be` converts a 32,768-byte binary to host-native integers. `rdv_risc_bind_seed_rom_labeled` allows `HARDWARE_DUMP`, `PATENT_CANDIDATE`, or `TEST_FIXTURE` provenance to be attached explicitly; the library cannot authenticate claims of hardware origin. `rdv_seed_rom_generate_research_candidate` and `rdv_risc_bind_seed_rom_candidate` provide the reproducible C-side 15-bit candidate generator/binder. The legacy `rdv_risc_bind_seed_rom` remains and marks provenance unknown. An existing non-candidate binding is not overwritten by the candidate binder.

**Acceptance for exact ROM data:** run 8,192 indexed seed tests against actual V2100/V2200 hardware, capture raw seed/scale/seg results with board revision and firmware, compare bit-for-bit against candidate, and preserve the raw capture and apparatus metadata. Until that happens the generator is **E1/F1**, not E4/F4.

## Usage

```sh
python3 scripts/generate_seed_rom.py --output-dir /tmp/rdv-seed-study
python3 scripts/test_generate_seed_rom.py -v
```

The generated raw BE32 image is not a real ROM; opt-in to it only for research, never for hardware accuracy claims.

### Compare with a future physical capture

```
python3 scripts/compare_seed_roms.py hardware_capture_8192_be32.bin seed_study/seedsr_candidate_8192_be32.bin --json comparison.json
```

The comparison reports exact word mismatches and hashes. **A matching file alone cannot prove a dump came from physical hardware; capture provenance must be retained separately.**
