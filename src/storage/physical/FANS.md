# ImmersiveDynamics cooling fans

In **Sound → Cooling fans**, enter the target speed of each fan in RPM.
Zero turns a fan off. All three default to off. The controls are available
with `PHYSICAL_STORAGE` enabled and apply on the next machine reset.
Select the enclosure in **Sound → General → Case acoustics**.

Example VM configuration for three fans

```ini
[Sound]
fan_cpu_rpm = 4500
fan_psu_rpm = 2400
fan_case_rpm = 1600
```

Speeds outside 0–8000 RPM disable the corresponding rotor. The model
simulates sound and chassis vibration. Speeds are independent of guest
sensors, firmware and host CPU load.

## Model

The CPU, power supply and chassis use representative 50, 80 and 92 mm
rotors with 7, 7 and 9 blades respectively. These are estimates. Each
shaft accelerates from rest under motor torque, back EMF and quadratic
air drag. Small drag changes produce independent speed drift. Blade
passage follows shaft phase at `blades × RPM / 60` Hz. Tip speed sets
the pressure scale. Filtered turbulence, motor ripple and rotor
imbalance add broadband noise, harmonics and mounting forces.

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

The test checks startup, rotor and blade frequencies, mixing across
unequal block sizes, and every case preset. It reports the time to
render 60 seconds of three fans on the dry desktop at 48 kHz. The
timing excludes the rest of the emulator.

On Windows, deploy `immersivedynamics.dll` next to the executable from
the same build. The non-Windows library name remains `86box_storage`.
