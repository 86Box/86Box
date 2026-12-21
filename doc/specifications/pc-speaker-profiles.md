# PC speaker profiles

Select **PC speaker** in Sound or Expansion → Case & cooling. The selection
is stored as `speaker_profile` in the VM's `[Sound]` section. Missing and
unknown settings keep the original response. The PC-98 buzzer, Tandy
speaker input and sound card mixer inputs retain their own signal paths.

| Setting | Driver | Mount |
| --- | --- | --- |
| `front-cone` | 50 mm moving coil, 500 Hz resonance | Front grille |
| `bottom-cone` | Same driver | Floor gap with stronger desk coupling |
| `front-piezo` | 22 mm externally driven sounder, 2 kHz | Front opening |
| `board-piezo` | 12.6 mm externally driven sounder, 4 kHz | Inside the enclosure |

The PIT supplies the waveform, including pulse width modulation. The
sounders have no independent tone generator. The driver models use the
[Visaton K 50](https://www.visaton.de/en/products/drivers/fullrange-systems/k-50-8-ohm)
and the [Murata PKM22EPPH2001 and PKM13EPYH4000](https://www.murata.com/-/media/webrenewal/support/library/catalog/products/k70e.ashx?cvid=20210203042214000000&la=en-sg#page=101)
as references. The mounting losses, damping, cavity response and desk
loads are estimates. Output levels are relative.

The driver pressure follows diaphragm acceleration. The transfer function
is `s² / (s² + ωs/Q + ω²)`, with `ω = 2πf`. An upper pole pair models the
cone bandwidth or piezo cavity. A single pole models the mounting
aperture. These reuse the existing audio filters, with coefficients
computed when the profile or sample rate changes. Coupled cases also
project sound into the room and enclosure and send a reaction force to
the desk. Other modes apply only the speaker response.

The standalone `speaker_profiles` test exercises the PIT input, resonance
ordering, muting, silence, routing and sample rate changes. The physical
storage suite checks the relative mounting loads in `storage_dynamics`.
