# Evidence confidence and implementation fidelity policy

**Every hardware assertion must have an `RDV-EVID-nnn` claim.** The project's `evidence/claims.csv` is canonical. The generated C runtime ledger is `src/evidence/claims.c`. `scripts/rendition/verify_evidence.py` refuses to pass if the referenced claim is missing or if a C/H file has no evidence tag.

## Evidence confidence (E)

| Level | Meaning | Allowed wording |
|---|---|---|
| E0 | No substantiating evidence | unknown; hypothesis only |
| E1 | Analogical, reverse-engineered or plausible inference | *inferred*, not established |
| E2 | Explicit primary-source document, tied to chip/revision | *documented for cited revision* |
| E3 | Independently corroborated by real software/driver trace or source | *software-corroborated* |
| E4 | Captured on physical target hardware | *hardware-observed* |
| E5 | Independent, repeatable physical observations on distinct boards | *replicated hardware behavior* |

A patent is primary evidence that a *design was disclosed*, but **does not by itself establish that this exact V2100 or V2200 silicon implements every claim**. Patents can be E2 for a disclosed mechanism and only E1 for its attribution to a particular chip revision. A V2200 spec claim is E2 for V2200, NOT automatically E2 for V2100.

## Fidelity (F)

| Level | Meaning |
|---|---|
| F0 | Intentional placeholder, decoder only, or unimplemented |
| F1 | Functional semantics for supported paths; incomplete timing |
| F2 | Ordered pipeline/stall model with modeled concurrency but incomplete cycles |
| F3 | Timing model calibrated to measurements; reproducible cycle vectors |
| F4 | Representative physical hardware traces match with documented tolerances |

**No automatic promotion**: passing CTest changes neither confidence nor fidelity without new evidence. A feature may be E2/F0, or E1/F2. E4 must include capture metadata, board revision, raw traces, SHA-256, apparatus configuration, and test harness revision.

## Source precedence

1. Verified physical V2100/V2200 captures with reproducible instrumentation.
2. Rendition original technical specifications (exact revision/page/table).
3. Real original drivers/UC ELF and their observed interactions; original CSIM is supportive but not silicon.
4. Rendition patents, clearly identified as *disclosures*, not guarantee of implemented features.
5. Open-source driver register definitions, cross-referenced with target hardware.
6. Third-party emulator behavior, only as an hypothesis generator; never as the sole oracle.

## Review gate

Each change must include its evidence ID, impacted variants, uncertainty level, change to architectural state/timing, and at least one deterministic test. Direct copying of proprietary recovered sources into GPLv2 code is forbidden by project policy. Hardware observation requires raw evidence (not screenshots alone).
