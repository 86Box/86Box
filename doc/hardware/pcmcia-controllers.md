# PCMCIA ExCA, CL-PD6722, CL-PD6729, and VG-469 controllers

A PCMCIA socket controller connects the host bus to a removable 16-bit PC Card. It controls socket power, reset, address windows, status-change detection, and interrupt routing. The inserted card supplies its own Card Information Structure (CIS), configuration registers, and function hardware. This page documents the shared ExCA implementation and controller-specific behavior at revision `1489f06a74c58a7e3d15dde90370349bb117bd15`.

## Controller and card responsibilities

| Layer | State owned by that layer |
| --- | --- |
| Host attachment | ISA index/data ports or PCI BAR, PCI Command enables, physical IRQ wiring |
| Socket controller | Power, output enable, reset, five memory windows, two I/O windows, CSC events, routing |
| Card configuration | CIS, Configuration Option Register (COR), function activation and reset |
| Function chip | ATA task file, SCSI registers, or Ethernet packet engine |

A configured host window alone cannot make a powered-off card respond. A live socket does not activate a function whose COR still disables I/O. These conditions should be checked independently when a card enumerates but its driver cannot access registers.

## Power and reset

The shared controller regards a socket as live only when a card is present, the VCC bit in Power Control is set, outputs are enabled, reset is released, and any chip-specific voltage gate permits power. Power Control uses bit 4 for VCC and bit 7 for output enable. Interrupt/General Control uses bit 6 for reset release and bit 5 for I/O-card mode.

A transition into or out of the live state calls the card reset callback. For a memory-mode socket, becoming live can latch a READY change. This models logical power/reset sequencing. Analog voltage ramps, contact bounce, and arbitrary card-specific power delays are outside the current model.

## Memory address translation

Each socket has five memory windows. Host start and stop addresses are page based, with 4 KiB granularity. A separate 14-bit offset adds a card-side page displacement. The current translation is

```text
offset = (r[4] | ((r[5] & 0x3f) << 8)) << 12
card_address = (host_address + offset) & 0x03ffffff
attribute = (r[5] & 0x40) != 0
write_protected = (r[5] & 0x80) != 0
```

The 26-bit result wraps. This gives the same page arithmetic as adding a signed 14-bit displacement modulo 16384 pages. The offset is added to the host address, so it is not simply a standalone card base. For example, host page `D0h` plus offset page `3F30h` wraps to card page zero.

Attribute and common memory are separate card spaces. Attribute memory commonly carries CIS and configuration registers. Common memory may contain a function register view or data storage. The controller dispatches through different card callbacks for the two spaces.

Native word callbacks preserve a function's 16-bit data semantics where supplied. Splitting every word into unrelated byte accesses can advance an ATA data register twice or duplicate a side effect. Write protection applies to byte and word writes. CL-PD6729 supplies additional host-address bits for mapping windows above the ISA address range.

## I/O forwarding

Each socket has two I/O windows with inclusive start/stop ports. The current implementation removes an old handler before installing its replacement, so moving or disabling a window cannot leave a stale alias. Host I/O enable, window enable, socket live state, I/O-card mode, and card function enable all participate in a successful transaction.

The default forwarded card port equals the host port. Controllers with I/O-offset support add `(r[0] & FEh) | (r[1] << 8)`. The function then applies its own decode. [TE100-PC16](te100-pc16.md) uses the low five bits, while [APA-1460](apa1460.md) decodes the `340h` or `140h` range selected by COR. [CompactFlash](pccard-cf.md) supports memory and several I/O layouts.

## Interrupt sources and acknowledgement

Card IREQ and Card Status Change (CSC) are independent sources. CSC records events such as insertion, removal, or READY/battery changes. The card's function interrupt comes from its ATA, SCSI, Ethernet, or other hardware. Each source has routing and enable state before it contributes to a host IRQ or PCI interrupt.

Clearing a function's status can deassert IREQ without reading CSC. Reading or clearing CSC does not acknowledge an Ethernet ISR or a SCSI completion. If both sources, two sockets, or multiple functions share an output, the host line remains asserted until every contributing source has released it. The controller recomputes the logical OR after state changes.

The ordinary ExCA CSC register is read-to-clear. VG-469 can select explicit write-back behavior, described below. This difference is observable to interrupt handlers and cannot be handled by a universal acknowledgement sequence.

## Cirrus Logic CL-PD6722

CL-PD6722 uses an ISA index/data interface, commonly at `3E0h/3E1h`. The current model exposes ExCA identification `83h` and Chip Information identification `20h`. Misc Control 1 (`16h`) bit 5 participates in its software-interrupt behavior. That meaning does not transfer unchanged to CL-PD6729.

The device shares the ExCA window and socket engine. Its host attachment and chip-specific registers supply the Cirrus behavior around that engine.

## Cirrus Logic CL-PD6729

CL-PD6729 is a PCI-to-PCMCIA bridge with two sockets. Its modeled PCI identity is `1013:1100`, revision `07h`, class `060500h`. BAR0 covers four I/O ports, with index at `+0` and data at `+1`. The other two ports are ignored. PCI Command I/O and Memory enables gate the relevant register and window mappings.

| Register or group | Current modeled behavior |
| --- | --- |
| ExCA `00h` | Chip revision `82h` |
| ExCA `01h` bit 7 | Reads one |
| ExCA `03h` bit 4 | Set suppresses management interrupts |
| ExCA `16h` bits 6-5 | Preserved scratchpad, without the 82365 software-IRQ function |
| ExCA `1Fh` bits 5-0 | `21h`, with the late-revision association identified as an inference in source |
| Extended `05h-09h` | Host A31-A24 for the five memory windows |
| Extended `34h-37h` | `07h,20h,21h,00h` identification/capability bytes |
| Extended `38h-3Bh` | Chip-wide implementation bytes, reset `09h,53h,04h,00h` |

Extended registers are reached through ExCA `2Eh/2Fh`. The implementation bytes are shared across both sockets. Giving each socket a separate copy would change identification and configuration behavior.

IRQ output selection and board wiring are separate. The ThinkPad 380D-style default connects outputs to ISA IRQs. A PCI adapter configuration connects only IRQ3/INTA# to the slot's INTA#. Extension Control 1 chooses active-high ISA-style or active-low open-drain output modes. Some electrical interpretations in PCI wiring mode are explicitly inferred from the pin types. They are not measurements of every adapter PCB.

The principal evidence is the CL-PD6729 Preliminary Data Sheet v2.0 and recorded PCI/Linux 2.4/Windows 98 SE observations from a physical ThinkPad 380D. Suspend, low-power operation, ring indication, speaker output, precise programmed timings, ATA mode, and Zoomed Video are not fully modeled. Storing a register value does not establish operation of the corresponding circuit.

## Vadem VG-469

VG-469 uses ISA index/data ports at `3E0h/3E1h` or `3E2h/3E3h`. Before vendor unlock it identifies as `83h`, or `84h` in the modeled C-step mode. Two consecutive index-port writes, `0Eh` then `37h`, unlock the unique register areas `38h-3Fh` and `78h-7Fh`. Setting VADEMREV then exposes Vadem revision `8Dh`.

Global Control `1Eh` bit 2 selects Explicit Write Back. With it enabled, reading CSC preserves events and writing ones clears the selected bits. A driver that continues relying on read-to-clear can leave a management interrupt pending indefinitely. The software card-detect interrupt in `16h` also requires its event enable in `05h`.

Voltage Select `2Fh` affects the VCC gate. Reserved selections prevent the corresponding 3.3 V switch choice. The implementation represents allowed power states without generating analog supply voltages. The same model is used for the Siemens Simatic OP47's onboard controller and the selectable standalone controller.

## CIS parsing and Windows 9x identity

CIS consists of typed, length-prefixed tuples. Hosts walk attribute memory from zero, skip NULL tuples, and stop at END. Without `CISTPL_NO_LINK`, Linux pcmcia-cs and Windows 98 can then try a common-memory-zero link target. Cards without that common-memory chain need NO_LINK.

A Windows 9x single-function hardware ID includes the first two VERS_1 strings and a 16-bit checksum over selected tuple bodies. Recorded VxD analysis established a nibble-table implementation close to CRC-16/ARC, with high-nibble table entry `4600h` where the ordinary ARC table uses `4400h`. The source documents cross-checks against x86 execution and three Windows-generated IDs.

The emulator builds some CIS images to provide the intended resource description and original-driver match. A vendor subtuple with code `C1h` adjusts the checksum to the INF's expected value. These constructed identities are compatibility data, and they must not be cited as byte-for-byte physical EEPROM dumps.

PC Card 95 multifunction support maintains per-function configuration, supports up to four functions, and combines their IREQ contributions. Per-function ownership is needed when a network and another function use the same card-level output.

## Source and verification limits

The [ExCA engine](../../src/pcmcia/pcic_exca.c), [CL-PD6722](../../src/pcmcia/pcic_pd6722.c), [CL-PD6729](../../src/pcmcia/pcic_pd6729.c), [VG-469](../../src/pcmcia/pcic_vg469.c), and [CIS builder](../../src/pcmcia/pccard_cis.c) are the implementation references. This documentation change adds no electrical measurement or new guest regression result. Historical observations retain their device, driver, and inference limits.
