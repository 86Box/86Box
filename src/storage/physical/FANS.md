# ImmersiveDynamics cooling fans

In **Sound → Cooling fans**, select a model to load its published speed.
Change the RPM to override that speed, or choose **Custom** for a generic
fan. Zero switches a configurable fan off. All three default to off. These controls
require `PHYSICAL_STORAGE` and apply on machine reset. The enclosure is
under **Sound → General → Case acoustics**.

Intel OverDrive CPUs with factory coolers use their own fixed-supply fan
automatically. The configured CPU fan and control mode are saved for the
next CPU with a separate cooler. The built-in fan follows the same motor,
case acoustics, and thermal model as other fans. Live view reads its speed
directly. The fan does not drive a motherboard tachometer input.

The following seven-blade profiles approximate the assemblies. Their
nominal speeds are simulation inputs, not measured Intel specifications.

| Processor | Fan profile | Nominal speed |
| --- | --- | --- |
| [Pentium OverDrive for 486](https://datasheets.chipdb.org/Intel/x86/486/applnots/29043606.PDF#page=83), [5 V and 3.3 V Pentium OverDrive](https://datasheets.chipdb.org/Intel/x86/Pentium/29057901.PDF#page=34), [MMX OverDrive](https://datasheets.chipdb.org/Intel/x86/Pentium%20MMX/29060701.PDF#page=33) | 40 mm 486 clip-on | 5,000 RPM |
| [Pentium II OverDrive](https://datasheets.chipdb.org/Intel/x86/Pentium%20II/SpecUpdate/24333749.pdf#page=14) | 50 mm FANP1003LD | 4,500 RPM |

The Pentium II OverDrive model assumes its external fan power lead is
connected. Fan removal and failure detection are outside this model.

In Expansion mode, **Case & cooling** edits the same settings. **Live view**
opens a read-only snapshot of the installed boards and cards. Double-click
a modeled card or choose **View card** to inspect its components in a
separate window. Settings shows the saved cooler at rest. Select the CPU
to cycle between cooler, processor and bare socket. The guest
pauses briefly while the snapshot is taken. Each speed reading comes from
the simulation. The intake-side illustration turns counterclockwise at
1/100 speed, capped at 12 degrees per frame to avoid apparent reversal.
On a socketed processor the fan follows the installed CPU's center and
rotation offset. Slot cartridges retain their edge view, with a separate
front view of the fan assembly in the sidebar.

The drawings use shared frame and rotor shapes. Blade profiles, hubs,
clips and unspecified dimensions are approximate. Visual references include
the StarTech [FAN370](https://media.startech.com/cms/pdfs/fan370_datasheet.pdf),
[FANP1003LD](https://media.startech.com/cms/pdfs/fanp1003ld_datasheet.pdf),
[FANP2SECC](https://media.startech.com/cms/pdfs/fanp2secc_datasheet.pdf)
and [P-22A](https://www.premiercomputer.de/productpc_info.php?idArticleNumber=752722&p=cpucooler).

An ordinary hard reset preserves fan speed, heat and enclosure state.
Applying a hardware change that requires a reset starts all configured
fans from rest. Settings that apply immediately leave them alone. An
unchanged hard drive keeps spinning through either reset. The Expansion toolbar power button cuts power
immediately on a machine without an active ACPI handler. With a handler,
a short press sends the guest a button event. Hold for four seconds to
force power off. While powered off, the window stays open and the mechanical
mixer continues until the motors stop (up to 30 seconds). Press Power again
to start a fresh boot. If the motors are still turning, the fans and hard
drives accelerate from their remaining speed. Floppy and optical drives
continue coasting until their controllers request motion.

## Fan control

CPU cooling is optional on socketed 386DX-class upgrades, 486 sockets,
Pentium sockets and Slot 1/2. Earlier packages and soldered processors
without these mounts omit the CPU cooler. A stale CPU fan configuration
does not start its motor. PSU and case fans remain available independently.

RPM sets the full-speed operating point. The PSU always runs at that
setting. The case fan uses it until a wired motherboard output takes
control. Choose **CPU fan control** in Sound or set `cpu_fan_control` in
the VM's `[Sound]` section.

| Mode | Value | CPU fan behavior |
| --- | --- | --- |
| Automatic | `auto` | Use the inlet thermistor until the guest programs a connected output. |
| Fan thermistor | `thermistor` | Use the fan's inlet sensor even when the guest writes a speed. |
| Motherboard | `motherboard` | Follow the board output, defaulting to full speed without a signal. |
| Fixed speed | `fixed` | Always use the configured speed. |

A zero duty request to a controlled fan lets the rotor coast to a stop.
Where connected, guest tachometers follow actual shaft speed. Setting
RPM to zero in Sound removes the simulated fan and keeps the original
board reading. See [guest fan controls](../../device/HWM_FANS.md) for
supported chips, header assignments and wiring assumptions.

## Published specifications

Speeds are nominal at the listed voltage or the documented controller
setting. Real installations may run slower. The 1992 seller supplied
assembly dimensions only. Other widths refer to the fan frame. The
listed replacement coolers identify platform compatibility, without
implying that every OEM used those parts.

### CPU coolers

| Model ID | Application | Width (mm) | Supply | RPM | Source |
| --- | --- | ---: | --- | ---: | --- |
| `486-clip-1992` | 486SX/DX clip-on | 40 | 12 V DC | 5000 | [1992 seller listing][486] |
| `386-486-tape-1992` | 386/486 adhesive | 48 | 12 V DC | 5500 | [1992 seller listing][486] |
| `fanp1003ld` | Socket 7/370 | 50 | 12 V DC | 4500 | [StarTech FANP1003LD](https://www.startech.com/en-eu/products/fanp1003ld) |
| `p-22a` | Pentium II Slot 1 SECC or Athlon Slot A | 2 × 50 | 12 V DC | 4500 each | [Premier Computer P-22A](https://www.premiercomputer.de/productpc_info.php?idArticleNumber=752722&p=cpucooler) |
| `fanp2secc` | Pentium II/III Slot 1 SECC2 | 50 | 12 V DC | 3500 | [StarTech FANP2SECC](https://media.startech.com/cms/pdfs/fanp2secc_datasheet.pdf) |
| `fan370` | Socket 7/370 | 58 | 12 V DC | 5500 | [StarTech FAN370](https://media.startech.com/cms/pdfs/fan370_datasheet.pdf) |
| `molex-371660003` | Molex 371660003 | 50 | 12 V DC | ~4800 | [FrostyTech specifications](https://www.frostytech.com/articles/755/index.html) and [seven blades](https://www.frostytech.com/articles/755/2.html) |
| `delta-afb0612eh` | Thermalright SK-6 | 60 | 12 V DC | 6800 | [FrostyTech review](https://www.frostytech.com/articles/727/index.html) and [Delta AFB series](https://static.chipdip.ru/lib/491/DOC055491659.pdf) |
| `vantec-gsn-7015` | Socket 478, YS Tech fan | 70 | 12 V DC | 5400 | [FrostyTech review sample](https://www.frostytech.com/articles/932/index.html) and [eleven blades](https://www.frostytech.com/articles/932/2.html) |

[486]: https://groups.google.com/g/biz.comp.hardware/c/O-UYID6cPyc

### Small DC fans by size

The [September 2000 Sunon brushless fan catalog][sunon] supplies these
individual parts, dimensions, voltages, speeds and motor pole counts.
Use these as component choices for a custom CPU cooler. Their inclusion
does not establish which processors shipped with them. Dimensions are
square frame width × thickness.

| Model ID | Size (mm) | DC supply | RPM | Poles |
| --- | ---: | ---: | ---: | ---: |
| `sunon-kd0502pfb3-8` | 25 × 10 | 5 V | 7000 | 8 |
| `sunon-kde1203pfb3-8` | 30 × 10 | 12 V | 6500 | 8 |
| `sunon-kde1235pfb2-8` | 35 × 10 | 12 V | 6000 | 8 |
| `sunon-kde1204pfb2-8` | 40 × 10 | 12 V | 6100 | 8 |
| `sunon-kde1245pfb2-8` | 45 × 10 | 12 V | 5500 | 8 |
| `sunon-kde1205phb2` | 52 × 15 | 12 V | 5300 | 4 |
| `sunon-kde1255pfb2-8` | 55 × 10 | 12 V | 5000 | 8 |

[sunon]: https://www.suntekpc.com/image/fan-xxx-sunon-catalogue-dc-brushless-fan-kde-series-2000.pdf

### Power supplies

| Model ID | Installation | Width (mm) | Supply | RPM | Source |
| --- | --- | ---: | --- | ---: | --- |
| `rotron-su2c1` | US IBM PC/XT | 80 | 115 V AC, 60 Hz | 1900 | [5150/5160 fan identification](https://www.mattmillman.com/info/converting-an-ibm-5150-model-a-black-115v-power-supply-to-230v/) and [Rotron Sprite SU2C1 rating](https://datasheet.octopart.com/028270/SU2C1-Comair-Rotron-datasheet-75968.pdf) |
| `adda-ad0812mx-a70gl` | Q-Technology QT-02300 | 80 | 12 V DC | 2400 | [ADDA rating](https://datasheet.octopart.com/AD0812MX-A70GL-ADDA-datasheet-12556289.pdf). The [2002 review](https://silentpcreview.com/q-technology-qt-02300-power-supply/) lists 2440 RPM and reports operation below 6 V in the PSU. |
| `nmb-3110gl-b4w-b30` | Zalman ZM400B | 80 | 12 V DC | 2800 | [Silent PC Review](https://silentpcreview.com/zalman-zm400b-psu/) cites the catalog speed for a related current variant. [NMB frame code](https://www.100y.com.tw/pdf_file/16-NMB-3110GL.pdf) |
| `eg365p-ve-min`, `eg365p-ve-max` | Enermax EG365P-VE | 80 + 92 | DC, voltage unspecified | 1500, 3000 | [Tom’s Hardware manual controller endpoints](https://www.tomshardware.com/reviews/select-case%2C468-6.html) |
| `yate-loon-d12sm-12` | Nexus NX3500 | 120 | 12 V DC | 1650 | [Silent PC Review, 2003](https://silentpcreview.com/nexus-nx3500-120mm-psu/) |

### Case fans

| Model ID | Width (mm) | Supply | RPM | Source |
| --- | ---: | --- | ---: | --- |
| `sunon-kde1206ptb2-v` | 60 | 12 V DC | 4000 | [Sunon KDE1206PTB2 V][sunon] |
| `panaflo-fba08a12l1a`, `panaflo-fba08a12h1a` | 80 | 12 V DC | 1900, 2950 | [Panasonic FBA08A](https://datasheet.octopart.com/FBA08A12H1A-Panasonic-datasheet-8779.pdf) |
| `panaflo-fba09a12l` | 92 | 12 V DC | 2100 | [Panasonic FBA09A](https://datasheet.octopart.com/FBA09A24H1A-Panasonic-datasheet-40461.pdf) |
| `panaflo-fba12g12l1a` | 120 | 12 V DC | 1700 | [DigiKey FBA12G12L1A](https://www.digikey.com/es/products/detail/nmb-technologies-corporation/FBA12G12L1A/102236) |

## VM configuration

The model key alone selects its nominal RPM. A saved RPM overrides it.
RPM-only configurations keep the generic fan, as do unknown IDs with a
valid speed. Speeds outside 0–8000 RPM disable the corresponding rotor.
The following example runs the Panaflo at 1600 RPM.

```ini
[Sound]
fan_cpu_model = molex-371660003
fan_psu_model = eg365p-ve-min
fan_case_model = panaflo-fba08a12l1a
fan_case_rpm = 1600
```

## Model and assumptions

Frame width approximates swept diameter. Apart from the documented
Molex and Vantec counts, presets use a seven-blade estimate. Custom CPU,
PSU and case fans use 50, 80 and 92 mm with 7, 7 and 9 blades respectively.
Motor inertia, acoustic levels, mounting and turbulence parameters are
estimates. Startup time scales with frame width relative to the generic
fan in each location. Voltage identifies the rated operating point.
The model uses average drive over each PWM cycle. It omits switching
waveforms, rail sag and the detailed electrical response of each motor.

### Heat transfer

At 10 Hz of guest time the model solves for package, heatsink and enclosure
temperatures using a three-node backward Euler step. The room is held at
24 °C. Heat capacities are in J/K, conductances in W/K. Frame size and
assembly type select estimated sink mass, contact resistance and convection.
A missing CPU fan leaves an implicit passive cooling path. Disabling all
fans still skips the simulation. No throttling or damage is simulated.

The reference points in [thermal.h](../thermal.h) are representative family
estimates. Anchors include the [100 MHz Pentium active power limit](https://datasheets.chipdb.org/Intel/x86/Pentium/24199708.PDF#page=31)
and [450 MHz Pentium II design power](https://datasheets.chipdb.org/Intel/x86/Pentium%20II/24365702.pdf#page=46).
These are different specifications, not measurements of a common workload.
The active increment over idle scales with configured frequency and the
square of the core voltage ratio. Idle scales linearly with voltage. With
no voltage data the reference voltage applies. The standalone
`ps_fans_control` retains a 4–28 W reference CPU and 12 W board load so
comparisons between coolers have a fixed power source.

HLT and ACPI sleep cycles reduce load. Once per guest execution block the
adapter samples the instruction address. If over 75% of adjacent samples
stay within 32 bytes, estimated switching drops by up to 25%. A tight
compute loop can resemble polling and older cores may lack HLT accounting.
Chipset and graphics heat are estimates by installed hardware, including
an optional second Voodoo. HDD heat uses motor state, drive class, nominal
speed and recent access. No graphics workload counters are inferred.
Set `86BOX_STORAGE_TRACE=1` to see these inputs in watts.

Each rotor has a free-air flow Q0 (CFM) and shutoff pressure P0 (Pa).
The [installed operating point](https://www.ebmpapst.com/us/en/support/faq.html)
intersects an approximate fan curve P0 × (1 − (Q/Q0)²) with a quadratic
flow restriction K × Q². The pressure and system loss both scale with
speed squared. The intersection therefore needs solving only at creation,
then delivered flow scales with actual RPM. CPU rotors feed separate
sections of fins. Paired PSU rotors share a duct with a reduced combined
flow. The case presets have different restriction, bypass, passive heat
loss and capacity. Room reflections do not affect those parameters.

The [FANP1003LD](https://www.startech.com/en-ca/products/fanp1003ld) supplies
the 8.84 CFM reference and the [Panasonic FBA08A ratings](https://datasheet.octopart.com/FBA08A12H1A-Panasonic-datasheet-8779.pdf)
supply the L and H fan endpoints. Missing pressure and airflow data, sink
properties, coupling and case resistance are engineering estimates. Use
the results for relative comparisons, not hardware temperature limits.

The cooler's thermistor samples inlet air with a two-second lag and
10% recirculated exhaust. The speed ramp from 30 to 39 °C uses
[Intel's boxed Pentium D example, §7.3.2, Table 7-2](https://www.intel.com/Assets/PDF/datasheet/307506.pdf#page=95).
The 45% minimum speed and inlet mixing are estimates shared by the presets.

DC torque falls with back EMF. The commutation tone follows shaft
speed at the estimated rate of one switching event per motor pole.
Sunon specifies eight poles on the listed -8 models and four on the
other two models. Four is the fallback for undocumented DC motors.
The Sprite's [two-pole shaded-pole induction motor](https://docs.rs-online.com/6fb9/0900766b8001c37a.pdf)
uses a linear approximation to torque versus slip at its rated speed
and a 120 Hz magnetic force component at twice line frequency.

All rotors accelerate against quadratic air drag. The two P-22A rotors
and the two Enermax rotors each share their assembly's speed control
but have independent phases, drag fluctuations and noise. Blade passage
follows shaft phase at `blades × RPM / 60` Hz. Tip speed sets the pressure
scale. Filtered turbulence and rotor imbalance add broadband noise
and mounting forces.

The existing mechanical audio worker advances motor speed every 32
samples and synthesizes pressure at the mixer rate. The render loop
allocates no memory. Fans share one enclosure response and, on room
presets, one set of room reflections. Coupled presets mix fan forces
with the drives and PC speaker before the shared desk calculation.
Disabling every fan skips both initialization and rendering.

## Standalone check

Run from the repository root with the usual storage build dependencies.

```sh
cmake -S src/storage/physical -B build-fans -DCMAKE_BUILD_TYPE=Release
cmake --build build-fans --target ps_fans_test
ctest --test-dir build-fans -R cooling_fans -V
```

The test checks startup, rotor, motor and blade frequencies, dual fans, mixing across
unequal block sizes, every case preset, thermal recovery, fan stop and restart,
fixed PSU speed, sample continuity across hard reset, coast-down after a power
cut and acceleration when power returns mid-coast. It reports the time to
render 60 seconds of three fans on the dry desktop at 48 kHz. The
timing excludes the rest of the emulator.

On Windows, deploy `immersivedynamics.dll` next to the executable from
the same build. The non-Windows library name remains `86box_storage`.
