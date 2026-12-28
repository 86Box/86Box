/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Matrox MGA graphics card emulation shared definitions.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *
 *          Copyright 2008-2020 Sarah Walker.
 */
#ifndef VID_MGA_H
#define VID_MGA_H

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/agpgart.h>
#include <86box/video.h>
#include <86box/vid_svga.h>

#define ROM_MILLENNIUM          "roms/video/matrox/matrox2064wr2.BIN"
#define ROM_MILLENNIUM_II       "roms/video/matrox/matrox2164wpc.BIN"
#define ROM_MILLENNIUM_II_AGP   "roms/video/matrox/865-4.bin"
#define ROM_MYSTIQUE            "roms/video/matrox/MYSTIQUE.VBI"
#define ROM_MYSTIQUE_220        "roms/video/matrox/Myst220_66-99mhz.vbi"
#define ROM_G100                "roms/video/matrox/productiva8mbsdr.BIN"
#define ROM_MILLENNIUM_G200_PCI "roms/video/matrox/899-23.bin"
#define ROM_MILLENNIUM_G200_AGP "roms/video/matrox/900-23.bin"

#define FIFO_SIZE        65536
#define FIFO_MASK        (FIFO_SIZE - 1)
#define FIFO_ENTRY_SIZE  (UINT32_C(1) << 31)
#define FIFO_THRESHOLD   0xe000

#define WAKE_DELAY       (100 * TIMER_USEC) /* 100us */

#define FIFO_ENTRIES     (mystique->fifo_write_idx - mystique->fifo_read_idx)
#define FIFO_FULL        ((mystique->fifo_write_idx - mystique->fifo_read_idx) >= (FIFO_SIZE - 1))
#define FIFO_EMPTY       mystique_fifo_empty(mystique)

#define FIFO_TYPE        0xff000000
#define FIFO_ADDR        0x00ffffff

#define DMA_POLL_TIME_US 100 /* 100us */
#define DMA_MAX_WORDS    (20 * 14) /* 280 quad words per 100us poll */

/* These registers are also mirrored into 0x1dxx, with the mirrored versions starting
   the blitter. */
#define REG_DWGCTL       0x1c00
#define REG_MACCESS      0x1c04
#define REG_MCTLWTST     0x1c08
#define REG_ZORG         0x1c0c
#define REG_PAT0         0x1c10
#define REG_PAT1         0x1c14
#define REG_PLNWT        0x1c1c
#define REG_BCOL         0x1c20
#define REG_FCOL         0x1c24
#define REG_SRC0         0x1c30
#define REG_SRC1         0x1c34
#define REG_SRC2         0x1c38
#define REG_SRC3         0x1c3c
#define REG_XYSTRT       0x1c40
#define REG_XYEND        0x1c44
#define REG_SHIFT        0x1c50
#define REG_DMAPAD       0x1c54
#define REG_SGN          0x1c58
#define REG_LEN          0x1c5c
#define REG_AR0          0x1c60
#define REG_AR1          0x1c64
#define REG_AR2          0x1c68
#define REG_AR3          0x1c6c
#define REG_AR4          0x1c70
#define REG_AR5          0x1c74
#define REG_AR6          0x1c78
#define REG_CXBNDRY      0x1c80
#define REG_FXBNDRY      0x1c84
#define REG_YDSTLEN      0x1c88
#define REG_PITCH        0x1c8c
#define REG_YDST         0x1c90
#define REG_YDSTORG      0x1c94
#define REG_YTOP         0x1c98
#define REG_YBOT         0x1c9c
#define REG_CXLEFT       0x1ca0
#define REG_CXRIGHT      0x1ca4
#define REG_FXLEFT       0x1ca8
#define REG_FXRIGHT      0x1cac
#define REG_XDST         0x1cb0
#define REG_DR0          0x1cc0
#define REG_FOGSTART     0x1cc4
#define REG_DR2          0x1cc8
#define REG_DR3          0x1ccc
#define REG_DR4          0x1cd0
#define REG_FOGXINC      0x1cd4
#define REG_DR6          0x1cd8
#define REG_DR7          0x1cdc
#define REG_DR8          0x1ce0
#define REG_FOGYINC      0x1ce4
#define REG_DR10         0x1ce8
#define REG_DR11         0x1cec
#define REG_DR12         0x1cf0
#define REG_FOGCOL       0x1cf4
#define REG_DR14         0x1cf8
#define REG_DR15         0x1cfc

/* G200 WARP FIFO-queued registers in 0x1dxx */
#define REG_WIADDR       0x1dc0
#define REG_WFLAG        0x1dc4
#define REG_WGETMSB      0x1dc8
#define REG_WVRTXSZ      0x1dcc

/* Host / status / DMA / WARP control registers */
#define REG_FIFOSTATUS   0x1e10
#define REG_STATUS       0x1e14
#define REG_ICLEAR       0x1e18
#define REG_IEN          0x1e1c
#define REG_VCOUNT       0x1e20
#define REG_DMAMAP       0x1e30
#define REG_RST          0x1e40
#define REG_MEMRDBK      0x1e44
#define REG_AGP_PLL      0x1e4c
#define REG_PRIMPTR      0x1e50
#define REG_OPMODE       0x1e54
#define REG_PRIMADDRESS  0x1e58
#define REG_PRIMEND      0x1e5c
#define REG_WIADDRNB     0x1e60
#define REG_WFLAGNB      0x1e64
#define REG_WIMEMADDR    0x1e68
#define REG_WCODEADDR    0x1e6c
#define REG_WMISC        0x1e70
#define REG_DWG_INDIR_WT 0x1e80

/* VGA registers (MMIO) */
#define REG_ATTR_IDX     0x1fc0
#define REG_ATTR_DATA    0x1fc1
#define REG_INSTS0       0x1fc2
#define REG_MISC         0x1fc2
#define REG_SEQ_IDX      0x1fc4
#define REG_SEQ_DATA     0x1fc5
#define REG_MISCREAD     0x1fcc
#define REG_GCTL_IDX     0x1fce
#define REG_GCTL_DATA    0x1fcf
#define REG_CRTC_IDX     0x1fd4
#define REG_CRTC_DATA    0x1fd5
#define REG_INSTS1       0x1fda
#define REG_CRTCEXT_IDX  0x1fde
#define REG_CRTCEXT_DATA 0x1fdf
#define REG_CACHEFLUSH   0x1fff

/* G200 WARP instruction memory aperture (0x2000-0x207f) */
#define REG_WIMEMDATA_START 0x2000
#define REG_WIMEMDATA_END   0x207f

/* Mystique / G100 / G200 3D, DMA & surface registers */
#define REG_TMR0         0x2c00
#define REG_TMR1         0x2c04
#define REG_TMR2         0x2c08
#define REG_TMR3         0x2c0c
#define REG_TMR4         0x2c10
#define REG_TMR5         0x2c14
#define REG_TMR6         0x2c18
#define REG_TMR7         0x2c1c
#define REG_TMR8         0x2c20
#define REG_TEXORG       0x2c24
#define REG_TEXWIDTH     0x2c28
#define REG_TEXHEIGHT    0x2c2c
#define REG_TEXCTL       0x2c30
#define REG_TEXTRANS     0x2c34
#define REG_TEXTRANSHIGH 0x2c38
#define REG_TEXCTL2      0x2c3c
#define REG_SECADDRESS   0x2c40
#define REG_SECEND       0x2c44
#define REG_SOFTRAP      0x2c48
#define REG_DWGSYNC      0x2c4c
#define REG_DR0_Z32LSB   0x2c50
#define REG_DR0_Z32MSB   0x2c54
#define REG_TEXFILTER    0x2c58
#define REG_TEXBORDERCOL 0x2c5c
#define REG_DR2_Z32LSB   0x2c60
#define REG_DR2_Z32MSB   0x2c64
#define REG_DR3_Z32LSB   0x2c68
#define REG_DR3_Z32MSB   0x2c6c
#define REG_ALPHASTART   0x2c70
#define REG_ALPHAXINC    0x2c74
#define REG_ALPHAYINC    0x2c78
#define REG_ALPHACTRL    0x2c7c
#define REG_SPECRSTART   0x2c80
#define REG_SPECRXINC    0x2c84
#define REG_SPECRYINC    0x2c88
#define REG_SPECGSTART   0x2c8c
#define REG_SPECGXINC    0x2c90
#define REG_SPECGYINC    0x2c94
#define REG_SPECBSTART   0x2c98
#define REG_SPECBXINC    0x2c9c
#define REG_SPECBYINC    0x2ca0
#define REG_TEXORG1      0x2ca4
#define REG_TEXORG2      0x2ca8
#define REG_TEXORG3      0x2cac
#define REG_TEXORG4      0x2cb0
#define REG_SRCORG       0x2cb4
#define REG_DSTORG       0x2cb8
#define REG_SETUPADDRESS 0x2cd0
#define REG_SETUPEND     0x2cd4
#define REG_WR0          0x2d00
#define REG_WR63         0x2dfc

/* Integrated DAC registers */
#define REG_PALWTADD     0x3c00
#define REG_PALDATA      0x3c01
#define REG_PIXRDMSK     0x3c02
#define REG_PALRDADD     0x3c03
#define REG_X_DATAREG    0x3c0a
#define REG_CURPOSX      0x3c0c
#define REG_CURPOSY      0x3c0e

/* G200 Backend Scaler (BES) registers */
#define REG_BESA1ORG     0x3d00
#define REG_BESA2ORG     0x3d04
#define REG_BESB1ORG     0x3d08
#define REG_BESB2ORG     0x3d0c
#define REG_BESA1CORG    0x3d10
#define REG_BESA2CORG    0x3d14
#define REG_BESB1CORG    0x3d18
#define REG_BESB2CORG    0x3d1c
#define REG_BESCTL       0x3d20
#define REG_BESPITCH     0x3d24
#define REG_BESHCOORD    0x3d28
#define REG_BESVCOORD    0x3d2c
#define REG_BESHISCAL    0x3d30
#define REG_BESVISCAL    0x3d34
#define REG_BESHSRCST    0x3d38
#define REG_BESHSRCEND   0x3d3c
#define REG_BESLUMACTL   0x3d40
#define REG_BESV1WGHT    0x3d48
#define REG_BESV2WGHT    0x3d4c
#define REG_BESHSRCLST   0x3d50
#define REG_BESV1SRCLST  0x3d54
#define REG_BESV2SRCLST  0x3d58
#define REG_BESA1C3ORG   0x3d60
#define REG_BESA2C3ORG   0x3d64
#define REG_BESB1C3ORG   0x3d68
#define REG_BESB2C3ORG   0x3d6c
#define REG_BESGLOBCTL   0x3dc0
#define REG_BESSTATUS    0x3dc4

#define REG_STATUS_VSYNCSTS           (1 << 3)

#define CRTCX_R0_STARTADD_MASK        (0xf << 0)
#define CRTCX_R0_OFFSET_MASK          (3 << 4)
#define CRTCX_R0_STARTADD_BIT20       (1 << 6)

#define CRTCX_R1_HTOTAL8              (1 << 0)
#define CRTCX_R1_HBLKSTRT8            (1 << 1)
#define CRTCX_R1_HSYNCSTR8            (1 << 2)
#define CRTCX_R1_HBLKEND6             (1 << 6)

#define CRTCX_R2_VTOTAL10             (1 << 0)
#define CRTCX_R2_VTOTAL11             (1 << 1)
#define CRTCX_R2_VDISPEND10           (1 << 2)
#define CRTCX_R2_VBLKSTR10            (1 << 3)
#define CRTCX_R2_VBLKSTR11            (1 << 4)
#define CRTCX_R2_VSYNCSTR10           (1 << 5)
#define CRTCX_R2_VSYNCSTR11           (1 << 6)
#define CRTCX_R2_LINECOMP10           (1 << 7)

#define CRTCX_R3_MGAMODE              (1 << 7)

/* DAC indirect registers */
#define XREG_XCURADDL                 0x04
#define XREG_XCURADDH                 0x05
#define XREG_XCURCTRL                 0x06

#define XREG_XCURCOL0R                0x08
#define XREG_XCURCOL0G                0x09
#define XREG_XCURCOL0B                0x0a

#define XREG_XCURCOL1R                0x0c
#define XREG_XCURCOL1G                0x0d
#define XREG_XCURCOL1B                0x0e

#define XREG_XCURCOL2R                0x10
#define XREG_XCURCOL2G                0x11
#define XREG_XCURCOL2B                0x12

#define XREG_XVREFCTRL                0x18
#define XREG_XMULCTRL                 0x19
#define XREG_XPIXCLKCTRL              0x1a
#define XREG_XGENCTRL                 0x1d
#define XREG_XMISCCTRL                0x1e

#define XREG_XGENIOCTRL2              0x29
#define XREG_XGENIOCTRL               0x2a
#define XREG_XGENIODATA               0x2b

#define XREG_XSYSPLLM                 0x2c
#define XREG_XSYSPLLN                 0x2d
#define XREG_XSYSPLLP                 0x2e
#define XREG_XSYSPLLSTAT              0x2f

#define XREG_XZOOMCTRL                0x38

#define XREG_XSENSETEST               0x3a

#define XREG_XCRCREML                 0x3c
#define XREG_XCRCREMH                 0x3d
#define XREG_XCRCBITSEL               0x3e

#define XREG_XCOLKEYMSKL              0x40
#define XREG_XCOLKEYMSKH              0x41
#define XREG_XCOLKEYL                 0x42
#define XREG_XCOLKEYH                 0x43

#define XREG_XPIXPLLAM                0x44
#define XREG_XPIXPLLAN                0x45
#define XREG_XPIXPLLAP                0x46

#define XREG_XPIXPLLBM                0x48
#define XREG_XPIXPLLBN                0x49
#define XREG_XPIXPLLBP                0x4a

#define XREG_XPIXPLLCM                0x4c
#define XREG_XPIXPLLCN                0x4d
#define XREG_XPIXPLLCP                0x4e
#define XREG_XPIXPLLSTAT              0x4f

/* G200 DAC color keying & 16-color cursor palette registers */
#define XREG_XKEYOPMODE               0x51
#define XREG_XCOLMSK0R                0x52
#define XREG_XCOLMSK0G                0x53
#define XREG_XCOLMSK0B                0x54
#define XREG_XCOLKEY0R                0x55
#define XREG_XCOLKEY0G                0x56
#define XREG_XCOLKEY0B                0x57

#define XREG_XCURCOL3R                0x60
#define XREG_XCURCOL15B               0x86

#define XMISCCTRL_VGA8DAC             (1 << 3)
#define XMISCCTRL_RAMCS               (1 << 4)

#define XMULCTRL_DEPTH_MASK           (7 << 0)
#define XMULCTRL_DEPTH_8              (0 << 0)
#define XMULCTRL_DEPTH_15             (1 << 0)
#define XMULCTRL_DEPTH_16             (2 << 0)
#define XMULCTRL_DEPTH_24             (3 << 0)
#define XMULCTRL_DEPTH_32_OVERLAYED   (4 << 0)
#define XMULCTRL_DEPTH_2G8V16         (5 << 0)
#define XMULCTRL_DEPTH_G16V16         (6 << 0)
#define XMULCTRL_DEPTH_32             (7 << 0)

#define XSYSPLLSTAT_SYSLOCK           (1 << 6)
#define XPIXPLLSTAT_SYSLOCK           (1 << 6)

#define XCURCTRL_CURMODE_MASK         (3 << 0)
#define XCURCTRL_CURMODE_MASK_G200    (7 << 0)
#define XCURCTRL_CURMODE_3COL         (1 << 0)
#define XCURCTRL_CURMODE_XGA          (2 << 0)
#define XCURCTRL_CURMODE_XWIN         (3 << 0)
#define XCURCTRL_CURMODE_16COL        (4 << 0)

#define DWGCTRL_OPCODE_MASK           (0xf << 0)
#define DWGCTRL_OPCODE_LINE_OPEN      (0x0 << 0)
#define DWGCTRL_OPCODE_AUTOLINE_OPEN  (0x1 << 0)
#define DWGCTRL_OPCODE_LINE_CLOSE     (0x2 << 0)
#define DWGCTRL_OPCODE_AUTOLINE_CLOSE (0x3 << 0)
#define DWGCTRL_OPCODE_TRAP           (0x4 << 0)
#define DWGCTRL_OPCODE_TEXTURE_TRAP   (0x6 << 0)
#define DWGCTRL_OPCODE_ILOAD_HIGH     (0x7 << 0)
#define DWGCTRL_OPCODE_BITBLT         (0x8 << 0)
#define DWGCTRL_OPCODE_ILOAD          (0x9 << 0)
#define DWGCTRL_OPCODE_IDUMP          (0xa << 0)
#define DWGCTRL_OPCODE_FBITBLT        (0xc << 0)
#define DWGCTRL_OPCODE_ILOAD_SCALE    (0xd << 0)
#define DWGCTRL_OPCODE_ILOAD_HIGHV    (0xe << 0)
#define DWGCTRL_OPCODE_ILOAD_FILTER   (0xf << 0)
#define DWGCTRL_ATYPE_MASK            (7 << 4)
#define DWGCTRL_ATYPE_RPL             (0 << 4)
#define DWGCTRL_ATYPE_RSTR            (1 << 4)
#define DWGCTRL_ATYPE_ZI              (3 << 4)
#define DWGCTRL_ATYPE_BLK             (4 << 4)
#define DWGCTRL_ATYPE_I               (7 << 4)
#define DWGCTRL_LINEAR                (1 << 7)
#define DWGCTRL_ZMODE_MASK            (7 << 8)
#define DWGCTRL_ZMODE_NOZCMP          (0 << 8)
#define DWGCTRL_ZMODE_ZE              (2 << 8)
#define DWGCTRL_ZMODE_ZNE             (3 << 8)
#define DWGCTRL_ZMODE_ZLT             (4 << 8)
#define DWGCTRL_ZMODE_ZLTE            (5 << 8)
#define DWGCTRL_ZMODE_ZGT             (6 << 8)
#define DWGCTRL_ZMODE_ZGTE            (7 << 8)
#define DWGCTRL_SOLID                 (1 << 11)
#define DWGCTRL_ARZERO                (1 << 12)
#define DWGCTRL_SGNZERO               (1 << 13)
#define DWGCTRL_SHTZERO               (1 << 14)
#define DWGCTRL_BOP_MASK              (0xf << 16)
#define DWGCTRL_TRANS_SHIFT           (20)
#define DWGCTRL_TRANS_MASK            (0xf << DWGCTRL_TRANS_SHIFT)
#define DWGCTRL_BLTMOD_MASK           (0xf << 25)
#define DWGCTRL_BLTMOD_BMONOLEF       (0x0 << 25)
#define DWGCTRL_BLTMOD_BPLAN          (0x1 << 25)
#define DWGCTRL_BLTMOD_BFCOL          (0x2 << 25)
#define DWGCTRL_BLTMOD_BU32BGR        (0x3 << 25)
#define DWGCTRL_BLTMOD_BMONOWF        (0x4 << 25)
#define DWGCTRL_BLTMOD_BU32RGB        (0x7 << 25)
#define DWGCTRL_BLTMOD_BU24BGR        (0xb << 25)
#define DWGCTRL_BLTMOD_BUYUV          (0xe << 25)
#define DWGCTRL_BLTMOD_BU24RGB        (0xf << 25)
#define DWGCTRL_PATTERN               (1 << 29)
#define DWGCTRL_TRANSC                (1 << 30)
#define DWGCTRL_CLIPDIS               (UINT32_C(1) << 31)
#define BOP(x)                        ((x) << 16)

#define MACCESS_PWIDTH_MASK           (3 << 0)
#define MACCESS_PWIDTH_8              (0 << 0)
#define MACCESS_PWIDTH_16             (1 << 0)
#define MACCESS_PWIDTH_32             (2 << 0)
#define MACCESS_PWIDTH_24             (3 << 0)
#define MACCESS_ZWIDTH                (1 << 3)
#define MACCESS_FOGEN                 (1 << 26)
#define MACCESS_BYPASS332             (1 << 28)
#define MACCESS_TLUTLOAD              (1 << 29)
#define MACCESS_NODITHER              (1 << 30)
#define MACCESS_DIT555                (UINT32_C(1) << 31)

#define PITCH_MASK                    0xfe0
#define PITCH_MASK_G200               0x1fe0
#define PITCH_YLIN                    (1 << 15)

#define SGN_SDYDXL                    (1 << 0)
#define SGN_SCANLEFT                  (1 << 0)
#define SGN_SDXL                      (1 << 1)
#define SGN_SDY                       (1 << 2)
#define SGN_SDXR                      (1 << 5)

#define DMA_ADDR_MASK                 0xfffffffc
#define DMA_MODE_MASK                 3

#define DMA_MODE_REG                  0
#define DMA_MODE_BLIT                 1
#define DMA_MODE_VECTOR               2
#define DMA_MODE_RESERVED             3

#define STATUS_SOFTRAPEN              (1 << 0)
#define STATUS_PICKPEN                (1 << 2)
#define STATUS_VSYNCPEN               (1 << 4)
#define STATUS_VLINEPEN               (1 << 5)
#define STATUS_EXTPEN                 (1 << 6)
#define STATUS_WPEN                   (1 << 7)
#define STATUS_WCPEN                  (1 << 8)
#define STATUS_DWGENGSTS              (1 << 16)
#define STATUS_ENDPRDMASTS            (1 << 17)
#define STATUS_WBUSY                  (1 << 18)

#define ICLEAR_SOFTRAPICLR            (1 << 0)
#define ICLEAR_PICKICLR               (1 << 2)
#define ICLEAR_VLINEICLR              (1 << 5)
#define ICLEAR_WICLR                  (1 << 7)
#define ICLEAR_WCICLR                 (1 << 8)

#define IEN_SOFTRAPEN                 (1 << 0)

#define TEXCTL_TEXFORMAT_MASK         (0xf << 0)
#define TEXCTL_TEXFORMAT_MASK_LEGACY  (0x7 << 0)
#define TEXCTL_TEXFORMAT_TW4          (0x0 << 0)
#define TEXCTL_TEXFORMAT_TW8          (0x1 << 0)
#define TEXCTL_TEXFORMAT_TW15         (0x2 << 0)
#define TEXCTL_TEXFORMAT_TW16         (0x3 << 0)
#define TEXCTL_TEXFORMAT_TW12         (0x4 << 0)
#define TEXCTL_TEXFORMAT_TW32         (0x6 << 0)
#define TEXCTL_TEXFORMAT_TW8A         (0x7 << 0)
#define TEXCTL_TEXFORMAT_TW8AL        (0x8 << 0)
#define TEXCTL_TEXFORMAT_TW422        (0xa << 0)
#define TEXCTL_TEXFORMAT_TW422UYVY    (0xb << 0)
#define TEXCTL_PALSEL_MASK            (0xf << 4)
#define TEXCTL_TPITCH_SHIFT           (16)
#define TEXCTL_TPITCH_MASK            (7 << TEXCTL_TPITCH_SHIFT)
#define TEXCTL_TPITCHLIN              (1 << 8)
#define TEXCTL_TPITCHEXT_MASK         (0x7ff << 9)
#define TEXCTL_NPCEN                  (1 << 21)
#define TEXCTL_OWALPHA                (1 << 22)
#define TEXCTL_AZEROEXTEND            (1 << 23)
#define TEXCTL_DECALCKEY              (1 << 24)
#define TEXCTL_TAKEY                  (1 << 25)
#define TEXCTL_TAMASK                 (1 << 26)
#define TEXCTL_CLAMPV                 (1 << 27)
#define TEXCTL_CLAMPU                 (1 << 28)
#define TEXCTL_TMODULATE              (1 << 29)
#define TEXCTL_STRANS                 (1 << 30)
#define TEXCTL_ITRANS                 (UINT32_C(1) << 31)

#define TEXCTL2_DECALBLEND            (1 << 0)
#define TEXCTL2_IDECAL                (1 << 1)
#define TEXCTL2_DECALDIS              (1 << 2)
#define TEXCTL2_CKSTRANSDIS           (1 << 4)
#define TEXCTL2_BORDEREN              (1 << 5)
#define TEXCTL2_SPECEN                (1 << 6)
#define TEXCTL2_TABLEFOG              (1 << 8)

#define TEXFILTER_MIN_MASK            (0xf << 0)
#define TEXFILTER_MIN_NRST            0x0
#define TEXFILTER_MIN_BILIN           0x2
#define TEXFILTER_MIN_CNST            0x3
#define TEXFILTER_MIN_MM1S            0x8
#define TEXFILTER_MIN_MM2S            0x9
#define TEXFILTER_MIN_MM4S            0xa
#define TEXFILTER_MIN_MM8S            0xc
#define TEXFILTER_MAG_SHIFT           4
#define TEXFILTER_MAG_MASK            (0xf << 4)
#define TEXFILTER_AVGSTRIDE           (1 << 19)
#define TEXFILTER_FILTERALPHA         (1 << 20)
#define TEXFILTER_FTHRES_SHIFT        21
#define TEXFILTER_FTHRES_MASK         (0xff << 21)
#define TEXFILTER_MAPNB_SHIFT         29
#define TEXFILTER_MAPNB_MASK          (0x7u << 29)

#define ALPHACTRL_SRC_MASK            (0xf << 0)
#define ALPHACTRL_SRC_ZERO            0x0
#define ALPHACTRL_SRC_ONE             0x1
#define ALPHACTRL_SRC_DST_COLOR       0x2
#define ALPHACTRL_SRC_INV_DST_COLOR   0x3
#define ALPHACTRL_SRC_SRC_ALPHA       0x4
#define ALPHACTRL_SRC_INV_SRC_ALPHA   0x5
#define ALPHACTRL_SRC_DST_ALPHA       0x6
#define ALPHACTRL_SRC_INV_DST_ALPHA   0x7
#define ALPHACTRL_SRC_ALPHA_SAT       0x8
#define ALPHACTRL_DST_SHIFT           4
#define ALPHACTRL_DST_MASK            (0x7 << 4)
#define ALPHACTRL_DST_ZERO            0x0
#define ALPHACTRL_DST_ONE             0x1
#define ALPHACTRL_DST_SRC_COLOR       0x2
#define ALPHACTRL_DST_INV_SRC_COLOR   0x3
#define ALPHACTRL_DST_SRC_ALPHA       0x4
#define ALPHACTRL_DST_INV_SRC_ALPHA   0x5
#define ALPHACTRL_DST_DST_ALPHA       0x6
#define ALPHACTRL_DST_INV_DST_ALPHA   0x7
#define ALPHACTRL_ALPHACHANNEL        (1 << 8)
#define ALPHACTRL_VIDEOALPHA          (1 << 9)
#define ALPHACTRL_ASTIPPLE            (1 << 11)
#define ALPHACTRL_ATEN                (1 << 12)
#define ALPHACTRL_ATMODE_SHIFT        13
#define ALPHACTRL_ATMODE_MASK         (0x7 << 13)
#define ALPHACTRL_ATREF_SHIFT         16
#define ALPHACTRL_ATREF_MASK          (0xff << 16)
#define ALPHACTRL_ALPHASEL_SHIFT      24
#define ALPHACTRL_ALPHASEL_MASK       (0x3 << 24)

#define TEXHEIGHT_TH_MASK             (0x3f << 0)
#define TEXHEIGHT_THMASK_SHIFT        (18)
#define TEXHEIGHT_THMASK_MASK         (0x7ff << TEXHEIGHT_THMASK_SHIFT)

#define TEXWIDTH_TW_MASK              (0x3f << 0)
#define TEXWIDTH_TWMASK_SHIFT         (18)
#define TEXWIDTH_TWMASK_MASK          (0x7ff << TEXWIDTH_TWMASK_SHIFT)

#define TEXTRANS_TCKEY_MASK           (0xffff)
#define TEXTRANS_TKMASK_SHIFT         (16)
#define TEXTRANS_TKMASK_MASK          (0xffff << TEXTRANS_TKMASK_SHIFT)

#define MGA_ORG_SYSMEM                (1u << 0)
#define MGA_ORG_AGP                   (1u << 1)
#define MGA_ORG_ADDR_MASK             0xfffffff8u
#define MGA_TEXORG_ADDR_MASK          0xffffffe0u

#define DITHER_565                    0
#define DITHER_NONE_565               1
#define DITHER_555                    2
#define DITHER_NONE_555               3

/* PCI configuration registers */
#define OPTION_INTERLEAVE             (1 << 12)
#define OPTION_HARDPWMSK              (1 << 14)

/* BES control bits */
#define BESCTL_BESEN                  (1u << 0)
#define BESCTL_BESHFEN                (1u << 10)
#define BESCTL_BESVFEN                (1u << 11)
#define BESCTL_BESHFIXC               (1u << 12)
#define BESCTL_BESCUPS                (1u << 16)
#define BESCTL_BES420PL               (1u << 17)
#define BESCTL_BESDITH                (1u << 18)
#define BESCTL_BESHMIR                (1u << 19)
#define BESCTL_BESBWEN                (1u << 20)
#define BESCTL_BESBLANK               (1u << 21)
#define BESCTL_BESFSELM               (1u << 24)
#define BESCTL_BESFSEL_SHIFT          25
#define BESCTL_BESFSEL_MASK           (3u << 25)

#define BESGLOBCTL_BESHZOOM           (1u << 0)
#define BESGLOBCTL_BESHZOOMF          (1u << 1)
#define BESGLOBCTL_BESCORDER          (1u << 3)
#define BESGLOBCTL_BESREGHUP          (1u << 4)
#define BESGLOBCTL_BESVCNT_SHIFT      16
#define BESGLOBCTL_BESVCNT_MASK       (0xfffu << 16)

enum {
    MGA_2064W,  /* Millennium */
    MGA_1064SG, /* Mystique */
    MGA_1164SG, /* Mystique 220 */
    MGA_2164W,  /* Millennium II */
    MGA_G100,   /* Productiva G100 */
    MGA_G200,   /* Millennium / Mystique G200 */
};

enum {
    FIFO_INVALID          = (0x00 << 24),
    FIFO_WRITE_CTRL_BYTE  = (0x01 << 24),
    FIFO_WRITE_CTRL_LONG  = (0x02 << 24),
    FIFO_WRITE_ILOAD_LONG = (0x03 << 24)
};

enum {
    MGA_DMA_STATE_IDLE = 0,
    MGA_DMA_STATE_PRI,
    MGA_DMA_STATE_SEC
};

typedef struct {
    uint32_t addr_type;
    uint32_t val;
} fifo_entry_t;

typedef struct {
    uint32_t a1org, a2org, b1org, b2org;
    uint32_t a1corg, a2corg, b1corg, b2corg;
    uint32_t a1c3org, a2c3org, b1c3org, b2c3org;
    uint32_t ctl;
    uint32_t globctl;
    uint32_t pitch;
    uint32_t hcoord;
    uint32_t vcoord;
    uint32_t hiscal;
    uint32_t viscal;
    uint32_t hsrcst;
    uint32_t hsrcend;
    uint32_t hsrclst;
    uint32_t lumactl;
    uint32_t v1wght;
    uint32_t v2wght;
    uint32_t v1srclst;
    uint32_t v2srclst;
} mga_bes_t;

typedef struct {
    uint32_t wiaddr;
    uint32_t wflag;
    uint32_t wgetmsb;
    uint32_t wvrtxsz;
    uint32_t wimemaddr;
    uint32_t wcodeaddr;
    uint32_t wmisc;
    uint32_t setupaddress;
    uint32_t setupend;
    uint32_t wr[64];
    uint32_t imem[1024];
} mga_warp_t;

typedef struct mystique_t {
    svga_t svga;

    rom_t bios_rom;

    int type, is_agp, is_sgram;

    float pll_ref_clock;

    mem_mapping_t lfb_mapping, ctrl_mapping,
        iload_mapping;

    uint8_t int_line, xcurctrl,
        xsyspllm, xsysplln, xsyspllp,
        xgenioctrl, xgeniodata, xgenioctrl2,
        xmulctrl, xgenctrl,
        xmiscctrl, xpixclkctrl,
        xvrefctrl, dmamod,
        dmadatasiz, dirdatasiz,
        xcolkeymskl, xcolkeymskh,
        xcolkeyl, xcolkeyh,
        xcrcbitsel, xkeyopmode,
        xcolmsk0[3], xcolkey0[3];

    uint16_t ien;

    uint8_t pci_slot, irq_state, pad, pad0;

    uint8_t pci_regs[256], crtcext_regs[8],
        xreg_regs[256], dmamap[16];

    uint32_t option2, memrdbk, agp_pll, primptr, status_swflag;

    int vram_size, crtcext_idx, xreg_idx, xzoomctrl;

    atomic_int busy, blitter_submit_refcount,
        blitter_submit_dma_refcount, blitter_complete_refcount,
        endprdmasts_pending, softrap_pending,
        fifo_read_idx, fifo_write_idx;

    uint32_t vram_mask, vram_mask_w, vram_mask_l,
        lfb_base, ctrl_base, iload_base,
        ma_latch_old, maccess, mctlwtst, maccess_running,
        softrap_pending_val;

    atomic_uint status;
    atomic_uint dwgsync;
    atomic_bool softrap_status_read;

    uint64_t blitter_time, status_time;

    pc_timer_t softrap_pending_timer, wake_timer;

    fifo_entry_t fifo[FIFO_SIZE];

    thread_t *fifo_thread;

    event_t *wake_fifo_thread, *fifo_not_full_event;

    struct {
        int m, n, p, s;
    } xpixpll[3];

    struct {
        uint8_t funcnt : 7, stylelen,
            dmamod;

        int16_t fxleft, fxright,
            xdst;

        uint16_t cxleft, cxright,
            length;

        int xoff, yoff, selline, ydst,
            length_cur, iload_rem_count, idump_end_of_line, words,
            ta_key, ta_mask, lastpix_r, lastpix_g,
            lastpix_b, highv_line, beta, dither, err, k1, k2,
            filter_have_prev;

        bool pattern[8][16];

        uint32_t dwgctrl, dwgctrl_running, bcol, fcol,
            pitch, plnwt, ybot, ydstorg,
            ytop, texorg, texwidth, texheight,
            texctl, textrans, textranshigh, texctl2,
            texbordercol, zorg, ydst_lin,
            src_addr, z_base, iload_rem_data, highv_data,
            fogcol, fogxinc : 24, fogyinc : 24, fogstart : 24,
            alphactrl, alphaxinc : 24, alphayinc : 24, alphastart : 24,
            texfilter, srcorg, dstorg;

        uint32_t texorg_mip[4];
        uint32_t spec_r[3], spec_g[3], spec_b[3]; /* [0]=start, [1]=xinc, [2]=yinc */

        uint32_t src[4], ar[7],
            dr[16], tmr[9];

        uint64_t extended_dr[4];

        struct {
            int sdydxl, scanleft, sdxl, sdy,
                sdxr;
        } sgn;

        /* Single-page AGP/SysMem texture pointer cache */
        uint32_t       tex_cache_page;
        const uint8_t *tex_cache_ptr;
    } dwgreg;

    struct {
        uint8_t r, g, b;
    } lut[256];

    struct {
        uint16_t pos_x, pos_y,
            addr;
        uint32_t col[16];
    } cursor;

    struct {
        atomic_int pri_state, sec_state, iload_state, state;

        atomic_uint primaddress, primend, secaddress, secend,
            pri_header, sec_header,
            iload_header;

        atomic_uint words_expected;

        mutex_t *lock;
    } dma;

    mga_bes_t  bes;
    mga_warp_t warp;

    uint8_t thread_run;

    void *i2c, *i2c_ddc, *ddc;
} mystique_t;

/* Drawing writes only change the bits set in the plane write mask. */
#define MGA_PLNWT(new_val, cur_val) (((new_val) & mystique->dwgreg.plnwt) | ((cur_val) & ~mystique->dwgreg.plnwt))

static inline int
mystique_fifo_empty(const mystique_t *mystique)
{
    return mystique->fifo_read_idx == mystique->fifo_write_idx;
}

static inline uint32_t
mga_pitch_mask(const mystique_t *mystique)
{
    return (mystique->type >= MGA_G200) ? PITCH_MASK_G200 : PITCH_MASK;
}

static inline int
mga_clip_test(const mystique_t *mystique, int x, uint32_t ydst_lin)
{
    if ((mystique->type >= MGA_G200) && (mystique->dwgreg.dwgctrl_running & DWGCTRL_CLIPDIS))
        return 1;
    return (x >= mystique->dwgreg.cxleft && x <= mystique->dwgreg.cxright &&
            ydst_lin >= mystique->dwgreg.ytop && ydst_lin <= mystique->dwgreg.ybot);
}

static inline uint8_t
mga_surf_read_b(const mystique_t *mystique, uint32_t org, uint32_t byte_off)
{
    if (mystique->type >= MGA_G200 && (org & MGA_ORG_SYSMEM)) {
        uint8_t val = 0;
        dma_bm_read((org & MGA_ORG_ADDR_MASK) + byte_off, &val, 1, 1);
        return val;
    }
    const uint32_t base = (mystique->type >= MGA_G200) ? (org & MGA_ORG_ADDR_MASK) : 0;
    return mystique->svga.vram[(base + byte_off) & mystique->vram_mask];
}

static inline uint16_t
mga_surf_read_w(const mystique_t *mystique, uint32_t org, uint32_t byte_off)
{
    if (mystique->type >= MGA_G200 && (org & MGA_ORG_SYSMEM)) {
        uint16_t val = 0;
        dma_bm_read((org & MGA_ORG_ADDR_MASK) + byte_off, (uint8_t *) &val, 2, 2);
        return val;
    }
    const uint32_t base = (mystique->type >= MGA_G200) ? (org & MGA_ORG_ADDR_MASK) : 0;
    uint16_t       val;
    memcpy(&val, &mystique->svga.vram[(base + byte_off) & mystique->vram_mask], sizeof(val));
    return val;
}

static inline uint32_t
mga_surf_read_l(const mystique_t *mystique, uint32_t org, uint32_t byte_off)
{
    if (mystique->type >= MGA_G200 && (org & MGA_ORG_SYSMEM)) {
        uint32_t val = 0;
        dma_bm_read((org & MGA_ORG_ADDR_MASK) + byte_off, (uint8_t *) &val, 4, 4);
        return val;
    }
    const uint32_t base = (mystique->type >= MGA_G200) ? (org & MGA_ORG_ADDR_MASK) : 0;
    uint32_t       val;
    memcpy(&val, &mystique->svga.vram[(base + byte_off) & mystique->vram_mask], sizeof(val));
    return val;
}

static inline uint32_t
mga_surf_read_24(const mystique_t *mystique, uint32_t org, uint32_t byte_off)
{
    if (mystique->type >= MGA_G200 && (org & MGA_ORG_SYSMEM)) {
        uint8_t b[3] = { 0, 0, 0 };
        dma_bm_read((org & MGA_ORG_ADDR_MASK) + byte_off, b, 3, 1);
        return (uint32_t) b[0] | ((uint32_t) b[1] << 8) | ((uint32_t) b[2] << 16);
    }
    const uint32_t base = (mystique->type >= MGA_G200) ? (org & MGA_ORG_ADDR_MASK) : 0;
    uint32_t       b0   = mystique->svga.vram[(base + byte_off) & mystique->vram_mask];
    uint32_t       b1   = mystique->svga.vram[(base + byte_off + 1) & mystique->vram_mask];
    uint32_t       b2   = mystique->svga.vram[(base + byte_off + 2) & mystique->vram_mask];
    return b0 | (b1 << 8) | (b2 << 16);
}

static inline void
mga_surf_write_b(mystique_t *mystique, uint32_t org, uint32_t byte_off, uint8_t val)
{
    if (mystique->type >= MGA_G200 && (org & MGA_ORG_SYSMEM)) {
        dma_bm_write((org & MGA_ORG_ADDR_MASK) + byte_off, &val, 1, 1);
        return;
    }
    const uint32_t base = (mystique->type >= MGA_G200) ? (org & MGA_ORG_ADDR_MASK) : 0;
    const uint32_t addr = (base + byte_off) & mystique->vram_mask;
    mystique->svga.vram[addr] = val;
    mystique->svga.changedvram[addr >> 12] = mystique->svga.monitor->mon_changeframecount;
}

static inline void
mga_surf_write_w(mystique_t *mystique, uint32_t org, uint32_t byte_off, uint16_t val)
{
    if (mystique->type >= MGA_G200 && (org & MGA_ORG_SYSMEM)) {
        dma_bm_write((org & MGA_ORG_ADDR_MASK) + byte_off, (const uint8_t *) &val, 2, 2);
        return;
    }
    const uint32_t base = (mystique->type >= MGA_G200) ? (org & MGA_ORG_ADDR_MASK) : 0;
    const uint32_t addr = (base + byte_off) & mystique->vram_mask;
    memcpy(&mystique->svga.vram[addr], &val, sizeof(val));
    mystique->svga.changedvram[addr >> 12] = mystique->svga.monitor->mon_changeframecount;
}

static inline void
mga_surf_write_l(mystique_t *mystique, uint32_t org, uint32_t byte_off, uint32_t val)
{
    if (mystique->type >= MGA_G200 && (org & MGA_ORG_SYSMEM)) {
        dma_bm_write((org & MGA_ORG_ADDR_MASK) + byte_off, (const uint8_t *) &val, 4, 4);
        return;
    }
    const uint32_t base = (mystique->type >= MGA_G200) ? (org & MGA_ORG_ADDR_MASK) : 0;
    const uint32_t addr = (base + byte_off) & mystique->vram_mask;
    memcpy(&mystique->svga.vram[addr], &val, sizeof(val));
    mystique->svga.changedvram[addr >> 12] = mystique->svga.monitor->mon_changeframecount;
}

static inline void
mga_surf_write_24(mystique_t *mystique, uint32_t org, uint32_t byte_off, uint32_t val)
{
    if (mystique->type >= MGA_G200 && (org & MGA_ORG_SYSMEM)) {
        uint8_t b[3] = { val & 0xff, (val >> 8) & 0xff, (val >> 16) & 0xff };
        dma_bm_write((org & MGA_ORG_ADDR_MASK) + byte_off, b, 3, 1);
        return;
    }
    const uint32_t base = (mystique->type >= MGA_G200) ? (org & MGA_ORG_ADDR_MASK) : 0;
    for (uint32_t i = 0; i < 3; i++) {
        uint32_t addr = (base + byte_off + i) & mystique->vram_mask;
        mystique->svga.vram[addr] = (val >> (i * 8)) & 0xff;
        mystique->svga.changedvram[addr >> 12] = mystique->svga.monitor->mon_changeframecount;
    }
}

/* Shared helpers exported by vid_mga.c */
extern const uint8_t mga_trans_masks[16][16];
extern const double  mga_bayer_mat[4][4];

extern void     mystique_unsupported(const char *fmt, ...);
extern uint32_t mga_bitop(uint32_t src, uint32_t dst, uint32_t dwgctrl);
extern uint16_t mga_dither(mystique_t *mystique, int r, int g, int b, int x, int y);
extern int      mga_z_check(uint16_t z, uint16_t old_z, uint32_t z_mode);
extern int      mga_z_check_32(uint32_t z, uint32_t old_z, uint32_t z_mode);
extern void     mga_primptr_writeback(mystique_t *mystique);

/* G200 3D rasterizer (vid_mga_g200_3d.c) */
extern void mga_g200_blit_trap_i(mystique_t *mystique);
extern void mga_g200_blit_texture_trap(mystique_t *mystique);

/* G200 Backend Scaler (vid_mga_bes.c) */
extern uint8_t  mga_bes_read_b(mystique_t *mystique, uint32_t addr);
extern void     mga_bes_write_b(mystique_t *mystique, uint32_t addr, uint8_t val);
extern void     mga_bes_write_l(mystique_t *mystique, uint32_t addr, uint32_t val);
extern void     mga_bes_overlay_draw(svga_t *svga, int displine);
extern void     mga_bes_reset(mystique_t *mystique);

/* G200 WARP stub / setup engine (vid_mga_warp.c) */
extern void     mga_warp_reset(mystique_t *mystique);
extern uint8_t  mga_warp_read_b(mystique_t *mystique, uint32_t addr);
extern void     mga_warp_write_b(mystique_t *mystique, uint32_t addr, uint8_t val);
extern void     mga_warp_write_l(mystique_t *mystique, uint32_t addr, uint32_t val);
extern void     mga_warp_accel_write_l(mystique_t *mystique, uint32_t addr, uint32_t val);

#endif /* VID_MGA_H */
