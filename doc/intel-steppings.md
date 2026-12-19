# Intel processor stepping reference for 86Box

Scope is the 38 Intel family IDs in `src/cpu/cpu_table.c` at e9297150. Only
`pentium_p5` and `pentium_p54c` have selectable revisions. The remaining
rows are research notes. Where Intel's public records are incomplete the
table records the limit of the evidence. It does not infer a production
stepping from a copyright year, clock, vendor string or package colour.

## Using the selector

In Classic, use Machine → Processor → Stepping. In Expansion, open the
processor and choose Stepping. **Default** keeps the original signature,
manual package preference and previous arithmetic. Selecting a specific
part supplies its package, reset EDX, CPUID leaf 1 signature and applicable
errata. The VM stores the part code in `[Machine]` as `cpu_stepping`.
Missing, unrecognised and incompatible part codes fall back to Default.
The guest's turbo and clock-divider states do not change the selected part.

An S-spec distinguishes finishes even where the CPU reports the same
signature. For example, both SY016 and SY037 are 166 MHz cC0 parts. One
has a ceramic body and the other has a plastic body with a metal slug.
Some distinct revisions share identical external packages.

| Desktop silicon | Signature | Core MHz in this implementation | FDIV | F00F |
|---|---|---|---|---|
| P5 B1′ | 0513 | 50, 60, 66 | Affected | Affected |
| P5 B1″ | 0513 | 60, 66 | Affected | Affected |
| P5 C1 | 0515 | 60, 66 | Affected | Affected |
| P5 D1 | 0517 | 60, 66 | Fixed | Affected |
| P54C B1 | 0521 | 75, 90, 100/66 | Affected | Affected |
| P54C B3 | 0522 | 90, 100/66 | Affected | Affected |
| P54C B5 | 0524 | 75, 90, 100/66, 120 | Fixed | Affected |
| P54C C2 | 0525 | 75, 90, 100/50, 100/66, 120, 133 | Fixed | Affected |
| P54C E0 | 0526 | 75, 90, 100/50, 100/66, 120 | Fixed | Affected |
| P54C family cB1 | 052B | 120, 133 | Fixed | Affected |
| P54C family cC0 | 052C | 120, 133, 150, 166, 200 | Fixed | Affected |

The [Intel specification update 242480-024](https://stuff.mit.edu/afs/sipb/contrib/doc/specs/ic/cpu/x86/pentium-update.pdf#page=13)
gives the P5 parts and erratum 20. The [second identification table](https://stuff.mit.edu/afs/sipb/contrib/doc/specs/ic/cpu/x86/pentium-update.pdf#page=40)
and erratum 23 cover P54C. Q codes include preproduction parts.
The 75 MHz B3 listed by Intel is a mobile TCP, so it is absent from the
desktop picker. Mobile mA1, mA4, mcB1 and mcC0 are reference only.
Where the exact sample was unavailable, the artwork follows its package
family. In particular Q0540 and Q0708 use the B-step heat spreader by
analogy. See [Intel's B-step package illustrations](https://www.ardent-tool.com/CPU/docs/Intel/Pentium/spec_update/242480-002.pdf#page=45),
[90 MHz package photos](https://cpumuseum.jimdofree.com/museum/intel/pentium/)
and the [S-spec package list](https://soggi.org/misc/intel-sspec.htm).

## Arithmetic and reset behaviour

- The FDIV family uses the five missing lookup entries and carry-save
  remainder model from [Edelman, section 4](https://vigo.ime.unicamp.br/mt404/edelman1997.pdf).
  On affected CPUs the x86-64 and AArch64 backends check six fraction bits
  before leaving the inline path. The helper narrows that to five of 1,024
  possible prefixes before simulating 34 radix-4 digits. This fraction counts
  possible prefixes, not the percentage of incorrect divisions. SoftFloat
  handles rounding and exception flags. See the [published test cases](https://people.cs.vt.edu/~naren/Courses/CS3414/assignments/pentium.pdf).
  Remainder and transcendental microcode are outside this model.
- [Intel erratum 81](https://cdrdv2-public.intel.com/840193/invalid_instruction_cmpxchg8b_erratum1.pdf#page=6)
  is independent of FDIV. The emulated CPU stops until reset. Device timers
  continue to run and the guest MMU checks whether the descriptor access
  must fault. This models the architectural effect, without a physical bus
  simulation. MMX and OverDrive parts remain unchanged in this implementation.

## Other Intel families

Signatures are hexadecimal. Before CPUID, a signature may only be available
from reset. A question mark indicates that a manufacturing name is unverified.
The model identifiers below can be searched directly in the CPU table.

| Family IDs | Known revisions or evidence |
|---|---|
| `8088`, `8088_europc`, `8088_vtech`, `8086`, `8086_vtech` | [Early and corrected interrupt behaviour](https://www.pcjs.org/documents/manuals/intel/8086/) distinguishes some 8088 masks. No reliable universal letter mapping found. |
| `80c88` | CMOS 88. No verified stepping list found. |
| `80186`, `80188` | Original NMOS revisions unresolved. [Intel 272431-005](https://bitsavers.trailing-edge.com/components/intel/80186/272431-005_80C186XL_80C188XL_Data_Sheet_200206.pdf#page=48) lists A, B and C for the later CMOS XL parts only. |
| `286` | [A1, B1, B2, B3, C2](https://www.pcjs.org/documents/manuals/intel/80286/). |
| `i386dx`, `i386dx_deskpro386` | [A0, A1, A2, B0, B1, C0, D0, D1, D2](https://www.pcjs.org/documents/manuals/intel/80386/). [Intel identification table](https://files.tholin.dev/Public/Datasheets/CPUs/80386.pdf#page=93) includes shared signatures. |
| `i386sx` | [A0 2304, B 2305, C 2306, D1 2308](https://files.mpoli.fi/unpacked/software/texts/computer/inter58d.zip/86bugs.lst). |
| `i386ex` | [A, B, C](https://mark-ogden.uk/files/intel/publications/272873-011%20Intel386%20EX%20Embedded%20Processor%20Specification%20Update-Aug04.pdf#page=13). |
| `rapidcad` | [034x](https://kib.kiev.ua/x86docs/Intel/AppNote485/241618-004.pdf#page=8), 0340 in 86Box. Letter name unknown. |
| `i486sx`, `i486sx_slenh`, `i486sx2` | SX A0, B0 and cB0. SL-enhanced D, E, aA0, aA1, aB0, aC0. SX2 aC0. |
| `i486dx`, `i486dx_slenh` | A0, A1, B2–B6, C0, C1, D0, cA2, cA3, cB0, cB1, cC0. SL-enhanced aA0, aA1, aB0. |
| `i486dx2`, `i486dx2_slenh`, `i486dx2_pc330` | A0–A2, B1. SL-enhanced aA0, aA1, aB0, aC0. The PC330 profile uses 0436. |
| `idx4` | A, with distinct reset and cache configurations. See the [486 revision and package tables](https://www.ardent-tool.com/CPU/486_Step.html) for the four 486 rows. |
| `pentium_p24t` | B1 and B2 1531, C0 1532. |
| `pentium_p54c_od5v`, `pentium_p54c_od3v` | [tA0 051A and aC0 052C](https://ardent-tool.com/CPU/docs/Intel/Pentium/spec_update/242480-024.pdf#page=185), respectively. |
| `pentium_p55c`, `pentium_tillamook` | [xA3 0544, xB1 0543, mobile myA0 0581 and myB2 0582](https://ardent-tool.com/CPU/docs/Intel/Pentium/spec_update/242480-039.pdf#page=32). |
| `pentium_p55c_od` | 1542 in the emulator. Manufacturing name unverified. |
| `pentiumpro` | [B0 0611, C0 0612, sA0 0616, sA1 0617, sB1 0619](https://pcrebuilding.altervista.org/26/INTEL%2BSSPEC%2BCPUID/Intel%2BPentium%2BPro%2B150-200MHz.html). |
| `pentium2_klamath` | [C0 0633, C1 0634](https://vtda.org/books/Computing/Hardware/Upgrading%20and%20Repairing%20PCs/URP_11th_edition.pdf#page=202). |
| `pentium2_deschutes`, `pentium2_od` | [dA0 0650, dA1 0651, dB0 0652, dB1 0653 and TdB0 1632 for OverDrive](https://datasheets.chipdb.org/Intel/x86/Pentium%20II/SpecUpdate/24333745.pdf#page=19). |
| `pentium2_xeon` | [B0 0652 and B1 0653](https://datasheets.chipdb.org/Intel/x86/Pentium%20II%20Xeon/SpecUpdate/24377610.pdf). |
| `celeron_covington`, `celeron_mendocino` | [Covington dA0 0650, dA1 0651, dB0 0652. Mendocino 0660 and 0665](https://yjfy.com/I/Intel/cpu/celeron.htm), also called mA0 and mB0. |
