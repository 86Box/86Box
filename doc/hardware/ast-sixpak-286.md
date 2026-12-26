# AST SixPak 286 memory setup

Configure the card with `SMART6.COM` before running the SuperPak installer.
The board number selects the jumper and the saved configuration file. For
example, board 4 (E12) uses `nvr/a6pak286_4.nvr`. Keep that setting when
reopening the VM.

## First boot

1. Boot DOS without REMM. Run `SMART6` from the SixPak 286 disk.
2. Choose **C. Set SixPak 286 Configuration**, then **B. Automatic Mode
   - All Expanded** for EMS. **A. Automatic Mode - All Linear** allocates
   conventional and extended memory instead.
3. Check the totals. Press Esc until you reach **Exit and Save**, then
   confirm both prompts with Y. Power the VM off and back on. If the BIOS
   reports a memory configuration change, save the new memory size.
4. For EMS, run `INSTALL` or copy the disk's REMM 4.41 to the boot drive
   and add `DEVICE=C:\REMM.SYS` to `CONFIG.SYS`. Restart DOS.

**View SixPak 286 Configuration** shows N/A on a new card. SMART6 uses the
factory record's invalid checksum to identify a card eligible for automatic
configuration. To change an already saved configuration, use Manual Mode.

For a 4096 KB card in All Expanded mode, SMART6 reserves enough RAM to bring
conventional memory up to 640 KB. On the MR 286 with IBM EGA in
[issue #10428](https://github.com/86Box/86Box/issues/10428), the expected
results are as follows.

| Motherboard RAM | SixPak backfill | Expanded memory | 16 KB EMS pages |
| --- | --- | --- | --- |
| 256 KB | 384 KB starting at 256 KB | 3712 KB | 232 |
| 1024 KB | 0 KB | 4096 KB | 256 |

## Troubleshooting

- **INSTALL stops at “Testing for expanded memory boards”.** If it detects
  zero boards, INSTALL 1.32.02 enters a copy loop with CX already zero. The
  LOOP instruction at offset 4474h wraps the count and the copy overwrites
  the return address. This also happens without a card. Check the saved
  SMART6 settings and restart the VM before running INSTALL.
- **REMM 4.70 opens MR BIOS setup.** Its probe for a different device at
  E8h calls into the BIOS before it reaches the SixPak. On this machine
  `DEVICE=C:\REMM.SYS /I=E8-E8` skips that probe. The supplied 4.41 driver
  needs no such option.
