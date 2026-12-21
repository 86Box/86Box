# Per-DIMM SPD images

In Expansion settings, double-click memory and select **168-pin DIMM**.
On machines with SPD, each populated socket has an **SPD…** button. Its
address follows the board's SMBus wiring. Empty sockets have no EEPROM.

The editor starts with the same bytes the machine would generate at
power-on. It accepts raw 128-byte and 256-byte images. A short image gets
128 zero bytes appended. Export writes the full 256-byte image including
unsaved edits. Part numbers use up to 18 ASCII characters. Enter JEDEC
manufacturer ID, serial, production date and CAS mask as hex bytes in
EEPROM order. Timing fields use nanoseconds. These values describe the
module to firmware and software. They do not change emulator timing.

Imports must match the memory type, module capacity, bus width and ECC
setting. The first 63 bytes must sum to byte 63 modulo 256. The editor
recomputes this checksum after changes. A compatible dump can describe
one or two ranks. Their sizes also feed the chipset row boundaries.

**Reset** restores the generated image. Changing a socket's capacity
clears its override. Selecting Automatic or switching to SIMMs clears the
module overrides when accepted. Cancel discards pending changes.

The VM config stores each override as two 128-byte hex strings in the
machine-specific Expansion section, e.g. `spd_52_0` and `spd_52_1`.
The original dump file is no longer needed. At startup, incompatible
overrides fall back to the generated image.

## Guest check

1. On an Intel SE440BX-2, select 32 MB, Empty and 64 MB.
2. Set a distinctive part number on the third DIMM. Export it, accept
   both editors, save Settings and restart.
3. In a Windows guest with a compatible SMBus reader, check for 96 MB
   total, 32 MB at `0x50`, no response at `0x51` and the edited 64 MB
   module at `0x52`. Some readers omit empty sockets.
4. Reopen the editor, export again and compare both files byte for byte.
