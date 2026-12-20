# PSFlux continuous tracks

In ordinary sector mode, 86Box opens IDE and MFM disk images without creating a `.psflux` file by default. To save magnetic state for a drive, enable **Hard disks → Properties → Create PSFlux sidecar** (`hdd_01_create_psflux = 1` for the first drive). Read-only images never create a new sidecar.

Existing sidecars stay attached when creation is unchecked. Keep them with their disk images. Explicit MFM continuous-track modes still require a persistent medium for writes, as described in [Continuous tracks](CONTINUOUS_TRACKS.md).

The viewer also opens binary 86H files. See [86H.md](86H.md) for single-file native writes, migration from legacy deltas, conversion and direct attachment instructions. Use **Save 86H** to pack or compact a recording. **Export PSFlux** writes a v3 sidecar with all committed changes.

## Viewer and conversion

Open **ps_viewer.exe**, then drop a .psflux file on the window. It opens version 2 and 3 continuous-track databases read-only. Sector-only files have no angular track map. Use Refresh after a guest write. For a live database, open its original path so SQLite can read the committed write-ahead log. A copied main database without its pending WAL may be stale.

### Disc surface

Choose a head to scan one recorded surface in the background. Cylinder 0 runs around the outer edge. Angles start at the top and increase clockwise. Click the disc to select a cylinder and angle in the waveform. The gold marker follows the selected transition. Hover for the local track, angle, count and write passes. Where several tracks share a pixel, clicks on an absent track can snap to a nearby stored track. Zoom in to separate them.

Scroll over the disc to zoom around the pointer and drag to pan. Double-click a location or use **Domains** (Ctrl+D) to see the signed remanence directly on the tracks. Blue is negative and mint is positive. Right-click or press **F** to fit the disc. **Surface** (Ctrl+M) toggles the disc and neighboring tracks. The splitter adjusts their width.

At overview scale, choose transition density, average absolute remanence, mean transition width or tile write count. Each track uses up to 2,048 equal-angle bins, limited to 4,194,304 bins per head. The legend scales to the recorded values and clips outliers for contrast. The geometry uses nominal engine track centers for matching profiles. Unknown geometries use relative radius and boundaries per degree. Hatched areas are missing, dark purple indicates empty bins and pink signals a tile read error. The map shows stored domains, without synthesizing absent data or simulating a live head. Stop guest writes before scanning if you need a single consistent instant across tracks.

### Waveform

The neighboring rows share the waveform's time axis. Click one to inspect that track at the same angle. The rows show density at wide zoom and signed remanence up close. The histogram above the waveform shows boundary counts in 64 angular tiles. Its gold outline marks the zoom window. Drag the histogram to navigate, scroll to zoom, drag the plot to pan, or double-click to inspect a small interval. Click a boundary and use Left and Right for adjacent events. Home fits the full revolution. End zooms to the selection. Export CSV saves the selected track in exact integer units.

Green is the stored signed remanence. Blue is the interval since the preceding boundary. Timing depends on the display RPM, which defaults to 3,600. This control only changes the time scale. Width is in 2⁻³² turns and Born is the retention clock in 1/65536 year. Hatched regions have no stored tiles. The viewer does not import unrecorded regions from the disk image, or apply coating scars, aging or moving-head response.

**Compact copy** writes a new v3 sidecar and verifies each decoded domain against the input. It never replaces an existing file. The same converter works from a command prompt.

~~~sh
ps_compact disk.img.psflux compact.img.psflux
ps_compact --v2 compact.img.psflux restored.img.psflux
~~~

Stop the VM before making a pair for guest use. Copy disk.img to compact.img, run the first command and attach compact.img on the same MFM geometry. Keep the source image, its sidecar and any remaining -wal and -shm files together as a backup. A snapshot of a running VM is useful for inspection but can become stale as soon as the guest writes again. A sidecar contains no independent backup of the entire compatibility image.

New continuous-track databases use version 3. Existing version 2 databases continue to read and write version 2 until converted. Older engines cannot read version 3. Use the second command with a matching copy of the image to go back. Repacking through a new database also reclaims old free space. Conversion requires room for a second file.

## Building

From the standalone source directory with a C11 compiler, CMake, SQLite and libzstd development files and Ninja, run the following. Omit -DPS_VIEWER=ON to build the library and command-line converters without Qt. The optional native GUI needs a C++17 compiler and Qt 6 Widgets. Keep ps_compact and ps_86h next to ps_viewer.

~~~sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DPS_VIEWER=ON
cmake --build build
ctest --test-dir build --output-on-failure
~~~

## Encoding

The database keeps the existing band number, angular tile, write count, checksum and data columns. Version is stored in ring_meta. Version 3 uses rowid leaf storage to keep typical packed tiles inline. Each tile has its own FNV-1a checksum over its encoded bytes. The encoding is independent of the adjacent tiles. No RNG state, physical simulation rerun or uncompressed shadow is needed.

- A v2 record contains absolute Q48 position, signed Q15 remanence, 16-bit width and 32-bit birth epoch in 14 little-endian bytes. V3 starts each tile with tag 0 for literal records or 1 for a packed stream. Small, irregular and incompressible tiles can fall back to literal records. An explicitly empty tile remains distinct from an absent tile.
- Packed streams start with the domain count, timing predictor, dictionary sizes, polarity mode, first sign, age base and bit width, then the first absolute angular position. Fields are stored least-significant bit first. See ps_tile.c for the bit layout.
- For a 3,600 RPM reference, one Q16 clock tick spans 3 × 2³² / 500000 angular units for MFM or 2 × 2³² / 500000 for RLL. The encoder chooses a predictor by testing real intervals. It stores a local timing bin, a 12-bit residual and the exact floor/ceiling choice. A delta outside the grid is stored literally. Generic tracks can use integer deltas without a grid.
- A per-tile width dictionary supplies a minimum magnitude, parity shift and residual width for each entry. Alternating polarity needs only the initial sign. Other sequences retain every sign. Birth epochs use deltas from a common minimum and cost zero bits per boundary if all are equal.
- The converter checks input checksums, bounds, order, output decode and all four domain fields, then runs SQLite quick_check on the committed destination. Track wear counts, recording history, scars, origin, redo token and medium metadata travel with the copy. A previous-version engine must never be given a v3 sidecar.
