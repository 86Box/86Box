# Rendition patent cross-reference (researched 2026-11-19)

Patents explain design intent and sometimes internal state machines, but **do not establish that a particular shipped chip implements every described embodiment**. Patent attribution has been checked against the source entry; related patents by Cirrus Logic or unrelated later vendors are deliberately excluded.

| Patent | Disclosure / target | Implementation relevance | Current status |
|---|---|---|---|
| [US5767856A](https://patents.google.com/patent/US5767856A/en) | Pixel engine pipeline for a 3D graphics accelerator; original assignee Rendition | front-end/back-end, queues, cache coupling, issue and drain | Documented disclosure E2; pixel execution F0 |
| [US5761720A](https://patents.justia.com/patent/5761720) | Pixel engine pipeline processor data caching mechanism; Rendition | cache organization, tag/read phases and data return | E2 disclosure, implementation F0 |
| [US5767862A](https://patents.google.com/patent/US5767862A/en) | Self-throttling video FIFO; original assignee Rendition | video refresh FIFO, watermark/underflow interactions | E2 disclosure, F0 |
| [US6240338B1](https://patents.google.com/patent/US6240338B1/en) | Seed ROM for reciprocal computation; James Peterson, assigned to Rendition in 1996 | normalization, table indexing, scale and seed lookup | E2 patent, F0; no guessed ROM constants |
| US6446106B2 (not present in attached corpus) | Related seed-ROM family reference from earlier research | Not used as evidence for this generator | External reference only |
| [WO1997034224A1](https://patents.google.com/patent/WO1997034224A1/en) | Operations repeated by a single RISC instruction; Rendition and Micron | repeated draw/parameter interpolation, multi-unit issue | E2 patent, F0 |
| [WO1997008626A1](https://patents.google.com/patent/WO1997008626A1/en) | Batchable frame switch and synchronization; original assignee Rendition | FIFO stream, frame swap / VBlank handshakes | E2 patent, F0 |

### Extraction plan

1. For each patent, extract **individually named signals, pipeline registers, timing assumptions, and specific examples** into `evidence/claims.csv` with page/figure/claim references.
2. Correlate those with V2200 SPEC (same terminology does not prove identical datapath).
3. Use original CSIM as software corroboration only and record differences.
4. Use V2100/V2200 hardware captures to promote E1 attributions to E4.

Do not confuse patent `US6252606B1` with a Rendition invention: that patent's original assignee is **Cirrus Logic** and it is not included as a Rendition primary reference.

## Stage 1B-2 seed ROM finding

`US6240338B1`, Fig. 2, discloses 256×13 estimate and 256×6 error tables for a 12-bit normalized operand. The `V2200` specification discloses a 13-bit index and a 32-bit left-aligned Seed result. **These do not establish the 8,192 actual seed-ROM constants.** The research-only construction lives in `scripts/generate_seed_rom.py`; its numerical convention is a project assumption (E1), while the disclosed two-table method is evidenced as a patent design (E2). See `docs/SEED_ROM_PATENT.md`.
