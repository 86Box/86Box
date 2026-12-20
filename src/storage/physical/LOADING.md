# Loading and unloading media

With ImmersiveDynamics enabled, a live image change animates the mechanism on
the emulated clock. No recorded audio is used. Images present at startup
are already seated. A physical host floppy uses its own transport.

For cooling sounds and the shared enclosure, see [Cooling fans](FANS.md).

## Optional optical profiles

Set `86BOX_STORAGE_CD0=quicktray` or `86BOX_STORAGE_CD0=slim` in the
environment before starting 86Box. Substitute the zero-based drive
number as needed. The host chooses the CD or DVD variant on media
changes. With no override, both continue to use the standard loader.
The standalone API and demo take the medium-specific names, for example

```sh
ps_86o_demo --profile cd-slim image.86o startup.wav startup.csv 16 37
ps_86o_demo --realtime --profile dvd-quicktray movie.86o load.wav load.csv 16
```

* `cd-quicktray` and `dvd-quicktray` use a phone recording of an
  unidentified mechanism. The two runs take about 1.11 seconds each.
  The short rack has a larger effective pinion radius. Its tooth forces
  excite the 1.75 and 2.02 kHz bending modes. Guide overlap, contact
  speed and a softer hub support shape the final lock.
* `cd-slim` and `dvd-slim` change the spindle and radiation paths.
  They keep the standard tray because the startup clip provides no
  reliable tray geometry. The clip has strong bands near 1.6 and
  3.2 kHz under power, then rising orders and broader energy around
  4.4 and 5.4 kHz. A split-pulse current regulator drives the RL winding
  at low speed. Rising back EMF transfers control to the normal bridge.
  The force comes from squared gap flux, torque and support reactions.
  The bearing fit uses a separate order reference from the lead-in RPM.
  Acceleration increases tangential loading as the motor develops torque.

The [optical spindle startup patent](https://patents.justia.com/patent/20020003412)
and [sensorless drive sequence](https://software-dl.ti.com/mcu-sdk/esd/AM13E2X-SDK/26_01_00_03/exports/docs/docs/am13e230x/user_guide/chapters/solutions/am13e230x/motor_control/control_start_sequence.html)
describe general control principles. The switching method, thresholds,
load paths, and mechanical parameters are estimates. Neither recording
identifies an exact mechanism or supplies RPM telemetry. The DVD variants
are extrapolations. No captured audio is needed at runtime.

## Mechanical sequence

* On a 3.5-inch drive, the shell moves against the shutter opener and
  return spring. A trigger lets the holder drop and engage the spindle.
  The button first takes up slack, then raises the holder. The eject
  arm drives the shell partway out, where it rests while the hand
  moves from button to edge. Pulling the shell clear releases the flap.
* On a 5.25-inch drive, the jacket runs in the guides. Closing the lever
  centers the collet before the pressure arm loads. Ejection reverses
  the lever and withdraws the jacket.
* On a CD or DVD drive, the spindle brakes before unclamping. A brushed
  DC motor drives the rack and lifting cam through a belt and gears.
  Motor current, belt stretch, contact slip, guide reaction and stops
  excite resonances in the drive and case. Closing an empty tray omits
  the disc mass. A loaded tray starts spindle acquisition after seating.

The slot stop, spring latch and hub retainer have separate short-lived
bending responses. For each local contact the incident impulse J gives
an initial separation speed e |J| / m, where e is restitution. The
preload drives the local part back toward the stop. Another hit requires
the gap to close, and only the net primary impulse reaches the mount.
In an optical loader the tray reaches its stop first. Only the slider
and reflected deck inertia continue through the cam stroke. At the end
of the stroke the magnetic puck leaves its retaining shoulder, crosses
the remaining clearance and seats on the hub. Its closing speed starts
at the vertical cam velocity. Each step integrates the gap under the
mean magnetic force. The final partial step uses v² = v₀² + 2 F gap / m.
The final switch sees the slider mass alone. The transfer from rack
to cam is described in [US20050114872A1](https://patents.google.com/patent/US20050114872A1/en).

On closing, the transfer pin takes up slider clearance after the tray
stops. The switch leaf then snaps over near the top of the lift cam.
Those contacts use rack position and actual slider velocity or spring
work. The seated clamp has lower restitution and stronger damping than
the free retainer. The pin and clamp load a flexible bridge. Spring
release, magnetic reaction and seating momentum drive its velocity,
with the disc contributing to the effective mass. The switch leaf
responds independently. The [BenQ tray noise analysis](https://patents.google.com/patent/US7055156B2/en)
describes the magnetic collision on an empty close. Loaded response
was estimated separately from the Gateway recording. See the
[elastic clamping faces](https://patents.google.com/patent/US7225449B2/en)
and [rubber-supported deck](https://patents.google.com/patent/JP4097956B2/en)
for examples of compliance in the load path. Slot clearance, loss,
mode participation and switch work are estimates.

Ejecting a floppy drops access immediately. The change sensor and the
next insertion follow the predicted stroke times. Optical eject, empty
close and reload also respond to guest commands. A direct replacement
includes both strokes. Muting the mechanical source leaves timing active.

## Spindle enable and lead-in

The tray end switch and spindle enable are separate. The pickup returns
inward while the lens retracts. Representative service sequences show a
[350 ms wait for the DP-880SG](https://audiocircuit.dk/downloads/kenwood/Kenwood-DP880SG-cd-sm.pdf#page=11)
and [about 400 ms for the DVD-S1500](https://manualzz.com/doc/44205356/sanyo-fisher-dvd-s1500-service-manual).
These player examples supply the generic CD and DVD waits. The model
also checks deck settling and requires 25 ms of good stationary focus,
following the [focus-before-spin approach](https://patents.google.com/patent/US5963705A/en).
The bridge then limits acceleration current using the estimated torque
needed to reach base speed in 0.95 s, with a 115 ms current-limit rise
constant. Those controller parameters are estimates. Winding current,
mechanical drag and servo capture determine the actual elapsed time.

This controller reads the lead-in at 1×. [Other designs use 2×](https://patents.google.com/patent/JP2000339824A/en).
It waits for two complete copies and at least three stable revolutions.
CD timing uses three [Q-channel blocks per TOC item](https://decode-orc.github.io/analogue-video-specifications/efm/IEC-60908-1999/IEC-60908-1999/),
75 blocks per second and three summary items in addition to the track
points. For N tracks the model thus needs 6(N+3)/75 seconds of stable
reading. During live changes 86Box passes the image's track count.
The standalone default is one track, configurable via `ps_optical_toc`.
DVD uses two copies of a [16-sector control block](https://ecma-international.org/wp-content/uploads/ECMA-267_2nd_edition_december_1999.pdf#page=45).
This times successful channel reception. The image backend supplies the
directory contents. Only after qualification can a pending read move
the sled out of the lead-in and request a higher transfer speed.

## Optical carriage

The [two-actuator model](https://skoge.folk.ntnu.no/prost/proceedings/ifac2002/data/content/01140/1140.pdf#page=2)
separates the long-stroke sled from the suspended objective. A small
displacement uses lens tracking alone. The DC motor starts a coarse
move for larger excursions. The [sled friction problem](https://patents.google.com/patent/US20050243678A1/en)
motivates a low-speed friction term. A generic transmission represents
0.8 mm of sled travel per motor turn. In SI units the model uses

```text
L di/dt = V − R i − K v_motor
m_motor dv_motor/dt = K i − F_mesh − F_loss
m_sled dv_sled/dt = F_mesh − F_guide − m_lens a_lens
```

Motor parameters are reflected through the gearing onto the linear
axis. Mesh force is zero inside a backlash interval. Outside it the
engaged flank transmits compressive spring and damping forces. Guide
drag includes static friction, viscous loss and travel-dependent load.
The motor advances the acoustic gear phase even while the nut is
crossing the clearance. The model uses a 6 g reflected rotor, 21 g
carriage and 0.19 g objective, all estimates. Readiness still requires
focus, tracking and recovered-clock lock at the requested speed.

The screw takes up free play under limited torque. The dashpot force
builds with compression so it cannot strike the nut at zero engagement.
The motor's once-per-turn vibration follows shaft imbalance and speed
squared. Tooth loading excites the mesh orders separately.

At a seek, the radial loop blends from the current lens position and
velocity into centering, then back onto the moving track. A quintic
blend leaves both endpoints smooth. Its estimated duration depends
on displacement (2.5–8 ms). The read gate still waits for measured
position, relative speed and clock recovery. See
[lens vibration during coarse travel](https://patents.google.com/patent/US5673240A/en)
and [tracking leakage in the focus signal](https://patents.google.com/patent/US5199011A/en).
The detector subtracts the coherent part of that leakage. The local
pickup responds to lens motion relative to the sled, while the sled
equation retains the full inertial reaction. These are reduced-order
approximations shared by both fidelity modes.

The standalone API uses `ps_load_command`, `ps_get_load` and
`ps_load_remaining_us`. The latter runs the same motion solver on a
private copy. A negative result indicates a jam or timeout. Run the
`media_loading` CTest to compare predictions against playback, including
a spinning eject, swap, empty tray and a snapshot taken in motion.

Mechanism references include [a belt and rack optical tray](https://patents.google.com/patent/US20050114872A1/en),
[a floppy eject mechanism](https://patents.google.com/patent/US5956205A/en),
[a shutter opener](https://patents.google.com/patent/JPH0319166A/en)
and [a lever-operated clamp](https://patents.google.com/patent/US4839757A/en).
Masses, friction, hand force, pulley ratios and acoustic gains are engineering
estimates for each mechanism family. Individual drive measurements can differ.

## What the case does

Charpentier isolated a PC hard disk from its mounting with foam and measured
a 3.5 dB reduction in integrated sound power from 100 to 3500 Hz, with larger
changes at individual tones. See [chapter 3, figure 3.21](https://vtechworks.lib.vt.edu/bitstream/handle/10919/35711/Thesis_Final.pdf?isAllowed=y&sequence=1#page=117).
That experiment supports separate mount and air paths. Its level changes
apply to that particular computer and hard disk.

For a simply supported steel span of dimensions a by b, thickness h,
Young's modulus E, Poisson ratio ν and density ρ, the plate equation is
ρh w'' + D ∇⁴w = F(t) δ(x−x₀) δ(y−y₀), with time derivatives on w.
Substituting the [sine modes of the plate](https://www.engineeringmechanics.cz/pdf/14_1_023.pdf#page=2)
gives the following relations.

```text
D = E h³ / [12 (1 − ν²)]
φmn = sin(mπx/a) sin(nπy/b)
ωmn = π² sqrt(D / (ρh)) [(m/a)² + (n/b)²]
Mmn = ρh ∫ φmn² dA = ρhab / 4
q'' + 2α q' + ωmn² q = F(t) φmn(x₀,y₀) / Mmn
```

In the broadside far field, the [first Rayleigh integral, section 3](https://www.mdpi.com/2624-599X/3/4/41)
gives p proportional to Σ q'' ∫ φmn dA at a common retarded time.
Integrating each sine gives 4ab/(mnπ²) for odd m and n and zero otherwise.
The reduced model keeps six modes. The tower's 248 × 289 × 1 mm effective
span gives 67.7, 297.6, 379.8, 609.6, 757.2 and 1004 Hz before damping
with E = 200 GPa, ρ = 7850 kg/m³ and ν = 0.30. The pressure path uses the
change in summed modal velocity. The desk coupling uses velocity itself.
The PB carrier transfer is fitted to the earlier floppy seek recording.
The unsupported spans, joint compliance, modal losses and gain converting
the normalized mount bus to output are estimates. This approximation omits
folded edges, screw-by-screw stiffness and off-axis radiation.

The room variants budget reflected energy using the [critical distance
approximation](https://wetlands.msuextension.org/rmaher/eele217_sp12/reverberation_time.pdf),
rc ≈ 0.057 sqrt(Q V / T60), with Q = 4 for a forward source near a surface.
The diffuse budget is (r/rc)² minus the early image energy. Each feedback
delay line contributes approximately 1/(1−g²) times its first-return energy
for an incoherent tail with return gain g. The mixer scales the late field
by the inverse square root of the mean of those factors. This estimate
ignores phase correlation between paths and uses the low-frequency gain.

## Listening references

The comparisons used [copyc4t's mid-tower floppy](https://freesound.org/people/copyc4t/sounds/173449/),
the [3.5-inch loader](https://freesound.org/people/micropolis/sounds/637057/)
and [Micropolis 1053 I latch](https://freesound.org/people/micropolis/sounds/636260/),
and [Nanakisan's Gateway DVD-ROM](https://freesound.org/people/Nanakisan/sounds/65404/).
The 5.25-inch reference covers insertion and closure. Opening and withdrawal
use the reverse mechanism and estimated hand travel. The CD and DVD
profiles share the belt-and-cam design. The sound of the motor follows
shaft speed, mesh, current and load. A recording alone cannot determine
the exact gear count, clamp mass or cabinet geometry.

The optical tray also uses [a CD-ROM loading sequence](https://freesound.org/people/malexmedia/sounds/31804/)
and [a CD player opening and closing](https://freesound.org/people/Ryding/sounds/109308/)
as listening references. No recording plays at runtime. In the older
Gateway recording, the strongest line over the full cycle is near
251 Hz. During travel it shares energy with a changing gear note around
1.1 kHz. A strong third mesh order previously dominated both strokes.

The [tray guide design](https://patents.google.com/patent/US20030117928A1/en)
motivates separated contact points. The two followers see the same
surface offset by an estimated 36 mm. Their summed loads bend the
carrier and their difference rocks it. Overhang raises guide drag.
The switch, slot, stops and retainer respond at their own travel
thresholds in each direction. These contacts are estimates, as the
recordings cannot identify the source of each individual click.

Run the standalone `ps_loading_test` with four output paths to render
3.5-inch, 5.25-inch, CD and DVD in that order, as 48 kHz mono float32.
Without paths it also checks the reflected energy against the dry tower
on the same motion in real-time mode.
