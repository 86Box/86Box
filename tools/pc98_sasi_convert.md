# PC-98 MS-DOS HDI to SASI HDI

`pc98_sasi_convert.py` copies an MS-DOS installation between HDI images.
The source uses 17 sectors per track (512 bytes each). The new SASI
image uses 33 sectors per track (256 bytes each). Use the converter
to choose a target layout or add a startup command. For automatic
import of complete volumes, see
the [PC-9801-27 controller](../doc/specifications/pc98-storage.md#nec-pc-9801-27-sasi).

```powershell
py -3 tools\pc98_sasi_convert.py source.hdi output.hdi --template sasi.hdi
```

Both images need an active partition in a PC-98 `IPL1` partition table
and a FAT12 or FAT16 volume with the same logical sector size. The source
root must contain `IO.SYS`, `MSDOS.SYS` and `COMMAND.COM`.

The template supplies the disk geometry, IPL, partition table and FAT
layout. The converter replaces its files in the output with the source
files and adjusts the source boot loader for the new layout. It preserves
8.3 names and volume labels, skips empty directories and long filename
entries, and copies only the active volume. Both input images stay
unchanged. The output path must be new.

Use `--launch GAME.BAT` to append a command to `AUTOEXEC.BAT`. The
converter skips the addition if the last active command already runs
the same program.
