#!/usr/bin/env python3
"""Register-level tests for the ThinkPad 380D development machine (tp380d).

Covers the three chips that were written from datasheets for it:
  * the 82437MX MTSC host bridge   (PCI 00:00.0, i430mx_device)
  * the 82371MX MPIIX              (PCI 00:01.0, mpiix_device)
  * the NS PC87338 Super I/O       (2Eh/2Fh, pc873xx_device with PC87338)

Each test boots the machine held at power-on and never steps it, so the
CPU has not run a single BIOS instruction: every value read is a reset value
or the result of the test's own writes, through the automation socket
(`pcir`, `pciw`, `ior`, `iow`).

Expected values come from the datasheets (marked [D]) as recorded in
ainotes/430mx-register-map.md. A value that is the emulator's own choice
rather than the datasheet's is marked [E].

Needs the machine's system BIOS, which is not distributable and so is not in
the repository: the tests skip when it is missing.

  TP380D_EMULATOR=<build>/src/86Box TP380D_ROMS=<roms dir> \\
      python3 -m unittest tests/machine/test_tp380d_registers.py -v

TP380D_ROMS defaults to <repository>/roms. Scratch VMs go under
TP380D_WORK (default ~/havoc-work), never /tmp.
"""

import json
import os
import shutil
import socket
import subprocess
import tempfile
import time
import unittest

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
EMULATOR = os.environ.get("TP380D_EMULATOR", "")
ROMS = os.environ.get("TP380D_ROMS", os.path.join(REPO, "roms"))
WORK = os.environ.get("TP380D_WORK", os.path.expanduser("~/havoc-work"))
BIOS = os.path.join(ROMS, "machines", "tp380d", "i1et49ww.bin")

CONFIG = """[General]
vid_renderer = qt_software

[Machine]
cpu_family = pentium_tillamook
cpu_multi = 2.5
cpu_speed = 150000000
cpu_use_dynarec = 1
fpu_type = internal
machine = tp380d
mem_size = 16384

[Video]
gfxcard = internal

[Input devices]
keyboard_type = keyboard_ps2
mouse_type = trackpoint
"""


class Machine:
    """One held tp380d process and its automation socket."""

    def __init__(self, *, fn_keys=False, mouse="trackpoint", cpu_speed=150000000, reuse=None, epr=False):
        os.makedirs(WORK, exist_ok=True)
        self.dir = reuse or tempfile.mkdtemp(prefix="tp380d-test-", dir=WORK)
        if reuse is None:
            cfg = CONFIG.replace("mouse_type = trackpoint", "mouse_type = " + mouse)
            cfg = cfg.replace("cpu_speed = 150000000", "cpu_speed = %d" % cpu_speed)
            with open(os.path.join(self.dir, "86box.cfg"), "w") as f:
                f.write(cfg)
                if fn_keys or epr:
                    f.write("\n[IBM ThinkPad 380D]\n")
                    if fn_keys:
                        f.write("fn_keys = 1\n")
                    if epr:
                        f.write("epr = 1\n")
        sock = os.path.join(self.dir, "control.sock")
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", SDL_AUDIODRIVER="dummy")
        self.proc = subprocess.Popen(
            [EMULATOR, "-N", "-P", self.dir, "-R", ROMS,
             "-L", os.path.join(self.dir, "run.log"),
             "--automation", "unix:" + sock, "--automation-hold"],
            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.time() + 60
        self.sock = None
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError("emulator exited early")
            try:
                s = socket.socket(socket.AF_UNIX)
                s.connect(sock)
                self.sock = s
                break
            except OSError:
                s.close()
                time.sleep(0.2)
        if self.sock is None:
            raise RuntimeError("automation socket never appeared")
        self.sock.settimeout(60)
        self.f = self.sock.makefile("rwb", buffering=0)
        self.req("status")

    def req(self, line):
        self.f.write((line + "\n").encode())
        reply = json.loads(self.f.readline())
        if not reply.get("ok"):
            raise RuntimeError("%s: %s" % (line, reply))
        return reply

    def close(self):
        try:
            self.f.close()
            self.sock.close()
            self.proc.kill()
            self.proc.wait(timeout=10)
        finally:
            shutil.rmtree(self.dir, ignore_errors=True)

    # PCI configuration space, straight from the function (bus 0).
    def cfg(self, dev, reg, length=1):
        r = self.req("pcir 0 %d 0 %d %d" % (dev, reg, length))
        data = bytes.fromhex(r["data"])
        return data[0] if length == 1 else int.from_bytes(data, "little")

    def cfg_w(self, dev, reg, value, length=1):
        data = value.to_bytes(length, "little").hex()
        self.req("pciw 0 %d 0 %d %s" % (dev, reg, data))

    def present(self, dev, func=0):
        return self.req("pcir 0 %d %d 0 2" % (dev, func))["present"]

    def inb(self, port):
        return self.req("ior %d 1" % port)["values"][0]

    def outb(self, port, value):
        self.req("iow %d 1 %d" % (port, value))


def needs_machine(cls):
    if not EMULATOR or not os.path.isfile(EMULATOR):
        return unittest.skip("set TP380D_EMULATOR to a build with the tp380d machine")(cls)
    if not os.path.isfile(BIOS):
        return unittest.skip("tp380d system BIOS not found: " + BIOS)(cls)
    return cls


class MachineCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.m = Machine()

    @classmethod
    def tearDownClass(cls):
        cls.m.close()


@needs_machine
class Mtsc(MachineCase):
    """82437MX MTSC, PCI 00:00.0 [D 3.2]."""

    DEV = 0

    def r(self, reg, n=1):
        return self.m.cfg(self.DEV, reg, n)

    def w(self, reg, v, n=1):
        self.m.cfg_w(self.DEV, reg, v, n)

    def test_00_identity(self):
        self.assertEqual(self.r(0x00, 2), 0x8086)
        self.assertEqual(self.r(0x02, 2), 0x1235)  # 430FX would be 122Dh
        self.assertEqual(self.r(0x08), 0x02)       # RID [M, 380D lspci]
        self.assertEqual(self.r(0x09, 3), 0x060000)

    def test_01_reset_values(self):
        self.assertEqual(self.r(0x04, 2), 0x0006)  # MAE off, bit 2 hardwired
        self.assertEqual(self.r(0x50), 0x40)       # PCON [D]
        self.assertEqual(self.r(0x57), 0x00)       # DRAMC: no host-bus speed code [D]
        self.assertEqual(self.r(0x58), 0x00)       # DRAMT
        self.assertEqual(self.r(0x68), 0x00)       # DRT
        self.assertEqual(self.r(0x72), 0x02)       # SMRAM
        for reg in range(0x59, 0x60):               # PAM0-6
            self.assertEqual(self.r(reg), 0x00, hex(reg))

    def test_02_bist_is_read_only_zero(self):
        self.w(0x0F, 0xFF)
        self.assertEqual(self.r(0x0F), 0x00)

    def test_03_pcicmd_only_mae_writable(self):
        self.w(0x04, 0xFFFF, 2)
        self.assertEqual(self.r(0x04, 2), 0x0006)
        self.w(0x04, 0x0000, 2)
        self.assertEqual(self.r(0x04, 2), 0x0004)  # bit 2 is hardwired 1 [D]
        self.w(0x04, 0x0006, 2)

    def test_04_pcon_mask_ef(self):
        self.w(0x50, 0xFF)
        self.assertEqual(self.r(0x50), 0xEF)       # bit 4 reserved [D]
        self.w(0x50, 0x40)

    def test_05_dramc_mask_df(self):
        self.w(0x57, 0xFF)
        self.assertEqual(self.r(0x57), 0xDF)       # SRT bit 4 kept, bit 5 reserved [D]
        self.w(0x57, 0x00)

    def test_06_dramt_all_bits(self):
        self.w(0x58, 0xFF)
        self.assertEqual(self.r(0x58), 0xFF)       # bit 7 MA buffer strength [D]
        self.w(0x58, 0x00)

    def test_07_drt_mask_0f(self):
        self.w(0x68, 0xFF)
        self.assertEqual(self.r(0x68), 0x0F)       # four rows only [D]
        self.w(0x68, 0x00)

    def test_08_pam_nibbles(self):
        self.w(0x59, 0xFF)
        # Per nibble: bit 0 RE, bit 1 WE, bit 2 CE, bit 3 reserved [D]; PAM0 has
        # only the upper nibble (F0000-FFFFF).
        self.w(0x59, 0xFF)
        self.assertEqual(self.r(0x59), 0x70)
        self.w(0x59, 0x00)
        self.w(0x5A, 0xFF)
        self.assertEqual(self.r(0x5A), 0x77)
        self.w(0x5A, 0x00)

    def test_09_drb_rows(self):
        # Four rows with 4 MB granularity; DRB defaults are 02h [D]; 64h is
        # reserved. Reset values are checked first, before any DRB write.
        self.assertEqual([self.r(0x60 + i) for i in range(4)], [0x02] * 4)
        self.assertEqual(self.r(0x64), 0x00)
        self.w(0x64, 0x08)
        self.assertEqual(self.r(0x64), 0x00)       # nothing at the fifth row
        # [E] The DRBs always read back the installed layout (the machine's
        # 16 MB = 4 units of 4 MB), whatever the guest writes.
        self.w(0x63, 0x20)
        self.assertEqual(self.r(0x63), 0x04)

    def test_10_status_write_one_to_clear_only_error_bits(self):
        before = self.r(0x06, 2)
        self.w(0x06, 0x0000, 2)                    # writing 0 clears nothing
        self.assertEqual(self.r(0x06, 2), before)
        self.assertEqual(before & 0x0600, 0x0200)  # DEVT = 01 [D]


@needs_machine
class Mpiix(MachineCase):
    """82371MX MPIIX, PCI 00:01.0, a single-function device [D 3.2]."""

    DEV = 1

    def r(self, reg, n=1):
        return self.m.cfg(self.DEV, reg, n)

    def w(self, reg, v, n=1):
        self.m.cfg_w(self.DEV, reg, v, n)

    def test_00_identity(self):
        self.assertEqual(self.r(0x00, 2), 0x8086)
        self.assertEqual(self.r(0x02, 2), 0x1234)
        self.assertEqual(self.r(0x08), 0x03)       # RID [M]
        self.assertEqual(self.r(0x09, 3), 0x068000)  # class [M]; datasheet text says 01h
        self.assertEqual(self.r(0x0E), 0x00)       # header type 00h, single function [M]

    def test_01_single_function(self):
        self.assertTrue(self.m.present(1, 0))
        # Function 1 does not answer: configuration reads give FFFFh.
        data = bytes.fromhex(self.m.req("pcir 0 1 1 0 2")["data"])
        self.assertEqual(data, b"\xff\xff")

    def test_02_reset_values(self):
        self.assertEqual(self.r(0x04, 2) & 0x0007, 0x0007)
        self.assertEqual(self.r(0x4C), 0x48)       # ECRT
        self.assertEqual(self.r(0x60), 0x80)       # PIRQRC A disabled
        self.assertEqual(self.r(0x61), 0x80)       # PIRQRC B disabled
        self.assertEqual(self.r(0x70), 0x80)       # MIRQRC
        self.assertEqual(self.r(0x6C, 2), 0x0000)  # IDETIM: IDE decode off
        self.assertEqual(self.r(0x76), 0x04)       # MDMARC0..2 disabled
        self.assertEqual(self.r(0xC0), 0x04)       # SYSMGNTC
        self.assertEqual(self.r(0xCC), 0x70)       # SUSRSMC1
        self.assertEqual(self.r(0xCE), 0x3F)       # SMOUTC
        self.assertEqual(self.r(0x90), 0x00)       # PARE
        self.assertEqual(self.r(0x9C, 2), 0x0000)  # IOCA

    def test_03_com_register(self):
        self.w(0x04, 0xFFFF, 2)
        self.assertEqual(self.r(0x04, 2), 0x000F)  # bit 3 SCE R/W, bits 2:0 read 1 [D]
        self.w(0x04, 0x0000, 2)
        self.assertEqual(self.r(0x04, 2), 0x0007)

    def test_04_pirq_routing_mask(self):
        self.w(0x60, 0xFF)
        self.assertEqual(self.r(0x60), 0x8F)       # bits 6:4 reserved [D]
        self.w(0x60, 0x0B)
        self.assertEqual(self.r(0x60), 0x0B)       # IRQ11, enabled
        self.w(0x60, 0x80)
        self.w(0x70, 0xFF)
        self.assertEqual(self.r(0x70), 0xCF)       # MIRQRC: bit 6 share [D]
        self.w(0x70, 0x80)

    def test_05_mstat_is_read_only(self):
        before = self.r(0x6A)
        self.w(0x6A, 0xFF ^ before)
        self.assertEqual(self.r(0x6A), before)

    def test_06_mdmarc_mask(self):
        self.w(0x76, 0xFF)
        self.assertEqual(self.r(0x76), 0x87)       # [D]
        self.w(0x76, 0x04)

    def test_07_bios_and_pci_forwarding_registers(self):
        for reg, value in ((0x49, 0x7F), (0x4E, 0xFC), (0x92, 0xE8),
                           (0x93, 0x15), (0x9C, 0x2F), (0x9D, 0x00)):
            old = self.r(reg)
            self.w(reg, value)
            self.assertEqual(self.r(reg), value, hex(reg))
            self.w(reg, old)
        # FDCE (4Fh): bit 2 is not defined [D], so it reads back 0.
        old = self.r(0x4F)
        self.w(0x4F, 0xFF)
        self.assertEqual(self.r(0x4F), 0xFB)
        self.w(0x4F, old)

    def test_07b_lower_bios_decode_follows_biose(self):
        # BIOSE (4Eh) bits 5:4 claim 0E0000h-0E3FFFh and bit 6 claims
        # 0E4000h-0EFFFFh [D 3.2.10]; a cycle nothing claims reads as FFh. The
        # BIOS enables them for its POST code and clears them again at the end
        # of POST, after which the E segment reads FFh [M]. At reset the flash
        # window shows page 00, whose E segment holds the NM2093 VBIOS.
        def e(addr):
            return bytes.fromhex(self.m.req("memr %d 4" % addr)["data"])

        old = self.r(0x4E)
        try:
            self.w(0x4E, 0x08)
            self.assertEqual(e(0xE0000), b"\xff" * 4)
            self.assertEqual(e(0xE4000), b"\xff" * 4)
            self.w(0x4E, 0x78)
            self.assertNotEqual(e(0xE0000), b"\xff" * 4)
            self.assertNotEqual(e(0xE4000), b"\xff" * 4)
            self.w(0x4E, 0x40)   # bit 6 alone: E4000 only
            self.assertEqual(e(0xE0000), b"\xff" * 4)
            self.assertNotEqual(e(0xE4000), b"\xff" * 4)
            self.w(0x4E, 0x20)   # bit 5 without bit 4: no chip select
            self.assertEqual(e(0xE0000), b"\xff" * 4)
            self.w(0x4E, 0x38)
            self.assertNotEqual(e(0xE0000), b"\xff" * 4)
            self.assertEqual(e(0xE4000), b"\xff" * 4)
            self.assertNotEqual(e(0xF0000), b"\xff" * 4)   # the top 64K stays selected
        finally:
            self.w(0x4E, old)

    def test_08_status_registers_are_write_zero_to_clear(self):
        # SYSSMIS (C6h) and GSMIS (C8h) are W0C [D]: with nothing pending,
        # writing 1s cannot set a bit.
        for reg in (0xC6, 0xC8):
            self.w(reg, 0xFF)
            self.assertEqual(self.r(reg), 0x00, hex(reg))

    def test_09_smi_enable_registers_store(self):
        for reg in (0xC1, 0xC2, 0xC3):
            self.w(reg, 0x55)
            self.assertNotEqual(self.r(reg), 0xFF, hex(reg))
            self.w(reg, 0x00)

    def test_10_smout_register(self):
        self.w(0xCE, 0x36)                          # the BIOS bit-bangs 3F/37/36 [B]
        self.assertEqual(self.r(0xCE), 0x36)
        self.w(0xCE, 0x3F)

    def test_11_idetim_places_the_one_ide_channel(self):
        # IDETIM bit 15 enables decode, bit 14 picks 170h/376h over 1F0h/3F6h [D].
        # No drive is fitted, so only "decoded or floating (FFh)" is checked.
        def floating(port):
            return self.m.inb(port) == 0xFF
        try:
            self.assertTrue(floating(0x1F7) and floating(0x177), "decoded at reset")
            self.w(0x6C, 0x8000, 2)
            self.assertFalse(floating(0x1F7), "primary not decoded")
            self.assertFalse(floating(0x3F6), "primary control block not decoded")
            self.assertTrue(floating(0x177), "secondary decoded as well")
            self.w(0x6C, 0xC000, 2)
            self.assertFalse(floating(0x177), "secondary not decoded")
            self.assertFalse(floating(0x376), "secondary control block not decoded")
            self.assertTrue(floating(0x1F7), "primary still decoded")
            self.w(0x6C, 0x4000, 2)
            self.assertTrue(floating(0x1F7) and floating(0x177), "decoded with bit 15 clear")
        finally:
            self.w(0x6C, 0x0000, 2)


@needs_machine
class Pc87338(MachineCase):
    """NS PC87338 Super I/O at 2Eh (INDEX) / 2Fh (DATA) [D]."""

    INDEX, DATA = 0x2E, 0x2F

    def rd(self, reg):
        self.m.outb(self.INDEX, reg)
        return self.m.inb(self.DATA)

    def wr(self, reg, value):
        # The PC87338 wants every DATA write twice in a row [D 2.2.2].
        self.m.outb(self.INDEX, reg)
        self.m.outb(self.DATA, value)
        self.m.outb(self.DATA, value)

    def test_00_index_signature(self):
        # First two INDEX reads after reset: 88h then 00h [D 2.2.5].
        self.assertEqual(self.m.inb(self.INDEX), 0x88)
        self.assertEqual(self.m.inb(self.INDEX), 0x00)

    def test_01_index_reads_back(self):
        self.m.outb(self.INDEX, 0x42)
        self.assertEqual(self.m.inb(self.INDEX), 0x42)  # full 8-bit index

    def test_02_reset_values(self):
        self.assertEqual(self.rd(0x08), 0xB0)      # SID [D]
        self.assertEqual(self.rd(0x00), 0x00)      # FER: every function off [D]
        self.assertEqual(self.rd(0x01), 0x10)      # FAR
        self.assertEqual(self.rd(0x03), 0x01)      # FCR
        self.assertEqual(self.rd(0x09), 0xC0)      # ASC
        self.assertEqual(self.rd(0x41), 0x30)      # PNP2: FDC DMA 011
        self.assertEqual(self.rd(0x1B) & 0x08, 0)  # legacy mode
        self.assertEqual(self.rd(0x1C), 0x00)
        self.assertEqual(self.rd(0x4A), 0x2E)      # SBAL for the 2Eh strap [D]
        self.assertEqual(self.rd(0x4B), 0x00)

    def test_03_sid_is_read_only(self):
        self.wr(0x08, 0x00)
        self.assertEqual(self.rd(0x08), 0xB0)

    def test_04_single_data_write_is_ignored(self):
        self.m.outb(self.INDEX, 0x42)
        self.m.outb(self.DATA, 0x5A)                # only one write
        self.m.outb(self.INDEX, 0x42)
        self.assertNotEqual(self.m.inb(self.DATA), 0x5A)
        self.wr(0x42, 0x00)

    def test_05_pnp_registers_store(self):
        for reg, value in ((0x42, 0xEF), (0x43, 0x00), (0x44, 0xFE), (0x45, 0x00),
                           (0x46, 0xBE), (0x47, 0x00), (0x1C, 0x43)):
            self.wr(reg, value)
            self.assertEqual(self.rd(reg), value, hex(reg))
        for reg in (0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x1C):
            self.wr(reg, 0x00)

    def test_06_registers_above_52h_do_not_exist(self):
        self.wr(0x60, 0xA5)
        self.assertNotEqual(self.rd(0x60), 0xA5)

    def test_07_clk_valid_follows_enable(self):
        self.wr(0x51, 0x00)
        self.assertEqual(self.rd(0x51) & 0x08, 0x00)
        self.wr(0x51, 0x04)                         # multiplier enable
        self.assertEqual(self.rd(0x51) & 0x0C, 0x0C)
        self.wr(0x51, 0x00)

    def test_08_pnp_mode_places_uarts_and_lpt(self):
        # The sequence the 380D BIOS uses [B]: LPT 3BCh (A9:A2 = EFh), SCC2 2F8h
        # (BEh); here also SCC1 3F8h (FEh); IRQs in PNP0/PNP1; PnP mode on.
        self.wr(0x42, 0xEF)
        self.wr(0x43, 0x00)
        self.wr(0x44, 0xFE)
        self.wr(0x45, 0x00)
        self.wr(0x46, 0xBE)
        self.wr(0x47, 0x00)
        self.wr(0x1C, 0x34)                         # SCC2 IRQ3, SCC1 IRQ4
        self.wr(0x1B, 0x78)                         # PnP mode, LPT IRQ7
        self.wr(0x00, 0x07)                         # LPT, SCC1, SCC2 on
        # 16550 scratch register (base + 7) proves each UART answers there.
        for base in (0x3F8, 0x2F8):
            self.m.outb(base + 7, 0xA5)
            self.assertEqual(self.m.inb(base + 7), 0xA5, hex(base))
            self.m.outb(base + 7, 0x5A)
            self.assertEqual(self.m.inb(base + 7), 0x5A, hex(base))
        # LPT data latch at 3BCh.
        self.m.outb(0x3BC, 0x96)
        self.assertEqual(self.m.inb(0x3BC), 0x96)

    def test_09_disabling_a_function_removes_it(self):
        self.wr(0x00, 0x03)                         # LPT + SCC1 only, SCC2 off
        self.m.outb(0x2F8 + 7, 0x33)
        self.assertEqual(self.m.inb(0x2F8 + 7), 0xFF)
        self.m.outb(0x3F8 + 7, 0x44)
        self.assertEqual(self.m.inb(0x3F8 + 7), 0x44)

    def test_10_lock_bit_stops_further_writes(self):
        # PTR bit 6 locks the configuration registers until reset [D]. Keep
        # this last: it cannot be undone without a reset.
        self.wr(0x43, 0x00)
        self.wr(0x02, 0x40)
        self.wr(0x43, 0x01)
        self.assertEqual(self.rd(0x43), 0x00)


@needs_machine
class ThinkPadFn(unittest.TestCase):
    """Exercise the embedded controller without a guest disk or an APM driver."""

    def setUp(self):
        self.m = Machine(fn_keys=True)
        self.addCleanup(self.m.close)
        # Let POST initialize the keyboard. Disable SRBTN# SMIs so the BIOS
        # cannot consume events while we inspect the EC mailbox.
        self.m.req("step 500")
        self.m.cfg_w(1, 0xC2, 0)
        self.m.cfg_w(1, 0x92, 0x15E0, 2)
        self.m.cfg_w(1, 0x9A, 15)
        self.m.cfg_w(1, 0x90, 1)

    def test_screen_off(self):
        m = self.m
        m.req("key down 347 61")  # Left Win + F3
        m.req("step 10")
        self.assertEqual(m.inb(0x15E8), 0x81)
        self.assertEqual(m.inb(0x15E9), 0x32)
        m.req("key down 61")      # Host repeat
        m.req("key up 61")
        m.req("key down 1")       # Esc while Fn is still held
        m.req("key up 1 347")
        m.req("step 10")
        self.assertEqual(m.inb(0x15E8), 0)
        m.req("key down 1")
        m.req("key up 1")
        m.req("step 10")
        self.assertEqual(m.inb(0x15E9), 0x20)

    def test_suspend_wake(self):
        m = self.m
        m.req("key down 347 62")  # Left Win + F4
        m.req("step 10")
        self.assertEqual(m.inb(0x15E9), 0x33)
        m.cfg_w(1, 0xCC, 0xFA)    # Suspend to DRAM as the SMM handler does
        m.req("step 10")
        m.req("key up 62 347")
        m.req("key down 1")
        m.req("key up 1")
        m.req("step 10")
        # PCI reset on resume clears this scratch marker in PCSC enable.
        self.assertEqual(m.cfg(1, 0x90), 1)
        m.req("key down 348")     # Right Win alone
        m.req("key up 348")
        m.req("step 10")
        self.assertNotEqual(m.cfg(1, 0x90), 1)


@needs_machine
class TrackPointLine(unittest.TestCase):
    """TW1: the TrackPoint shares the AUX channel with the selected mouse.

    The BIOS connects it with MPIIX SMOUT (CEh) bit 1 and clears the bit when
    the saved ThinkPad Features setting disables it [B: E000:3BA6]. Measured on
    the 380D: connected, E1h answers FA 01 06, E2h 7Fh answers FA FA AA 00 and the
    wheel sequence leaves the ID at 00; disconnected, the channel is a plain
    mouse that rejects E1h/E2h [M: private/380d-caps/tpmouse-setup{1,3}.txt].
    The controller is driven 100 ms after power-on, before the BIOS has started
    talking to it, with both IRQs masked so nothing else consumes the replies.
    """

    @staticmethod
    def put(m, port, value):
        m.outb(port, value)
        m.req("step 2")  # the controller needs time to take each byte

    def start(self, mouse):
        m = Machine(mouse=mouse)
        self.addCleanup(m.close)
        m.req("step 100")
        while m.inb(0x64) & 1:
            m.inb(0x60)
        self.put(m, 0x64, 0xA8)  # enable the AUX port
        self.put(m, 0x64, 0x60)
        self.put(m, 0x60, 0x44)  # no IRQ1/IRQ12, both clocks on
        return m

    def aux(self, m, *cmd):
        """Send each byte to the mouse, collecting every reply byte."""
        out = []
        for c in cmd:
            self.put(m, 0x64, 0xD4)
            self.put(m, 0x60, c)
            m.req("step 10")
            while m.inb(0x64) & 1:
                out.append(m.inb(0x60))
                m.req("step 2")
        return out

    def test_connected_answers_trackpoint_commands(self):
        for mouse in ("trackpoint", "ps2"):
            with self.subTest(mouse=mouse):
                m = self.start(mouse)
                self.assertEqual(self.aux(m, 0xE1), [0xFA, 0x01, 0x06])
                self.assertEqual(self.aux(m, 0xE2, 0x7F), [0xFA, 0xFA, 0xAA, 0x00])
                self.assertEqual(self.aux(m, 0xE2, 0x80, 0x4A), [0xFA, 0xFA, 0xFA, 0x00])

    def test_smm_suspend_command_is_acknowledged(self):
        # TW2: the SMM suspend code sends E2 41 and gives up on the whole mouse
        # restore if it is not acknowledged, leaving the AUX port disabled [B: A000:3850].
        for mouse in ("trackpoint", "ps2"):
            with self.subTest(mouse=mouse):
                m = self.start(mouse)
                self.assertEqual(self.aux(m, 0xE2, 0x41), [0xFA, 0xFA])

    def test_trackpoint_has_no_wheel_id(self):
        m = self.start("trackpoint")
        self.aux(m, 0xF3, 0xC8, 0xF3, 0x64, 0xF3, 0x50)
        self.assertEqual(self.aux(m, 0xF2), [0xFA, 0x00])

    def test_disconnected_is_a_plain_mouse(self):
        for mouse in ("trackpoint", "ps2"):
            with self.subTest(mouse=mouse):
                m = self.start(mouse)
                m.cfg_w(1, 0xCE, 0x3D)  # bit 1 clear
                self.assertEqual(self.aux(m, 0xE1), [0xFE])
                self.assertEqual(self.aux(m, 0xE2), [0xFE])
                self.assertEqual(self.aux(m, 0xF2), [0xFA, 0x00])
                m.cfg_w(1, 0xCE, 0x3F)  # reconnect
                self.assertEqual(self.aux(m, 0xE1), [0xFA, 0x01, 0x06])

    def packets(self, m):
        self.assertEqual(self.aux(m, 0xF4), [0xFA])
        m.req("mouse 5 0 0")
        m.req("step 50")
        out = []
        while m.inb(0x64) & 1:
            out.append(m.inb(0x60))
            m.req("step 2")
        return out

    def test_selected_mouse_drives_the_cursor_only_while_connected(self):
        m = self.start("trackpoint")
        pkt = self.packets(m)
        self.assertEqual(len(pkt) % 3, 0)
        self.assertGreaterEqual(len(pkt), 3)
        self.assertGreater(pkt[1], 0)  # scaled by the mouse resolution
        m = self.start("trackpoint")
        m.cfg_w(1, 0xCE, 0x3D)  # the selected TrackPoint is now disconnected
        self.assertEqual(self.packets(m), [])


@needs_machine
class VitalProductData(unittest.TestCase):
    """TW4: a new VM gets its own serial numbers in the flash's VPD record.

    ThinkPad Features reads the type-model and the two serial numbers from
    F000:FFB6 through SMAPI [B]. The update image has spaces there, so every
    VM would show blanks. A VM with no flash file yet gets 7-character unit
    and 11-character board serials in the formats of a real 380D and the
    type-model 26353AU [M], with the record checksum fixed; the flash file
    keeps them afterwards.
    """

    @staticmethod
    def vpd(m):
        m.req("step 300")  # POST has copied the flash segment to F000 by then
        return bytes.fromhex(m.req("memr %d 48" % 0xFFFA0)["data"])

    def test_formats_and_checksum(self):
        m = Machine()
        self.addCleanup(m.close)
        rec = self.vpd(m)
        self.assertEqual(rec[0x02:0x0D], b"VPD0RESERVE")
        self.assertEqual(rec[0x0D:0x15], b"I1ET49WW")
        unit, board, model = rec[0x16:0x1D], rec[0x1D:0x28], rec[0x28:0x2F]
        self.assertRegex(unit.decode(), r"^[0-9]{2}[A-Z]{2}[0-9]{3}$")
        self.assertRegex(board.decode(), r"^[0-9][A-Z]{4}[0-9]{4}[A-Z]{2}$")
        self.assertEqual(model, b"26353AU")
        self.assertEqual(sum(rec[0x0D:0x30]) & 0xFF, 0)

    def test_380ed_model_at_166mhz(self):
        m = Machine(cpu_speed=166666666)
        self.addCleanup(m.close)
        rec = self.vpd(m)
        self.assertEqual(rec[0x02:0x0D], b"VPD0RESERVE")
        self.assertEqual(rec[0x0D:0x15], b"I1ET49WW")
        unit, board, model = rec[0x16:0x1D], rec[0x1D:0x28], rec[0x28:0x2F]
        self.assertRegex(unit.decode(), r"^[0-9]{2}[A-Z]{2}[0-9]{3}$")
        self.assertRegex(board.decode(), r"^[0-9][A-Z]{4}[0-9]{4}[A-Z]{2}$")
        self.assertEqual(model, b"26356AU")
        self.assertEqual(sum(rec[0x0D:0x30]) & 0xFF, 0)

    def test_each_vm_has_its_own_numbers(self):
        seen = set()
        for _ in range(3):
            m = Machine()
            try:
                seen.add(self.vpd(m)[0x16:0x28])
            finally:
                m.close()
        self.assertGreater(len(seen), 1)

    def test_numbers_persist_in_the_flash_file(self):
        m = Machine()
        first = self.vpd(m)
        m.f.write(b"quit\n")
        m.proc.wait(timeout=30)
        m.f.close()
        m.sock.close()
        self.assertTrue(os.path.isfile(os.path.join(m.dir, "nvr", "tp380d.bin")))
        again = Machine(reuse=m.dir)
        self.addCleanup(again.close)
        self.assertEqual(self.vpd(again)[0x16:0x28], first[0x16:0x28])


@needs_machine
class EnhancedPortReplicator(unittest.TestCase):
    """G2: the docked 380D has the replicator's TI PCI1131 at 00:07.0/.1 [B] and keeps all else.

    The option is read at power-on, defaults off and is independent of the Win-as-Fn option.
    Both runs are held before POST, so the values are the models' reset values.
    """

    TI = 0x104C
    PD = 0x1013

    def ids(self, m, dev, func=0):
        return m.cfg(dev, 0, 2) if m.present(dev, func) else None

    def test_undocked_has_no_dock_controller(self):
        m = Machine()
        self.addCleanup(m.close)
        self.assertFalse(m.present(7, 0))
        self.assertFalse(m.present(7, 1))
        self.assertEqual(self.ids(m, 0x13), self.PD)

    def test_docked_adds_two_functions_and_keeps_the_internal_controller(self):
        m = Machine(epr=True)
        self.addCleanup(m.close)
        self.assertEqual(self.ids(m, 7, 0), self.TI)
        self.assertEqual(self.ids(m, 7, 1), self.TI)
        self.assertEqual(m.cfg(7, 2, 2), 0xAC15)  # PCI1131
        self.assertEqual(self.ids(m, 0x13), self.PD)
        # The PCI core routes any function to the slot's card; function 2 reads as empty.
        self.assertEqual(m.req("pcir 0 7 2 0 2")["data"], "ffff")
        # Everything else on bus 0 is as undocked.
        for dev in (0, 1, 3):
            self.assertTrue(m.present(dev, 0))

    def test_dock_is_independent_of_win_as_fn(self):
        for fn in (False, True):
            m = Machine(epr=True, fn_keys=fn)
            try:
                self.assertTrue(m.present(7, 0))
                m.req("step 500")
                m.cfg_w(1, 0xC2, 0)
                m.cfg_w(1, 0x92, 0x15E0, 2)
                m.cfg_w(1, 0x9A, 15)
                m.cfg_w(1, 0x90, 1)
                m.req("key down 347 61")  # Left Win + F3
                m.req("step 10")
                self.assertEqual(m.inb(0x15E8), 0x81 if fn else 0)
            finally:
                m.close()

    def test_sockets_c_and_d_exist_only_when_docked(self):
        m = Machine()
        self.addCleanup(m.close)
        with self.assertRaises(RuntimeError):
            m.req("pccard c eject")
        d = Machine(epr=True)
        self.addCleanup(d.close)
        d.req("pccard c eject")
        d.req("pccard d eject")
        with self.assertRaises(RuntimeError):
            d.req("pccard e eject")

    def test_nvr_survives_a_dock_cycle(self):
        """Undocked -> docked -> undocked from one VM directory keeps the flash (VPD) and the CMOS file."""
        def vpd(m):
            m.req("step 300")
            return bytes.fromhex(m.req("memr %d 48" % 0xFFFA0)["data"])[0x16:0x28]

        def power_off(m):
            m.f.write(b"quit\n")
            m.proc.wait(timeout=30)
            m.f.close()
            m.sock.close()

        cfg = None
        m = Machine()
        first = vpd(m)
        power_off(m)
        cfg = os.path.join(m.dir, "86box.cfg")
        with open(cfg) as f:
            base = f.read()
        try:
            for docked in (True, False):
                with open(cfg, "w") as f:
                    f.write(base + ("\n[IBM ThinkPad 380D]\nepr = 1\n" if docked else ""))
                m = Machine(reuse=m.dir)
                self.assertEqual(m.present(7, 0), docked)
                self.assertEqual(vpd(m), first)
                power_off(m)
        finally:
            shutil.rmtree(m.dir, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
