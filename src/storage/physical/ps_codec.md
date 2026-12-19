# Magnetic sector channel

The serializer converts one 512-byte sector to clock cells in on-media order. A set cell requests a reversal of write current. Following cells can leave the field in either polarity. The magnetic model determines which reversals survive, and the separator estimates clock cells from the resulting voltage peaks. Only that recovered cell stream reaches the decoder.

## Implemented formats

| Property | MFM | RLL (2,7) |
| --- | --- | --- |
| Source bit rate on a typical ST-412 interface | 5 Mbit/s | 7.5 Mbit/s |
| Corresponding clock | 10 MHz | 15 MHz |
| Clock cells per record | 9,184 | 9,344 |
| Minimum and maximum reversal intervals in the coded data | 2 to 4 cells | 3 to 8 cells |
| ID and data sync positions in cells | 224 and 640 | 288 and 800 |
| Nominal payload position in cells | 672 | 832 |

At 3,600 RPM, 17 MFM or 26 RLL sectors fit in one revolution at these clocks. The balance of the track can serve as index and inter-record space. Records here are independent. There is no model of the index splice or adjacent sector overwrite.

**MFM.** The clock cell precedes the data cell and is set only between consecutive zero data bits. The encoder carries that history across bytes. It writes one missing-clock A1 sync word (4489 hex) before each field. The header packs the upper two cylinder bits into the identifier, then stores the low cylinder byte, head with the 512-byte size bits, and a one-based sector number. The data identifier is F8 hex. These choices follow the [Western Digital WD1002-WX2 technical reference, Figure 2](https://minuszerodegrees.net/manuals/Western%20Digital/WD1002-WX2/WD1002-WX2%20-%20Technical.pdf#page=6) and the [WD1010 controller description](https://www.tiffe.de/Robotron/misc/Winchester-HD/Western_Digital/western_Digital.pdf#page=171). Gap lengths are a representative CRC configuration.

**RLL.** A variable-length prefix code consumes two to four source bits at a time, even across byte boundaries. It uses the IBM Endec mapping reproduced in [Upgrading and Repairing PCs, table 14.4](https://vtda.org/books/Computing/Hardware/Upgrading%20and%20Repairing%20PCs/URP_6th_edition.pdf#page=661). Zero padding in the postamble finishes the final codeword, then whole filler codewords complete the fixed-length record. The illegal 1008 hex address mark has eight zero cells between its transitions. The 4B logical mark, FE header identifier, separate cylinder bytes, head and sector bytes, F8 data identifier and sync field lengths follow [US4979054A, claims 1–3](https://patents.google.com/patent/US4979054A/en#claims). The code table and checks are independent modeling choices. The patent specifies seven bytes of data ECC. This implementation uses a two-byte detection CRC and does not correct a damaged sector.

**Validation.** Both formats use polynomial 1021 hex with an initial FFFF hex register, no reflection or final XOR, and high byte first. Checks cover the logical mark through the last field byte. The decoder searches for each mark within 16 clock cells of its nominal position, validates the requested ID including its CRC, verifies all clock bits or codewords, and checks the data CRC before returning bytes. Unused gap cells can be damaged without losing the sector. A failed read leaves the destination unchanged.

The optional geometry maps LBA to cylinder, head and sector. The codec defaults to four heads and 17 or 26 sectors per track. Its caller can supply different values. Addresses beyond the ID widths contribute overflow bits to the ID CRC seed. That is a simulator extension for translated images. It does not imply a historical disk format.

## Profile selection

- The ST-506, ST-412, ST-225, ST-251 and MiniScribe 4020 and 8425 profiles select MFM. Sources include the [ST-412 service manual](https://www.bitsavers.org/pdf/seagate/mfm/ST-412/ST406_412_419_Service_Manual_198310.pdf#page=13), [ST-225 OEM manual](https://retrocmp.de/hdd/seagate/Seagate_ST225_OEM-Manual_Oct85_OCR.pdf#page=37), [ST-251 family manual](https://bitsavers.org/pdf/seagate/mfm/ST-251/36035-001A_ST251_ST251R_ST277R_Product_Manual_Feb87.pdf#page=11) and [MiniScribe IV data sheet](https://bitsavers.computerhistory.org/pdf/miniscribe/brochures/Miniscribe_IV_Brochure_1983.pdf#page=2). The controller determines the sector framing on ST-412 interfaces. No claim is made that every host controller used the same format.
- The [archived Seagate ST3120A specification](https://www.powernet.co.za/info/tables/disk/hdd/seagate/st3120a.htm) lists zoned RLL (2,7), three physical heads and an internal rate up to 15 Mbit/s. This supports a 30 MHz maximum clock under the selected code. Zone boundaries, lower rates and framing remain estimates.
- The [Quantum Bigfoot data sheet](https://www.seagate.com/staticfiles/maxtor/en_us/documentation/data_sheets/bigfoot_datasheet.pdf#page=2) specifies 16/17 PRML. Its detector is outside this peak-detection model. The ST314220A, unidentified MiniScribe and SCSI variant have no automatic mapping. IDE describes the host interface and does not establish a recording code.

## Tests

The sector_codec test covers known marks and check bytes, transition intervals, boundary addresses, repeated and randomized payloads, CRC failure from a field splice, damaged symbols, an incorrect address, bounded alignment recovery and unchanged destination on failure. It also writes and reads through the magnetic model at 10, 15 and 30 MHz with both solvers and checks the zero-current failure case.
