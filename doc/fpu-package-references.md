# Coprocessor packages in Expansion

The processor dialog uses the same FPU choices as Machine settings. The
appearance selector chooses an illustration for that family. Changing an
appearance has no effect on instructions, timing or the guest's CPU ID.
The separate Weitek checkbox uses the existing 3167 and 4167 eligibility
checks. A 487SX is a replacement processor in the upgrade position.

The external resource `artwork/fpu.json` groups rows by FPU family. Each
row gives a stable appearance ID, display name, footprint, base colour and
surface treatment. The first entry is the default. Keep IDs stable across
translations. Measured layouts only draw a chip in a matching FPU footprint.
On estimated layouts the x87 and Weitek positions are illustrative.

## References

- The [DOS Days gallery](https://www.dosdays.co.uk/topics/math_coprocessors.php)
  and [coprocessor guide](https://www.infania.net/misc/coproc.html) show
  the package families, ceramic lids, plastic bodies and orientation
  marks used for the Intel, AMD, Cyrix, IIT and ULSI examples.
- [Intel 80C187](https://datasheets.chipdb.org/Intel/x86/8018x/datashts/80187/27064004.PDF#page=1)
  specifies a 40-pin CERDIP and a 44-pin PLCC.
- [AMD 80C287](https://datasheet.octopart.com/P80C287-10-AMD-datasheet-182223312.pdf#page=3)
  covers the 40-lead and 44-lead versions.
  [Cyrix 83S87](https://www.ardent-tool.com/CPU/docs/Cyrix/387/83s87.pdf#page=107)
  specifies the ceramic J-lead version. The [Cyrix gallery](https://www.cpu-collection.de/?l0=co&l1=Cyrix&l2=FPU)
  shows the plastic and ceramic versions. They share the PLCC socket
  outline in the renderer. The DX family uses a 68-pin grid instead.
- [Weitek 3167 mechanical drawing, figure 4](https://www.geekdot.com/uploads/files/Weitek/WTL_3167_specs.pdf#page=7)
  gives the 121-pin grid with 2.54 mm spacing and a 35.56 mm maximum
  envelope. The [4167 photograph](https://de-academic.com/dic.nsf/dewiki/1496535)
  and [1993 processor guide](https://schematicsforfree.com/files/Digital/Microprocessors/Microprocessor%20List%20-%201993.pdf#page=38)
  informed the gold edge details and 142-pin, three-row grid.
  The 4167 envelope and key positions are approximate. These illustrations
  are unsuitable for PCB fabrication.
- [i486 collection](https://stelo.xyz/Museum/i486/) shows the 487SX package.

## Soldered processors

The [Alaris Cougar](https://www.os2museum.com/wp/ibm-blue-lightning-worlds-fastest-386/)
has a soldered Blue Lightning with an aluminium heatsink and a Socket 2
upgrade position. The estimated layout shows the active processor. A PGA
adapter retains its socket on a 386DX board. The Cobalt LPX native package
is inferred from its processor list and the BL package, pending a board
photograph. The [IBM SLC3 reference](https://www.ardent-tool.com/9556/)
describes the 132-lead device used in 16-bit mode.
