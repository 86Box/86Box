# Ethernet and SCSI card references

The component layouts use front photographs with the edge length as a scale reference. Perspective, small package pin counts and the heights of connectors are approximate. These are representative boards, including shared variants where noted. The selected emulator device still determines the actual features.

| Reference | Device IDs | Layout |
| --- | --- | --- |
| [EtherLinkIII](https://i.ebayimg.com/00/s/MTIwMFgxNjAw/z/SS8AAOSwBTlizBAC/%24_57.JPG?set_id=8800005007) | `3c509b` | EtherLink III Combo with the tall AUI between twisted pair and coax. The photo shows both ISA tongues even though 86Box permits an 8-bit bus. |
| [EtherLinkXL](https://prellelectronics.com/cdn/shop/products/3Com3C905B-TX1_1024x.jpg?v=1617399216) | `3c905b`, `3c905`, `3c900b` | 3C905B-TX, rotated to put the bracket at left. The other XL adapters share this TX board as a representative view. |
| [Realtek8139](https://files.ekmcdn.com/itinstock/images/realtek-rtl8139c-low-profile-network-adapter-pci-network-interface-card-10-100mb-%282%29-40003-p.jpg?v=0e1c1353-59d1-4aa2-9e09-e6876ca6051d) | `rtl8139c+` | RTL8139C low-profile example for the C+ with an upright boot ROM socket and a crystal along the top edge. |
| [Realtek8029](https://pc-1.ru/pic/big/1521940.jpg) | `ne2kpci` | Combo card with the converter to the left of the RTL8029AS and an upright boot ROM at right. |
| [PCnetFastPlus](https://retronn.de/hwpics/pcnet_fastp.jpg) | `pcnetfastplus` | Dual-key Am79C972B example with stacked Altima transceivers and an upper-right boot ROM socket. |
| [PCnetISA](https://www.oldpcmuseum.com/images/photoalbum/album_83/dsc_0465.jpg) | `pcnetisaplus`, `pcnetisa`, `pcnetisa2` | PCnet-ISA+ example with a left-hand ROM socket. Other ISA members use the same general arrangement. |
| [Pro100Plus](https://nicmania.sakura.ne.jp/nic/img/pro100p/pro100p_c.jpg) | `i82558`, `i82557` | Intel PRO/100+ photo, also used to represent the earlier PRO/100. Dual-key edge, transformer and square boot socket. |
| [AHA1542CF](https://i.ebayimg.com/images/g/MSkAAOSw-pllnWfh/s-l1200.jpg) | `aha154xcf`, `aha154xc`, `aha154xcp` | C-series representative board with two internal headers, paired firmware ROMs and long external connector. The FDC option varies. |
| [AHA2940](https://i.ebayimg.com/00/s/MTExNVgxNTAw/z/wHQAAOSwV4Rl9Kgm/%24_57.JPG?set_id=880000500F) | `aha2940`, `aha2940u` | AIC-7870 with one internal 50-way header, central controller, firmware ROM and metal oscillator. The Ultra variant shares this narrow layout. |
| [AHA2940U2W](https://cdn-ak.f.st-hatena.com/images/fotolife/y/yarufu101/20230402/20230402113812.jpg) | `aha2940u2` | Ultra2 Wide board with an additional high-density header at the top. Header recess simplified. |
| [DC390F](https://electrelic.com/electrelic/sites/default/files/pictures/node/861/DC390F-01.JPG) | `ncr53c875` | Tekram DC-390F layout for the 53C875. The non-F DC-390 uses a different controller and is intentionally excluded. |
