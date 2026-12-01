# PCI subsystem contract

`config.c` currently exposes only V2200 documented identity and BAR apertures. V2100 ID is intentionally rejected pending real capture. Future `registration.c` and `interrupts.c` bridge into 86Box. PCI request retries and bus master enable must be modeled at the correct clock boundary. Full adapter fidelity F0.
