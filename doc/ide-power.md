# Drive power and asset overrides

Keep `86Box-expansion.rcc` beside the executable or in the app bundle’s Resources folder on macOS. It contains the [IDE power table](../src/qt/artwork/ide_power.json), card and drive catalogs, board layouts and artwork. Standard builds include sounds and fonts. ROMs remain separate.

## Add a drive profile

Save this example as `assets/ide_power.json` in the VM directory or beside the executable, then restart the VM. Use the internal preset ID from the VM configuration. The example changes only the `1997_5400rpm` preset.

```json
{
  "version": 1,
  "profiles": {
    "custom-5400": {
      "standby": [[1, 1, 25]],
      "apm": [[1, 1, 2]],
      "idle_report": 255
    }
  },
  "drives": { "1997_5400rpm": "custom-5400" }
}
```

When the guest programs standby code 1, the disk waits 25 seconds. If the guest enables APM level 1, that level requests standby after two seconds. To run the standby timer at power-on, add `"initial_timer": 1` to the profile. Remove the override to restore the bundled settings.

The first matching loose catalog overrides individual fields in the pack. Arrays replace whole arrays. The drive starts with the generic `ata` profile, then applies the selected profile to just the codes it specifies. Drives without a match use `ata`. The C backend retains generic defaults when the resource pack is unavailable.

| Field | Values |
| --- | --- |
| `standby` | Timer codes 1–255. Code 0 always disables the timer. |
| `apm` | Levels 1–127. Levels 128–254 prevent APM from initiating standby. An explicit guest timer remains independent. |
| `initial_timer` | Power-on timer code, normally 0. |
| `initial_apm` | Power-on APM level, 0 to disable or 1–254 to enable where supported. |
| `idle_report` | CHECK POWER MODE response in idle, 128 or 255. |
| `sleep_to_standby` | Set to true for drives that treat SLEEP as standby. |

Write timer rows in ascending order without overlaps as `[first, last, seconds, increment]`. Both ends are inclusive. The optional increment adds seconds per code. For example, `[1, 3, 5, 5]` means 5, 10 and 15 seconds. Delays range from 0 (off) to 86400 seconds. A standby delay of -1 with no increment marks reserved codes.

## Timing and sources

Timers run on guest time. CHECK POWER MODE leaves the motor and timer alone. A media read wakes a standby drive and waits for readiness. SLEEP normally requires a reset.

The generic standby codes follow [ATA/ATAPI-6, Table 30](https://bos.asmhackers.net/docs/ata/docs/ata-atapi-6-3b.pdf). [ATA power management](https://crs.s3lab.io/cs4348/2022/fall/_static/read/hardware/ATA8-ACS.pdf#page=56) leaves the exact APM delays to the drive. The emulator estimates these delays and the vendor-specific generic standby value.

The table maps 32 presets to family profiles. See each profile’s `source` field for table and section numbers.

- [Conner CP3024](https://www.bitsavers.org/pdf/conner/disk/00501-012_Conner_CP3024_Product_Manual_198910.pdf#page=58) and [CP2034/CP2064](https://www.bitsavers.org/pdf/conner/disk/00501-006_Conner_CP2034_CP2064_Product_Manual_199103.pdf) use different maximum delays.
- [Quantum Fireball TM](https://www.bitsavers.org/pdf/quantum/Fireball/81-111394-02_Fireball_TM_1-3.8GB_AT_Product_Manual_199610.pdf#page=95) and [Bigfoot CY](https://www.bitsavers.org/pdf/quantum/Bigfoot/810113668-01_Quantum_Bigfoot_CY_2.1_4.2_6.4_AT_Product_Manual_199611.pdf#page=87) print seconds for codes 241–251. [Fireball CR](https://www.bitsavers.org/pdf/quantum/Fireball/81-119270-01_Fireball_CR_4.3_6.4_8.4_12.7_GB_AT_Product_Manual_Nov98.pdf#page=114) prints minutes for codes 252–255. These unusual units follow the manuals and have not been verified on hardware.
- [Maxtor 541DX](https://www.seagate.com/staticfiles/maxtor/en_us/documentation/manuals/fireball_541dx_manual.pdf), [Hitachi DK23BA](https://www.manualowl.com/m/Hitachi/DK23BA-20/Manual/335319?page=52) and [Fujitsu MPE](https://www.notice-facile.com/en/manual/3050637/fujitsu%2Bmpe3xxxae) document family-specific timer values.

## Other assets and offline builds

Use `assets/cards.json` and `assets/drives.json` for catalog changes, or `assets/expansion/<machine-id>.json` for a replacement board layout. Loose sounds and fonts take priority at the same relative paths. For loaders that require native paths, 86Box extracts requested files to a private temporary directory and removes it on exit.

CMake downloads a pinned, checksum-verified archive of 86Box/assets at build time. For an offline build, pass `-DBOX_ASSETS_DIR=/path/to/assets` pointing to a checkout containing `sounds` and `fonts`. Use `-DBUNDLE_MEDIA_ASSETS=OFF` to omit them. If the download fails, CMake warns and continues without the media. No download is needed at runtime.
