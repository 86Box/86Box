# ImmersiveDynamics floppy transition channel

Mount a supported image in the standard floppy picker. A build with
`PHYSICAL_STORAGE` uses the real-time channel by default. Set
`86BOX_STORAGE_FLUX=detailed` or `tracks-detailed` in the environment to
enable the pulse-overlap model. Set `86BOX_STORAGE_FLUX=off` to use the
original image clock and bit reader.

The path covers native 86F, PFI, SCP, KryoFlux streams, PRI, MFM and
track-based FDI. A Japanese FDI routed through the sector loader, ordinary
sector images, folders and physical pass-through devices keep their existing
behavior. No new image or sidecar is required.

## Timing

The existing import PLL still establishes cells and clock events. In PFI,
SCP and KryoFlux captures, the decoder also retains the residual phase at
each pulse before its next feedback update. It rounds to sixteenths of
a cell, bounded to ±7/16, with two values per byte. Each decoded revolution
owns its own phase map. The controller switches maps with the source
revolution. A native 86F gets its timing from its own rate and clock events.

The audio worker publishes the mechanical state at block boundaries. The
FDC uses a copy, so there is no cross-thread drive access at cell rate.
For a period T already adjusted by the image clock and residuals p in
fractions of a cell the scheduled interval is

```text
T' = T × RPM_commanded / RPM_actual × (1 + p[next] − p[current])
```

The phase correction sums to zero over a constant-rate revolution.
During spin-up the ratio is capped at 40 so the timer can poll again.
Track progress follows the resulting interval, including the index pulse.

## Readback

Both modes estimate read amplitude from inductive speed, radial overlap,
tracking faults, wear and the speed capture range. Detailed mode also
evaluates a Lorentzian pulse at the stored phase and subtracts the tail
of the previous opposite reversal. These head and separator parameters
are generic estimates. The normal FDC still searches for marks and checks
CRCs. The adapter does not re-encode sectors or replace a missing mark.

A surface-marked cell uses seeded noise keyed by cylinder, head, bit and
index count. Existing write semantics distinguish rewritable weak cells
from holes. The original backend owns writes, write protection and 86F
export. Subcell offsets stay in memory and are not serialized into 86F.
The model does not add persistent magnetic aging or simulate a second
analog PLL. Run `ctest -R '^floppy_flux$'` in the standalone engine build
to check speed scaling, timing conservation, weak data and off-track loss.
