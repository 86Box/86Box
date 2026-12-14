# Unresolved silicon questions — do not fill by invention

| Item | Proposed experiment | Required evidence |
|---|---|---|
| V2100 vs V2200 PCI identity and revision IDs | PCI config dump on physical cards | raw 256B config, model/revision photos |
| RISC reset path | capture physical EPROM contents and map reset PC | ROM dump, PC/DEBUG trace, checksums |
| Five-stage real forwarding and stalls | timestamp controlled dependent ALU/load/seed instructions | physical timer deltas and GPR state |
| Vector instruction multi-operation issue | compare dual-lane hazards vs scalar instructions | physical microcode trace |
| Seed ROM table | issue seed across normalized full input index | 8192 exact seed outputs |
| VGA-to-native mode and ROM init | trace actual BIOS and Windows driver I/O | bus/PCI capture logs |
| DMA bus latency, abort/interrupt | construct linked descriptors with PCI BM toggled | FIFO status and DMA interrupt capture |
| Pixel/triangle engine timing | deterministic spans of varied length and format | pixel output, hardware cycle counter |
| Memory DRAM arbitration | conflicting reads/draw writes, CRTC active/blank | timing with board clock/DRAM straps |
| V2100 chip-specific register differences | compare same test vectors on V2100 and V2200 | paired captures |

| Absolute jump immediate ROM-page mapping | measure `jmp/jmpl` high-bit targets on physical V2200 | direct RISC trace and ROM dump; code currently labels this E1 |
| `f2i` NaN and illegal S1 domain | execute hardware microtests | raw results and timing; current code returns error outside spec |
| SPR register pipeline latency | timestamp `spr` followed by draw on physical chip | actual pixel state and timer deltas; callback currently purely functional |

| Patent dual 256×13 + 256×6 to V2200 8192×32 index mapping | capture full 8192 hardware output words; locate omitted patent appendices | hardware exact matches / linker metadata; no patent candidate accepted as fact |
| Special-register observed vs nominal hazard cycles | repeated seed/seg/clip/flag producer-consumer probes | cycle-by-cycle result snapshots; emulator uses documented gaps but synthetic phase scheduling |
