# Sound card photographs

The drawings in `src/qt/artwork/sound_cards.json` use the component side, with the bracket on the right for ISA and MCA and on the left for PCI. The linked photographs are the visual references. None of the photographs are included in the application.

Sizes are estimates from the ratio of the PCB to the edge connector. The origin is the top left of the board body in millimetres. Sloping photographs, uneven cropping and short or interrupted contact strips make this approximate. Where the edge is obscured, the bracket and similar boards provide secondary scale references.

The capacity choices follow the native device configurations in `src/sound/snd_sb.c` and `src/sound/snd_gus.c`. Creative stores KiB in `onboard_ram`. The SB32 starts without sample RAM. AWE32 uses its on-board package positions through 512 KiB, then both SIMMs. AWE64 uses a proprietary expansion module above its standard 512 KiB, 1 MiB or 4 MiB population. Its 26- and 24-pin headers use a 2 mm grid and are spaced 36 mm apart. A representative 36 × 44 mm daughterboard covers the pair when populated. Fixed packages remain drawn even if emulation disables on-board memory.

The angled sockets use the [OKI 1990 Memory Data Book, module outlines](https://bitsavers.trailing-edge.com/components/oki/_dataBooks/1990_OKI_Memory_Data_Book.pdf#page=56) for 30- and 72-pin modules and the [Elpida module drawing](https://dtsheet.com/doc/456988/elpida-ebs21rc2acna-7a) for 168-pin DIMMs. On the cards below, the 30-pin module is 88.9 mm long with contacts at 2.54 mm. The CT2760 and [populated Gravis PnP](https://flaterco.com/kb/audio/ISA/GUS_PnP.jpg) photographs guide the open socket frames, spring clips and module overlap. Projected heights and chip populations represent example modules. Configured capacity determines which sockets are occupied.

Gravis uses a selector in `gus_ram`. Classic banks are pairs of 128 KiB chips. The MAX and ACE add one 512 KiB package. The PnP drawing shows the two physical SIMM slots and treats 512 KiB as base memory. Selector values 3, 5, 6 and 9 show both slots occupied. The 16 MiB emulation option exceeds the [photographed board’s usual 8 MiB expansion](https://www.dosdays.co.uk/topics/Manufacturers/gravis.php).

The MCA drawings show the main edge connector. Any additional extensions and the blue plastic handles on some cards are omitted.

Each row describes a representative population. IDs grouped in a row share that drawing. Some options change the emulated firmware or wiring without changing the visible packages. The drawings show major chips and connectors, along with selected mounting holes and capacitors. Reference designators, labels, pin counts and the distribution of passives are illustrative where unreadable. Rectangular bodies represent the audio jacks. Empty C/MS sockets use the generic socket symbol. The drawings omit traces, logos, reverse-side parts, printed legends and most small components.

## Innovation ISA

| Device ID | Photograph | Layout notes |
| --- | --- | --- |
| `ssi2001` | [Innovation 88-1011, 1989](https://retronn.de/imports/hwgal/hw_sound_card_innovation_ssi_2001__front.html) · [Component side](https://retronn.de/hwpics/sound_card_innovation_ssi_2001__front.jpg) | The photographed board has the CSG 6581R4 AR in a vertical DIP-28, two discrete logic columns, a game port with an NE558N timer, two SIP networks and a mono RCA output. |

The 8-bit ISA tongue gives an estimated 136 × 106 mm PCB. The component side has two groups of ten visible gold fingers. The [three jumper banks](https://vgmpf.com/Wiki/index.php/SSI_2001) select joystick sensitivity, game port enable and sound I/O address. JP2 and JP3 follow the game port and I/O address settings. JP1 is illustrative. Selecting U10 in device properties changes the SID. The [photographed card](https://retronn.de/imports/hwgal/hw_sound_card_innovation_ssi_2001__front.html) carries a 6581R4 AR. An 8580 is a virtual substitution only. The two faint lower-left decoders are inferred from the [Renovation circuit parts list](https://pcbkit.io/boards/roybaer/renovation_ssi_2001). Reference designators are local to the drawing.

## Creative ISA

| Device IDs | Photograph | Layout notes |
| --- | --- | --- |
| `cms` | [Creative Music System](https://www.dosdays.co.uk/topics/images/Creative_Music_System.png) | Two vertical synthesizers, volume wheel and paired outputs. |
| `sb` | [CT1320](https://www.dosdays.co.uk/topics/images/Soundblaster-1.0-ct1320.png) | Two SAA1099s below the DSP, discrete logic at left. |
| `sb1.5` | [CT1320 family](https://www.dosdays.co.uk/topics/images/Soundblaster-1.0-ct1320.png) | Same early board with the two optional C/MS chips omitted. |
| `sb2.0` | [CT1350B](https://www.dosdays.co.uk/topics/images/Creative%20CT1350B%20A.png) | Integrated logic at lower left and two empty C/MS positions. |
| `sbprov1` | [CT1330](https://www.dosdays.co.uk/media/creative/ct1330/sbp_ct1330_1%20%28Small%29.jpg) | Two OPL2 packages in the centre and a vertical CD interface. The Pro has the long ISA edge despite its software device flag. |
| `sbprov2` | [CT1600](https://www.dosdays.co.uk/topics/images/dusko_ct1600_recapped_1%20%28Small%29.png) | Single OPL3 in the lower half, two top-left controllers and a vertical CD interface. |
| `sb_vibra16s` | [CT2800](https://www.dosdays.co.uk/topics/images/CT2800.png) | ViBRA 16S with the upper left Wave Blaster header and discrete FM. |
| `sb16_pnp_ide` | [CT2940](https://www.dosdays.co.uk/topics/images/creative_soundblaster_16pnp_ct2940.png) | IDE populated below the wavetable connector. |
| `sb16_pnp` | [CT2940 family](https://www.dosdays.co.uk/topics/images/ct2940_1.jpg) | Non-IDE variant represented with the drive header removed. |
| `sb_vibra16c` | [CT2960](https://www.dosdays.co.uk/topics/images/SoundBlaster-Vibra-16C-CT2960-ISA-1996.png) | ViBRA 16C, left-side IDE header. |
| `sb_vibra16cl` | [CT4100](https://www.dosdays.co.uk/topics/images/ct4100_1.jpg) | Compact controller at the bottom left, audio headers along the top. |
| `sb_vibra16xv` | [CT4170](https://www.dosdays.co.uk/topics/images/thumbs/creative_Sb16_waveffects%28CT4170%29.jpg) | Short board with three audio jacks and paired output devices. |

## Creative wavetable, Media Vision and Gravis

| Device IDs | Photograph | Layout notes |
| --- | --- | --- |
| `sbawe32` | [CT2760](https://www.dosdays.co.uk/topics/images/ct2760_019401.jpg) | Rev 019401, paired angled SIMMs, three vertical CD headers, EMU8000 above centre-left, CT1748A below the mixer. Also see the [one-module photograph](https://dosdays.co.uk/topics/images/sb_ct2760_19401.jpg). |
| `sb32_pnp` | [CT3600](https://www.dosdays.co.uk/topics/images/sb_ct3600.jpg) | ViBRA-based SB32, with twin SIMM slots and vertical IDE. |
| `sbawe32_ide_pnp` | [CT3980](https://www.dosdays.co.uk/topics/images/thumbs/creative_awe32-CT3980.jpg) | IDE PnP layout with three large upper controllers. |
| `sbawe32_pnp` | [CT3990 family](https://www.dosdays.co.uk/topics/images/ct3990.jpg) | Shared AWE32 layout with the drive interface omitted. |
| `sbawe64` | [CT4380](https://www.dosdays.co.uk/topics/images/thumbs/Creative_Labs_Soundblaster_AWE64_Value_CT4380.jpg) | Square lower wavetable processor and left-side expansion. |
| `sbawe64_ide` | [CT4380 family](https://www.dosdays.co.uk/topics/images/thumbs/Creative_Labs_Soundblaster_AWE64_Value_CT4380.jpg) | Variant with the vertical IDE header populated. |
| `sbawe64_gold` | [CT4390](https://www.dosdays.co.uk/topics/images/ct4390_1.jpg) | Dark PCB with paired outputs, extra memory and gold-coloured jack positions represented by standard sockets. |
| `sbawe64_value` | [CT4500](https://www.dosdays.co.uk/topics/images/ct4500_1.jpg) | Two long upper memory positions and no IDE header. |
| `pas` | [Original Pro AudioSpectrum](https://www.dosdays.co.uk/topics/images/original_proaudiospectrum.jpg) | Two vertically stacked OPL2 packages and narrow rear interface. |
| `pasplus` | [Pro AudioSpectrum Plus](https://www.dosdays.co.uk/topics/images/pas-plus.jpg) | Two horizontal synthesis packages above the main logic. |
| `pas16`, `pas16d` | [PAS16](https://www.dosdays.co.uk/topics/images/pas16_1.jpg) | Left drive connector and large lower controller. The D variant shares this layout without revision-specific changes. |
| `thunderboard` | [Thunder Board](https://www.dosdays.co.uk/topics/images/mv_thunderboard.jpg) | Top volume wheel and long vertical packages at left. |
| `jazz16` | [Pro Sonic 16](https://www.dosdays.co.uk/topics/images/mv_prosonic16_scsi_1.jpg) | SCSI-equipped example with volume wheel. |
| `gus`, `gusv34`, `gusv37` | [UltraSound Classic](https://www.dosdays.co.uk/topics/images/gus_with256K.png) | Twin columns of RAM sockets beside the GF1. Revisions 3.4 and 3.7 use this representative Classic population. |
| `gusmax` | [UltraSound MAX](https://www.dosdays.co.uk/topics/images/gusmax.png) | GF1 moved towards centre, CD headers at left, codec to the right. |
| `guspnp`, `guspnp_new` | [UltraSound PnP](https://www.dosdays.co.uk/topics/images/gus_pnp.png) | Two angled SIMM connectors at left, central InterWave. Both ROM versions use this board. |
| `gusextreme` | [UltraSound Extreme](https://www.dosdays.co.uk/topics/images/gravis_extreme_1%20%28Small%29.jpg) | GF1 and AudioDrive side by side, vertical memory and two amplifiers. |
| `gusace` | [UltraSound ACE](https://pixelatedarcade.s3.us-east-005.dream.io/pictures/TechAttribute/48/picture_d5b0-gravis-ultrasound-ace-card.jpg) | Short red board with a single optional memory socket below the fixed sample RAM. |
| `guspnp_nocd` | [UltraSound PnP](https://www.dosdays.co.uk/topics/images/gus_pnp.png) | The same InterWave card shown without the IDE header. |

## AudioDrive, Yamaha, Ensoniq and related PCI cards

| Device IDs | Photograph | Layout notes |
| --- | --- | --- |
| `ess_es1688`, `ess_ess0102_pnp`, `ess_ess0968_pnp` | [ES1688F](https://www.dosdays.co.uk/topics/images/ess1688f.png) | ES1688F board with separate lower controller. The jumper and PnP configurations share this physical example. |
| `ess_es1788` | [ES1698](https://www.dosdays.co.uk/media/ess/ES1698/es1698_crizalis_front%20%28Small%29.jpg) | ES1698 example for the combined 1788/1698 entry. Square chip towards the lower left. |
| `ess_es1868` | [ES1868F](https://www.dosdays.co.uk/media/ess/ES1868/ess-es1868f-lwha111860_1_orig.jpg) | Labway board with the IDE header along the short edge. |
| `ess_es1869` | [ES1869](https://www.dosdays.co.uk/topics/images/thumbs/es1869.png) | Low profile strip with raised game connector, approximated within the board rectangle. |
| `ess_solo1` | [Solo-1](https://www.dosdays.co.uk/topics/images/ess_solo_1.png) | Square controller at lower right and vertical oscillator. |
| `ymf718` | [Labway A151-510](https://www.dosdays.co.uk/topics/images/A151-510%20front.jpg) | Long IDE connector, two oscillators and separate amplifier. |
| `ymf719` | [Labway A151-A00](https://www.dosdays.co.uk/media/yamaha/Audician32/labway_a151_a00_front_targeted%20%28Small%29.jpg) | OPL3-SA3 with paired crystals and room for optional synthesis. |
| `ymf724`, `ymf724f` | [YMF724](https://www.ixbt.com/multimedia/images/ym724.jpg) | YMF724 in the lower half, YMF730 codec above left. The F revision shares the board. |
| `es1370` | [AudioPCI](https://www.dosdays.co.uk/media/ensoniq/AudioPCI/1370/ensoniq_es1370_front_targeted%20%28Small%29.jpg) | Controller low on the board, codec above it and audio headers along the top. |
| `es1371` | [AudioPCI 5000](https://www.dosdays.co.uk/media/ensoniq/AudioPCI/1371/ensoniq_audio_pci_5000_es1371_front_targeted%20%28Small%29.jpg) | Three black input headers and the controller towards the lower right. |
| `sscape` | [Soundscape S-2000](https://www.dosdays.co.uk/media/ensoniq/Ensoniqsss-2000.png) | Twin upper drive headers, memory bank under them and three large top-row packages. |
| `es1373` | [Creative ES1373](https://cdn11.bigcommerce.com/s-a1x7hg2jgk/images/stencil/608x608/products/5388/247684/Compaq-113897-PCI-Sound-Card-with-Game-Port-Creative-Labs-5200-ES1373-TESTED_215384__47366.1707141537.jpg?c=2) | Compaq card with three top headers and compact controller. |
| `ct5880` | [CT4810 with CT5880](https://vogonsdrivers.com/images/sb128pci_-_ct4810_-_chip_5880_-_driver_packages.zip.jpg) | Three jacks and small codec above the main chip. |
| `ymf744`, `aw744l2` | [AOpen AW744L II](https://www.philscomputerlab.com/uploads/3/7/2/3/37231621/dsc-2940_orig.jpg) | Dark board with four audio jacks and oscillator above the synth. |
| `ymf754` | [YMF754 board](https://www.dearhoney.idv.tw/SoundCard/YMF744/ymf754_soundcard.jpg) | Lower right synthesis chip under a vertical oscillator. |
| `waveforce192xg` | [Yamaha WaveForce](https://pc.watch.impress.co.jp/docs/article/980907/yamaha.jpg) | Oblique perspective. Placement approximated using the YMF724 board above. |
| `ess_es688`, `ess_ess0100_pnp`, `ess_ess0968_pnp_es688` | [ES688F Edison Gold](https://secondpc.ru/image/cache/catalog/1-zvuk-karta/new-2019/isa/zvukovajakartaisaessaudiodrivees688fedisongold-1000x1000.jpg) | Three stacked drive interfaces and an upright central controller. PnP IDs use this same controller-family layout. |

## Aztech, Crystal and other adapters

| Device IDs | Photograph | Layout notes |
| --- | --- | --- |
| `azt1605` | [Nova 16](https://www.dosdays.co.uk/topics/images/aztech_nova_16.jpg) | Representative Nova family board with three drive interfaces. Extra revisions vary. |
| `aztpr16` | [MMSN837](https://www.dosdays.co.uk/topics/images/i38-mmsn837_1.jpg) | Parallel drive headers beside the lower-left controller. |
| `azt2316a` | [MMSN850](https://www.dosdays.co.uk/topics/images/aztech_mmsn850_front.jpg) | AB family without populated drive header bank. |
| `azt2316r` | [Pro 16 II](https://www.dosdays.co.uk/topics/images/aztech_sound_galaxy_pro16ii.jpg) | Paired metal oscillators beside codec and lower interface. |
| `azt2320` | [Multimedia Pro 16V](https://www.dosdays.co.uk/topics/images/i38_sn96116.jpg) | Representative 16V family placement. The rectangular outline omits the diagonal PCB cut. |
| `cs4236b` | [CS4236 family](https://www.dosdays.co.uk/topics/images/cs4236_card.jpg) | Short 4236-family example, including rear audio and game ports. |
| `cs4235` | [Crystal CS4235](https://www.njuskalo.hr/image-xlsize/zvucne-kartice/retro-isa-zvucna-kartica-crystal-cs4235-slika-155253010.jpg) | Low-profile board with raised game port. The outline includes the bracket extension. |
| `ad1816` | [SY1816-V14](https://www.computer-retro.de/Bilder/Soundkarten/SY1816-V14-Analog-Devices-AD1816AJS-SoundPort-FCC-ID-LWCSY1816L-SN-911254-ISA-1997.jpg) | Compact example with lower-left controller and grouped inputs. |
| `opti_82c930` | [OPTi 82C930](https://www.dosdays.co.uk/topics/images/opti_82c930.jpg) | Three vertical interface blocks and smaller control jumpers at lower left. |
| `opti_82c931` | [OPTi 82C931](https://a.allegroimg.com/original/1e4b96/c1da62db4651aa0f3d91420058fa) | Board viewed with the game connector low on the right, IDE at the opposite edge. |
| `wss` | [Microsoft Windows Sound System](https://cdn-d.amibay.com/data/attachments/168/168660-adc1691a66c47d240b70a2bc3cdcc853.jpg) | Tall codec near the centre, two crystals below and a cluster of audio connections. |
| `vortex2` | [Aureal SQ2500](https://www.ixbt.com/multimedia/aureal/sq2500/sq2500-1.jpg) | AU8830 at lower right with two codecs above it and five bracket sockets. |
| `cmi8738` | [CMI8738](https://img.ricardostatic.ch/images/970f8c9d-590b-407d-b4c3-96d3c4fb6ca1/t_1000x750/soundkarte-cmedia-cmi8738pci-6ch-sound-card-3d-audio-board) | Six-channel example with five jacks. Approximate chip locations from an angled view. |
| `adlibgold` | [AdLib Gold](https://www.dosdays.co.uk/topics/images/adlib_gold.png) | Long amber card with the large ASIC in the lower half and two rear connector groups. |
| `soundman` | [PC-Soundman](https://www.dosdays.co.uk/topics/images/rainbow_adlib.png) | Compact FM-only AdLib-compatible design. The interrupted ISA pad row is drawn as a standard bank. |
| `sbmcv` | [Creative CT5320](https://www.ardent-tool.com/sound/Sound_Blaster_MCV_Photo_Front.jpg) | Long MCA card with discrete logic and large square controller. Edge includes the main MCA bank only. |

## Micro Channel and additional ISA cards

| Device IDs | Photograph | Layout notes |
| --- | --- | --- |
| `adlib_mca` | [AdLib MCA](https://www.ardent-tool.com/sound/AdLib_MCA_Photo_Front.jpg) | Two large packages at left, volume control above output. |
| `sbpromcv` | [CT5330](https://www.ardent-tool.com/sound/Sound_Blaster_Pro_MCV_Photo_Front.jpg) | Two small controllers above the large ASIC, OPL3 at lower right and vertical game connector. |
| `chipchat_16_mca` | [ChipChat rev B](https://www.ardent-tool.com/sound/ChipChat_Rev_B_Photo_Front.jpg) | ESS above two interface controllers with expansion area at left. |
| `soundpiper_16_mca` | [SoundPiper 16](https://www.ardent-tool.com/sound/SoundPiper_16_2A_Photo_Front.jpg) | Compact ES688 layout with two blue adjustments near rear edge. |
| `soundpiper_32_mca` | [SoundPiper 32](https://www.ardent-tool.com/sound/SoundPiper_32_Photo_Front.jpg) | QLogic controller below clock, AudioDrive above central buffer row. |
| `acpa_mca` | [IBM short Audio Capture and Playback Adapter](https://www.ardent-tool.com/sound/ACPA_Short_Photo_Front.jpg) | Drive-side expansion header and lower interface chip on the short board. |
| `sb16_reply_mca` | [Reply Sound Blaster 16](https://www.ardent-tool.com/sound/Reply_SB16_Photo_Front.jpg) | Non-SCSI model with central Reply controller and upper ViBRA. |
| `acermagic_s20` | [AcerMagic S20](https://cdn11.bigcommerce.com/s-a1x7hg2jgk/images/stencil/608x608/products/6639/253648/Acer-94362-4-16-Bit-ISA-Magic-S20-Audio-Card-w-CD-ROM-Controller-TESTED-Win95_30773__14759.1707197312.jpg?c=2) | Acer board with drive headers and prominent output capacitor group. Oblique view limits precision. |
| `cs4232` | [TerraTec Maestro 32/96](https://retronn.de/hwpics/sound_card_terratec_maestro_3296_front.jpg) | CS4232 example with a populated wavetable section, sample ROMs and front-edge expansion header. |

## SSI-2001 audio profiles

The hexadecimal `sid_config` values 0 and 1 retain the original 6581 and 8580 families. The [bundled reSIDfp measurements](../src/sound/resid-fp/WaveformCalculator.cpp) support three combined-waveform profiles per family. The R4 AR uses the R3 average because this engine has no dedicated R4 AR measurement. These presets approximate individual chips and do not simulate the SSI analogue circuit.

| Value | SID marking | Combined waveforms |
| --- | --- | --- |
| 0 | 6581R4 AR | Average (R3 0486S) |
| 1 | 8580R5 1088 | Average |
| 2 | 6581R2 4383 | Weak |
| 3 | 6581R2 0384 | Strong |
| 4 | 6581R3 0486S | Average |
| 5 | 8580R5 4887 | Weak |
| 6 | 8580R5 1489 | Strong |

The decimal `sid_adjustment` setting now controls each chip's filter curve from 0 to 1. Invalid settings fall back to 0.5. Earlier versions read this decimal as an integer and applied a global 6581 range setting, so existing machines may sound different.

### Audio core

The embedded core comes from [libresidfp 1.3.0](https://github.com/libsidplayfp/libresidfp/tree/5393471a02a505ff43aa710148b2d35289b72c31). The build uses the internal SID class, with the original 86Box lowercase `sid.h` filename and the build flags supplied by CMake. The sample-count overload of `clock` fills exactly the requested output buffer.

The 6581 options let you select the core's filter capacitors (330, 470 or 2200 pF) and stronger combined pulse and sawtooth operation. These are emulation options independent of the chip marking. The default is the core's 470 pF setting with strong pulse and saw disabled. They have no effect on the 8580. The capacitor setting is reapplied for each card's audio block because the library shares its coefficient table.
