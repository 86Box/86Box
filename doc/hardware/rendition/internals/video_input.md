# Vérité V2200 video input

In the Qt build, select the Rendition Vérité V2200 or the Hercules Thriller
3D with **Memory size** set to **8 MB**. Set **Video input source** to **Video, GIF, or still image**
or **Network stream**. Provide the file or stream URL. The **FFmpeg executable**
field can point to an installed binary. Leave it blank to use `ffmpeg` on
the emulator's PATH. The setting defaults to **Disabled**.

The source supplies 640×480 NTSC at 59.94 fields/s or 640×576 PAL at
50 fields/s, with studio-range BT.601 UYVY. FFmpeg resizes with letterboxing,
converts to the capture format, and resamples the source's frame rate.
The card takes alternating rows from the same decoded image as its even and
odd fields. Local videos and animated GIFs loop automatically, and a still
image stays on screen. Changes to the source, file, URL, FFmpeg path or field
rate take effect when the Settings dialog is accepted, without a guest reset.
Network capture uses the newest available frame, stops
delivering fields when the source is stale, and retries if FFmpeg exits.

Network mode accepts HTTP(S), UDP, TCP, RTSP, RTMP(S), and SRT URLs supported
by the installed FFmpeg build. For example, select
`udp://127.0.0.1:12345` and send a stream from the same machine:

```sh
ffmpeg -re -stream_loop -1 -i clip.mp4 -an -c:v mpeg2video -f mpegts udp://127.0.0.1:12345
```

The guest must enable VIn and configure its field buffers. Capture writes
to VRAM and signals the guest driver. The guest controls the use of the
captured image, including any YUV-to-RGB conversion or overlay.

## VPX 3225D video pixel decoder

Select **Enable VPX 3225D video pixel decoder** in the same device
configuration on the generic V2200 for guests whose capture driver uses
this chip. The Hercules Thriller 3D 8 MB Video has the VPX connected by
default. Choose the same
field rate in 86Box and the guest's capture settings. A local file starts
advancing when the guest enables capture.

The VPX sits at address `0x43` on the V2200 CRTCCtl GPIO bus alongside
monitor DDC. It exposes the Micronas part ID, direct and fast-processor
registers, source lock, standard selection status and output enable
(RDV-EVID-217). Scan mode keeps field sync running with the picture disabled.
The per-window controls latch at a frame boundary. The decoder applies
cropping, vertical line dropping, horizontal resampling, temporal decimation,
brightness, contrast and chroma ordering before passing active samples to VIn.
Embedded-sync formats reserve their control codes in the picture payload
(RDV-EVID-218).

The input is already decoded YCbCr. Horizontal scaling uses two-tap
interpolation and luma noise shaping uses a deterministic accumulator.
VBI windows reserve scanline positions. Analog demodulation, actual VBI
payloads and slicing, the original FIR coefficients, and pin-level bus timing
remain outside this model.

## Guest registers

The board accepts decoded digital fields through
`rdv_board_video_input_field` at an emulation scheduling boundary
(V2200 Technical Specification Rev. B §8, RDV-EVID-216).

| PCI I/O | RISC MMIO | Register |
| --- | --- | --- |
| `0xd0` | `0xffe00680` | `VInEvenBase`, field height and stride |
| `0xd4` | `0xffe006a0` | `VInOddBase`, byte order, signal polarity, field selection and capture mode |
| `0xd8` | `0xffe006c0` | `WriteIntr0Adr` for CPU- or RISC-driven VRAM writes |
| `0xdc` | `0xffe006e0` | `WriteIntr1Adr` for CPU- or RISC-driven VRAM writes |

The capture path writes complete four-byte groups, honors the byte permutation
and per-field limits, and uses twice the programmed stride for VBI rows.
It updates VRAM cache coherence and latches even or odd field completion in
the host and RISC interrupt registers. `VInNoOdd` suppresses odd-field
storage while field events can still be observed, following the distinction
between storage and interrupt enable in the specification.

The host decoder supplies active picture data. VBI payloads, HSync/VSync
pin timing and polarity, partial final words, and store-queue contention
remain outside the host source model.
