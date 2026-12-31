# SPDX-License-Identifier: BSD-3-Clause
"""Untimed evaluator of the measured ST18 diagnostic subset.

The arithmetic view includes measured signed 16.16 A-feedback additions.
Pipeline timing, circular/external memory, real-time interrupts and audio
remain outside this diagnostic evaluator.
It evaluates only operations exercised by the independent native diagnostics. Unknown
instructions/fields stop evaluation. No original program is modified.
"""
from pathlib import Path
import argparse
import json
import struct
import sys
BIT_SOURCES = (5, 4, 7, 6, 1, 0, 3, 2)

def unwire(value):
    return sum(((value >> source & 1) << dest for dest, source in enumerate(BIT_SOURCES)))

def sign16(value):
    return value - 65536 if value & 0x8000 else value

class Unsupported(Exception):
    pass

class ObservedSubset:

    def __init__(self, packet, data=0, command=0, inactive_sources=0):
        if len(packet) < 8 or (len(packet) - 4) % 4:
            raise ValueError('invalid packet length')
        if sum(packet[:-4]) & 65535 != int.from_bytes(packet[-4:-2], 'little'):
            raise ValueError('encoded-byte checksum mismatch')
        self.code = packet[:-4]
        self.pc = 0
        self.a = self.b = self.d = self.t = None
        self.a_full = None
        self.alu_full = None
        self.e1 = None
        self.bsc = None
        self.m = self.n = None
        self.mul_control = self.mul_control_known = self.mul_delay = 0
        self.mul_pipeline_ready = False
        self.mul_history = [None, None]
        self.fifo = []
        self.x0 = self.y0 = None
        self.xram = [None] * 192
        self.yram = [None] * 128
        self.sat = False
        self.ccr = 0
        self.ccr_known = 0
        self.data = data
        self.command = command
        self.output = None
        self.writes = []
        self.irq_mask = 0
        self.irq_mask_known = 0
        self.irq_enabled = False
        self.return_pc = None
        self.irq_vector = None
        self.inactive_sources = inactive_sources
        self.masked_command = False
        self.masked_read = False
        self.command_tail_steps = 0

    def fail(self, word, reason):
        raise Unsupported(f'PC={self.pc:03x}, instruction={word:08x}: {reason}')

    def left(self, source, word):
        if source == 0:
            return self.read_ram(self.xram, self.x0, word)
        if source == 2:
            return self.read_ram(self.yram, self.y0, word)
        if source == 4:
            if self.t is None:
                self.fail(word, 'uninitialized T register')
            return self.t
        if source == 5 and self.e1 == 0x808:
            return self.data | self.command << 8
        self.fail(word, f'unimplemented L source {source}')

    def read_ram(self, ram, address, word):
        if address is None or not 0 <= address < len(ram):
            self.fail(word, 'uninitialized/out-of-range data RAM address')
        if ram[address] is None:
            self.fail(word, 'uninitialized data RAM')
        return ram[address]

    def write_ram(self, ram, address, value, word):
        if address is None or not 0 <= address < len(ram):
            self.fail(word, 'uninitialized/out-of-range data RAM address')
        ram[address] = value & 65535

    def postmodify(self, address, code, used, size, word):
        if code == 0:
            return address
        if code not in (1, 3) or not used or address is None:
            self.fail(word, 'unimplemented pointer modification')
        value = address + (1 if code == 1 else -1)
        if not 0 <= value < size:
            self.fail(word, 'data RAM pointer boundary behavior is not modeled')
        return value

    def push_fifo(self, value, word):
        if len(self.fifo) >= 4:
            self.fail(word, 'FIFO overflow is not modeled')
        # This is a conservative observation boundary, not a hardware latency:
        # native value-transfer probes separate pushes and reads by eight NOPs.
        self.fifo.append((value, 9))

    def pop_fifo(self, word):
        if not self.fifo:
            self.fail(word, 'FIFO underflow/stale output is not modeled')
        if any(delay for value, delay in self.fifo):
            self.fail(word, 'FIFO pipeline separation is outside measured scope')
        return self.fifo.pop(0)[0]

    def load_multiplier(self, register, value, measured_replacement=False):
        if self.return_pc is not None:
            if not self.mul_control_known & 1:
                value = None
            elif not self.mul_control & 1:
                return
        if (not measured_replacement or value is None or self.return_pc is not None or self.bsc != 0):
            self.mul_pipeline_ready = False
        setattr(self, register, value)
        # Initial/control and other load forms retain the stable-value boundary.
        self.mul_delay = 9

    def product(self, word):
        if self.m is None or self.n is None or self.mul_control_known != 0x3f:
            self.fail(word, 'uninitialized multiplier input/control fields')
        if self.mul_control & 0x24:
            self.fail(word, 'unmeasured multiplier control combination')
        m, n = self.m, self.n
        if self.mul_delay:
            if (not self.mul_pipeline_ready or self.mul_history[1] is None or
                    self.return_pc is not None or self.bsc != 0 or word not in (0x04a90000, 0x74a90000)):
                self.fail(word, 'multiplier pipeline separation is outside measured scope')
            m, n = self.mul_history[1]
        if self.bsc is None:
            self.fail(word, 'uninitialized shift control')
        # Measured settled product transfers preserve BSC without applying it.
        m = sign16(m) if self.mul_control & 0x10 else m
        n = sign16(n) if self.mul_control & 8 else n
        value = m * n
        if self.mul_control & 2:
            value += 0x4000
        if self.mul_control & 0x18 == 0x18:
            value = min(value * 2, 0x7fffffff)
        return value & 0xffffffff

    def transfer_product(self, word):
        value = self.product(word)
        result = self.alu(20, value >> 16, 0, word)
        # Like the measured ADDS/SUBS results, Z sees intermediate low bits.
        self.ccr = self.ccr & ~0x0800 | (0x0800 if value == 0 else 0)
        if self.mul_delay:
            self.ccr_known &= 0x5280  # Short-delay product flags were not sampled.
        return result

    def legacy_status(self, word):
        if self.ccr_known & 0xff80 != 0xff80:
            self.fail(word, 'uninitialized status flags')
        if any(delay for value, delay in self.fifo):
            self.fail(word, 'FIFO status pipeline is outside measured scope')
        return (self.ccr | (0x40 if not self.fifo else 0) |
                (0x20 if self.sat else 0) | 8 | int(self.irq_enabled))

    def flags(self, result, raw, overflow, carry=0):
        """Update sampled real-mode flags; retain MOVF, AOVF and OVFM state."""
        self.ccr &= 0x5380
        self.ccr_known = self.ccr_known & 0x5380 | 0xac00
        if result & 0x8000:
            self.ccr |= 0x8000
        if result == 0:
            self.ccr |= 0x0800
        if carry:
            self.ccr |= 0x2000
        if overflow:
            self.ccr |= 0x0600
            self.ccr_known |= 0x0200
        if (raw >> 14 ^ raw >> 15) & 1:
            self.ccr |= 0x0100
            self.ccr_known |= 0x0100

    def alu(self, code, left, right, word):
        carry = 0
        scaled_result = None
        self.alu_full = None
        if code == 0:
            return None
        if code == 9:
            self.ccr = left & 0xff80
            self.ccr_known = 0xff80
            return None
        if code in (1, 29):
            if self.bsc is None:
                self.fail(word, 'uninitialized shift control')
            shifted = (sign16(left) << 16) >> self.bsc
            right_full = sign16(right) << 16
            if word & 0x00400000:
                right_full = self.a_full - 0x100000000 if self.a_full & 0x80000000 else self.a_full
            if code == 1:
                scaled_result = right_full + shifted
                carry = (right_full & 0xffffffff) + (shifted & 0xffffffff) > 0xffffffff
            else:
                scaled_result = right_full - shifted
                carry = (right << 16) >= (shifted & 0xffffffff)
            raw = scaled_result >> 16
            if code == 1 and word & 0x00400000:
                saved = scaled_result
                if self.sat:
                    saved = max(-0x80000000, min(0x7fffffff, saved))
                self.alu_full = saved & 0xffffffff
            elif code == 1 and -0x80000000 <= scaled_result <= 0x7fffffff:
                self.alu_full = scaled_result & 0xffffffff
            elif word & 0x00400000:
                self.fail(word, 'accumulator feedback range is outside measured scope')
        elif code == 21:
            raw = sign16(right)
        elif code == 20:
            raw = sign16(left)
        elif code == 28:
            raw = -1
        elif code == 19:
            raw = 0
        elif code == 2:
            raw = sign16(left) + sign16(right)
            carry = left + right > 65535
        elif code == 4:
            raw = sign16(left) - sign16(right)
            carry = left >= right
        elif code == 6:
            raw = sign16(right) - sign16(left)
            carry = right >= left
        elif code == 12:
            raw = left ^ right
        elif code == 13:
            raw = left | right
        elif code == 14:
            raw = left & right
        elif code == 26:
            scaled_result = left << 8
            raw = scaled_result >> 16
        else:
            self.fail(word, f'unimplemented ALU code {code}')
        arithmetic = code in (1, 2, 4, 6, 29)
        overflow = arithmetic and (not -32768 <= raw <= 32767)
        result = raw & 65535
        if overflow and self.sat:
            result = 0x7fff if raw > 32767 else 0x8000
        self.flags(result, raw & 65535, overflow, carry)
        if scaled_result is not None:
            # The measured Z flag sees low intermediate bits that are not
            # visible on the 16-bit Z bus.
            self.ccr = self.ccr & ~0x0800 | (0x0800 if scaled_result == 0 else 0)
        if code == 19:
            self.ccr &= ~0x5100
            self.ccr_known |= 0x5100
        if code in (19, 21):
            self.alu_full = result << 16
        self.d = result
        return result

    def z(self, source, word):
        """Return a visible Z value; sampled CCR low bits stay 7Fh even with data."""
        if source == 1:
            return self.pop_fifo(word)
        values = {0: self.d, 2: self.a, 3: self.b, 4: self.t}
        if source in values:
            if values[source] is None:
                self.fail(word, 'uninitialized Z source')
            return values[source]
        if source == 5:
            if self.ccr_known & 0xff80 != 0xff80:
                self.fail(word, 'uninitialized CCR fields')
            return self.ccr | 0x7f
        self.fail(word, f'unimplemented Z source {source}')

    def out(self, value):
        self.output = value & 255
        self.writes.append(self.output)

    def measured_pending_return(self, pc, vector, allow_immediate=True):
        """Accept the measured straight-line return for one host source."""
        if self.irq_vector != vector:
            return False
        tail = [int.from_bytes(bytes(unwire(b) for b in self.code[offset:offset + 4]), 'little')
                for offset in range(pc * 4, min(len(self.code), (pc + 260) * 4), 4)]
        if tail and tail[0] == 0xa8080000:
            return allow_immediate
        index = 0
        while index < len(tail) and tail[index] == 0 and index < 256:
            index += 1
        if index >= len(tail) or tail[index] not in (0x04278000, 0x04398000):
            return False
        index += 1
        if index < len(tail) and tail[index] == 0x63808088:
            index += 1
            masked_source = 0x688e40ff if vector == 4 else 0x688e80ff
            if index < len(tail) and tail[index] in (0xeb620000, 0x688ec0ff, masked_source):
                index += 1
        return index < len(tail) and tail[index] == 0xa8080000

    def step(self):
        self.fifo = [(value, max(0, delay - 1)) for value, delay in self.fifo]
        self.mul_delay = max(0, self.mul_delay - 1)
        offset = self.pc * 4
        if offset + 4 > len(self.code):
            raise Unsupported(f'PC={self.pc:03x}: outside uploaded code')
        word = int.from_bytes(bytes((unwire(b) for b in self.code[offset:offset + 4])), 'little')
        next_pc = self.pc + 1
        # Sample the pair from before the preceding instruction at measured
        # foreground replacements; startup/control loads still settle first.
        self.mul_history[1] = self.mul_history[0]
        if (not self.mul_delay and self.m is not None and self.n is not None and
                self.mul_control_known == 0x3f and not self.mul_control & 0x24):
            self.mul_pipeline_ready = True
        if (self.return_pc is not None or (self.mul_delay and
                word not in (0x04000000, 0x04000800, 0x04a90000, 0x74a90000) and word >> 16 != 0x742b)):
            self.mul_pipeline_ready = False
        self.mul_history[0] = ((self.m, self.n) if self.mul_pipeline_ready and
                               self.m is not None and self.n is not None and self.bsc == 0 else None)
        if word >> 30 == 3:
            jdst = word >> 27 & 7
            kdst = word >> 24 & 7
            mode = word >> 22 & 3
            j = word >> 12 & 255
            k = word & 4095
            if mode not in (0, 1):
                self.fail(word, 'complex/double-precision mode')
            if word & 1 << 20:
                self.fail(word, 'ADOF mode')
            if jdst == 0 and j == 0x36 and (kdst == 5):
                self.e1 = k
            elif jdst == 2 and kdst == 0 and j < 128 and k < 128:
                self.y0, self.x0 = j, k
            elif jdst == 7 and kdst == 0 and j == 0 and k < 128:
                self.x0 = k
            elif jdst == 6 and kdst == 3 and j == 0 and k == 0:
                self.fifo.clear()
            elif jdst == 5 and kdst == 3 and (k == 0) and (j in (0x20, 0x30)):
                if j == 0x30:
                    if self.masked_command or (self.masked_read and self.irq_mask & 0x80):
                        self.fail(word, 'pending-event unmasking is not modeled')
                elif self.masked_command and (self.command_tail_steps < 2 or self.pc < 2 or not self.measured_pending_return(self.pc - 2, 5, False)):
                    self.fail(word, 'pending-command disable outside measured vector-5 return sequence')
                self.irq_enabled = j == 0x30
            else:
                self.fail(word, 'unimplemented initialization target')
            self.sat = bool(word & 1 << 21)
        elif word >> 27 == 14:
            source = word >> 24 & 7
            code = word >> 17 & 31
            if word & 0x00400000:
                if word != 0x74430000:
                    self.fail(word, 'accumulator ALU input selection')
                if self.a_full is None:
                    self.fail(word, 'uninitialized or unmeasured accumulator precision')
            if word & 0x00800000:
                if code != 20:
                    self.fail(word, 'unimplemented product ALU operation')
                if self.bsc not in (None, 0) and word != 0x74a90000:
                    self.fail(word, 'unmeasured BSC product-transfer fields')
                value = self.transfer_product(word)
            else:
                left = 0 if code in (19, 21, 28) else self.left(source, word)
                value = self.alu(code, left, word & 65535, word)
            if value is not None:
                if word & 1 << 16:
                    self.a = value
                    self.a_full = self.alu_full
                else:
                    self.push_fifo(value, word)
            # The sampled OPIM forms clock both multiplier inputs. SL=1 and
            # other L sources have not isolated that side effect.
            observed = source == 4 and not word & 0x00c00000
            if observed:
                self.load_multiplier('m', self.t, word >> 16 == 0x742b)
                self.load_multiplier('n', word & 65535, word >> 16 == 0x742b)
            else:
                self.m = self.n = None
                self.mul_pipeline_ready = False
        elif word == 0x04a90000:
            self.a = self.transfer_product(word)
            self.a_full = None
        elif word >> 30 == 0:
            code = word >> 17 & 31
            source = word >> 24 & 7
            rsrc = word >> 27 & 3
            if word & 0x00c00000 or word & 0x00000300:
                self.fail(word, 'unimplemented ALU input or pointer update')
            ldm = bool(word & 0x800)
            ldn = bool(word & 0x400)
            if rsrc and (rsrc != 2 or code != 0 or ldm or ldn):
                self.fail(word, 'unimplemented right-bus selection')
            zdst = word >> 1 & 7
            zt = bool(word & 1)
            zvalue = self.z(word >> 12 & 7, word) if zdst or zt else None
            needs_left = ldm or bool(word & 1 << 29) or code not in (0, 19, 28)
            left = self.left(source, word) if needs_left else 0
            read_x = (needs_left and source == 0) or ldn
            read_y = needs_left and source == 2
            right = self.read_ram(self.xram, self.x0, word) if ldn else None
            if (read_x and zdst == 6) or (read_y and zdst in (2, 3)):
                self.fail(word, 'simultaneous read/write of the same RAM is not modeled')
            if code not in (0, 9, 19, 20, 26, 28):
                self.fail(word, 'unimplemented indirect ALU operation')
            value = self.alu(code, left, 0, word)
            if value is not None:
                dest = word >> 15 & 3
                if dest == 2:
                    self.a = value
                    self.a_full = self.alu_full
                elif dest == 3:
                    self.b = value
                elif dest != 0:
                    self.fail(word, 'FIFO destination')
            if word & 1 << 29:
                self.t = left
            if ldm:
                self.load_multiplier('m', left, word == 0x04000800)
            if ldn:
                self.load_multiplier('n', right)
            elif rsrc:
                # These NOP/store forms were measured without reading P.
                self.m = self.n = None
                self.mul_pipeline_ready = False
            if zt:
                self.t = zvalue
            if zdst:
                if zdst == 6:
                    self.write_ram(self.xram, self.x0, zvalue, word)
                elif zdst == 2:
                    self.write_ram(self.yram, self.y0, zvalue, word)
                elif zdst == 5 and self.e1 == 0x808:
                    self.out(zvalue)
                else:
                    self.fail(word, 'unimplemented indirect store')
            self.x0 = self.postmodify(self.x0, word >> 4 & 3,
                                      read_x or zdst == 6, len(self.xram), word)
            self.y0 = self.postmodify(self.y0, word >> 6 & 3,
                                      read_y or zdst == 2, len(self.yram), word)
        elif word >> 29 == 2:
            source = word >> 24 & 7
            code = word >> 17 & 31
            address = word >> 4 & 4095
            if word & 0x18c0000f or code != 20 or not word & 1 << 16:
                self.fail(word, 'unimplemented direct calculation fields')
            if source not in (0, 2):
                self.fail(word, 'unimplemented direct calculation source')
            left = self.read_ram(self.xram if source == 0 else self.yram, address, word)
            self.a = self.alu(code, left, 0, word)
            self.a_full = self.alu_full
            # OPDI multiplier-input behavior has not been measured.
            self.m = self.n = None
            self.mul_pipeline_ready = False
        elif word == 0x63400001:
            self.t = self.legacy_status(word)
        elif word in (0x62820000, 0x63020000, 0x63820000):
            value = {0x62820000: self.a, 0x63020000: self.d, 0x63820000: self.b}[word]
            if value is None:
                self.fail(word, 'uninitialized shift-control source')
            self.bsc = value & 31
        elif word == 0x64c00001:
            if self.bsc is None:
                self.fail(word, 'uninitialized shift-control readback')
            self.t = 0xffe0 | self.bsc
        elif word >> 26 == 24:
            source = word >> 22 & 15
            address = word >> 4 & 4095
            dest = word >> 1 & 7
            if word & 0x003f0000 or word & 1:
                self.fail(word, 'extended transfer fields')
            if source not in (0, 10, 12, 14):
                self.fail(word, 'unimplemented direct transfer')
            if source == 0:
                if dest != 6 or self.x0 is None or not 0 <= self.x0 < 128:
                    self.fail(word, 'unmeasured X0 readback fields/range')
                value = 0xff00 | self.x0
            else:
                value = {10: self.a, 12: self.d, 14: self.b}[source]
            if value is None:
                self.fail(word, 'uninitialized direct-transfer source')
            if dest == 6:
                self.write_ram(self.xram, address, value, word)
            elif dest == 2:
                self.write_ram(self.yram, address, value, word)
            elif dest == 4 and address == 0x808:
                self.out(value)
            else:
                self.fail(word, 'unimplemented direct transfer destination')
        elif word >> 16 == 0x6821:
            mask = word & 255
            value = word >> 8 & 255
            if mask & 0x3f:
                self.mul_control = self.mul_control & ~mask | value & mask & 0x3f
                self.mul_control_known |= mask & 0x3f
                if mask & 0x1a:
                    self.mul_delay = 9
                    self.mul_pipeline_ready = False
            if mask & 0x40:
                self.fifo.clear()
            if mask & 0x80:
                self.sat = bool(value & 0x80)
        elif word >> 16 == 0x688e:
            if self.masked_command:
                measured_mask = self.irq_vector == 5 and word == 0x688ec0ff
                if word == 0x688e80ff and self.pc >= 2 and self.command_tail_steps >= 2:
                    measured_mask = self.measured_pending_return(self.pc - 2, 5, False)
                if not measured_mask:
                    self.fail(word, 'pending-command mask write outside measured vector-5 sequence')
            mask = word & 255
            value = word >> 8 & 255
            updated = self.irq_mask & ~mask | value & mask
            self.irq_mask = updated
            self.irq_mask_known |= mask
            self.irq_enabled = False
        elif word == 0x68830000:
            if self.masked_command and self.irq_mask & 0x40:
                if not self.measured_pending_return(next_pc, 5):
                    self.fail(word, 'pending-command enable outside measured vector-5 return sequence')
            if self.masked_read and self.irq_mask & 0x80:
                if not self.measured_pending_return(next_pc, 4):
                    self.fail(word, 'pending-read enable outside measured vector-4 return sequence')
            self.irq_enabled = True
        elif word == 0xa8080000:
            if self.return_pc is None:
                self.fail(word, 'RTI without a supported mailbox exchange')
            if self.masked_command and self.irq_enabled and self.irq_mask & 0x40:
                self.masked_command = False
                self.irq_vector = 4
                next_pc = 4
            elif self.masked_read and self.irq_enabled and self.irq_mask & 0x80:
                self.masked_read = False
                self.irq_vector = 5
                next_pc = 5
            else:
                next_pc = self.return_pc
                self.return_pc = None
                self.irq_vector = None
        elif word >> 29 == 4:
            if word & 0x1040003f:
                self.fail(word, 'return/stack/pointer branch fields')
            condition = word >> 23 & 15
            truth = word >> 27 & 1
            if condition == 0:
                test = True
            elif condition == 5:
                if not self.ccr_known & 0x8000:
                    self.fail(word, 'uninitialized SR flag')
                test = bool(self.ccr & 0x8000)
            elif condition == 8:
                if not self.ccr_known & 0x0800:
                    self.fail(word, 'uninitialized Z flag')
                test = bool(self.ccr & 0x0800)
            else:
                self.fail(word, f'unimplemented branch condition {condition}')
            if test == bool(truth):
                next_pc = word >> 6 & 65535
                if next_pc == self.pc:
                    return False
        else:
            self.fail(word, 'unassigned/extended instruction')
        if (self.masked_command and self.irq_vector == 5 and
                word != 0xa8080000 and next_pc == self.pc + 1):
            self.command_tail_steps = min(2, self.command_tail_steps + 1)
        else:
            self.command_tail_steps = 0
        self.pc = next_pc
        return True

    def run(self, limit=10000):
        """Stop at a stable diagnostic state without assigning elapsed clock time."""
        seen = set()
        for count in range(limit):
            if self.irq_enabled and self.irq_mask_known != 255:
                raise Unsupported('uninitialized interrupt-enable fields')
            if self.irq_enabled and self.irq_mask & ~(0xc0 | self.inactive_sources):
                raise Unsupported('enabled peripheral/external interrupt source is not modeled')
            if self.irq_enabled and self.mul_control & self.mul_control_known & 0x24:
                raise Unsupported('extended interrupt control fields are outside measured subset')
            state = (self.pc, self.a, self.a_full, self.b, self.d, self.t, self.e1, self.bsc, self.x0, self.y0,
                     self.m, self.n, self.mul_control, self.mul_control_known, self.mul_delay,
                     self.mul_pipeline_ready, tuple(self.mul_history),
                     tuple(self.xram), tuple(self.yram), tuple(self.fifo), self.sat, self.ccr, self.ccr_known,
                     self.output, self.irq_mask, self.irq_mask_known, self.irq_enabled, self.return_pc, self.irq_vector,
                     self.masked_command, self.masked_read, self.command_tail_steps)
            if state in seen:
                if self.return_pc is not None:
                    raise Unsupported('repeating state inside an interrupt handler')
                return count
            seen.add(state)
            if not self.step():
                if self.return_pc is not None:
                    raise Unsupported('stable branch inside an interrupt handler')
                return count + 1
        raise Unsupported('instruction limit exceeded')

    def host_exchange(self, data, command):
        """Evaluate one host exchange injected at a stable instruction boundary.

        Measured vector-4 and vector-5 return sequences settle one coalesced
        event for the other host source. Clock/ack latency, concurrent host
        writes and general nested interrupts remain outside this evaluator.
        """
        if self.return_pc is not None:
            raise Unsupported('nested host exchange')
        self.data = data
        self.command = command
        if self.irq_enabled and self.irq_mask & 0x40:
            self.return_pc = self.pc
            self.irq_vector = 4
            self.pc = 4
            self.run()
        else:
            self.masked_command = True

    def host_read(self):
        """Return the old output, then service its measured vector-5 event.

        Only a read of the host output register 80h has this effect. Timing,
        nested reads and foreground pending-read enables remain outside the subset.
        """
        if self.return_pc is not None:
            raise Unsupported('nested host read')
        if self.output is None:
            raise Unsupported('uninitialized output latch')
        value = self.output
        if self.irq_enabled and self.irq_mask & 0x80:
            self.return_pc = self.pc
            self.irq_vector = 5
            self.pc = 5
            self.run()
        else:
            self.masked_read = True
        return value

def check_equal(actual, expected, context):
    if actual != expected:
        raise AssertionError((context, actual, expected))


def compare_cases(programs, measured, inactive_sources=0):
    if len(programs) != len(measured):
        raise ValueError('program/observation count mismatch')
    result = []
    for program, reference in zip(programs, measured):
        check_equal(program['name'], reference['name'], 'program/observation name')
        cpu = ObservedSubset(bytes(program['packet']), inactive_sources=inactive_sources)
        try:
            cpu.run()
            if cpu.output is None:
                raise Unsupported('uninitialized output latch')
            check_equal(reference['reads'], [cpu.host_read() for _ in reference['reads']], program['name'])
            for row in reference.get('inputs', []):
                check_equal(row['before_run'], cpu.output, (program['name'], row))
                cpu = ObservedSubset(bytes(program['packet']), row['data'], row['command'], inactive_sources)
                cpu.run()
                check_equal(row['after_run'], cpu.output, (program['name'], row))
            for row in reference.get('commands', []):
                cpu.host_exchange(row['data'], row['command'])
                check_equal(row['reply'], cpu.host_read(), (program['name'], row))
            for row in reference.get('events', []):
                cpu.data = row['data']
                cpu.run()
                check_equal(row['after_data_write'], cpu.host_read(), (program['name'], row))
                cpu.host_exchange(row['data'], row['same_command'])
                check_equal(row['after_command_write'], cpu.host_read(), (program['name'], row))
                cpu.run()
                check_equal(row['reread'], cpu.host_read(), (program['name'], row))
            for row in reference.get('host_sequence', []):
                if row['kind'] == 'exchange':
                    cpu.host_exchange(row['data'], row['command'])
                elif row['kind'] == 'read':
                    check_equal(row['value'], cpu.host_read(), (program['name'], row))
                else:
                    raise ValueError('unsupported host sequence operation')
            result.append({'name': program['name'], 'status': 'matched'})
        except Unsupported as error:
            result.append({'name': program['name'], 'status': 'unsupported', 'reason': str(error)})
    return result

def compare_reference(path):
    fixture = json.loads(path.read_text(encoding='utf-8'))
    if fixture['format'] != 'ct1748-native-diagnostics-1':
        raise ValueError('unsupported fixture format')
    result = []
    for group in fixture['groups']:
        programs = []
        measured = []
        for case in group['cases']:
            raw = bytes((unwire(b) for word in case['words'] for b in int(word, 16).to_bytes(4, 'little')))
            if sum(raw) & 65535 != case['encoded_checksum']:
                raise ValueError('fixture word/checksum mismatch')
            packet = raw + struct.pack('<HH', case['encoded_checksum'], case['program_id'])
            programs.append({'name': case['name'], 'packet': packet})
            measured.append(case['observed'])
        result += compare_cases(programs, measured, group['inactive_interrupt_source_bits'])
    return result

def inspect_packet(path):
    cpu = ObservedSubset(path.read_bytes())
    try:
        cpu.run()
        return {'file': path.name, 'status': 'stable_subset_state', 'pc': cpu.pc, 'note': 'Untimed diagnostic subset only; not full program or upload success.'}
    except Unsupported as error:
        return {'file': path.name, 'status': 'unsupported', 'pc': cpu.pc, 'reason': str(error), 'writes_before_stop': cpu.writes[:32], 'note': 'An early mailbox write does not prove algorithm execution.'}
if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('fixtures', type=Path, nargs='*')
    parser.add_argument('--packet', type=Path, action='append', default=[], help='Inspect an external raw packet; unsupported instructions stop evaluation.')
    args = parser.parse_args()
    if not args.fixtures and (not args.packet):
        parser.error('supply a native fixture or --packet')
    results = []
    for path in args.fixtures:
        results += compare_reference(path)
    packets = [inspect_packet(path) for path in args.packet]
    matched = sum((r['status'] == 'matched' for r in results))
    print(json.dumps({'matched': matched, 'total': len(results), 'results': results, 'packets': packets}, indent=2))
    if matched != len(results):
        sys.exit(1)
