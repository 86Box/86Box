/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the 1991 HST model's signal processor.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// TMS320C25, the signal processor of the 1990-91 Couriers. TI SPRU014.
#pragma once
#include <array>
#include <cstdint>

namespace courier_board {

// Board: uint16_t in(unsigned port), void out(unsigned port, uint16_t), bool bio_low().
template <class Board> class C25 {
public:
    // The bits of IMR and IFR, in order of priority.
    enum Interrupt : uint16_t { INT0 = 1, INT1 = 2, INT2 = 4, TINT = 8, RINT = 16, XINT = 32 };
    enum Mapped : uint16_t { DRR, DXR, TIM, PRD, IMR, GREG };

    std::array<uint16_t, 0x10000> program{}, data{};
    // From here up the board decodes one RAM in both spaces. 0 is none.
    uint32_t shared_from = 0;
    // RAM of the board's own in the data addresses [ram_from, ram_to), which another processor
    // may share. With ram_program it answers the program addresses too, all of them.
    uint16_t *ram = nullptr;
    uint32_t ram_from = 0, ram_to = 0;
    uint16_t ram_mask = 0;
    bool ram_program = false;
    std::array<uint16_t, 8> ar{}, stack{}; // stack[0] is the top
    int32_t acc = 0, p = 0;
    uint16_t t = 0, pc = 0, dp = 0, ifr = 0;
    uint8_t arp = 0, arb = 0, product_shift = 0;
    bool ov = false, ovm = false, intm = true, cnf = false, tc = false, sxm = true, carry = true;
    bool hm = true, fsm = true, xf = true, fo = false, txm = false;
    bool idle = false;
    uint64_t cycles = 0, faults = 0;
    uint16_t fault_pc = 0;
    // Optional serial codec receive callback. A bare CPU continues to
    // expose its mapped DRR register, including during instruction tests.
    uint16_t (*drr_read)(void*, uint16_t) = nullptr;
    void* drr_context = nullptr;
    // The disabled timer mode is a comparison control for legacy cores,
    // not an accurate C25 board configuration.
    bool timer_enabled = true;

    explicit C25(Board &board) : board_(board) {}

    // Memory and the auxiliary registers keep what they had.
    void reset() {
        pc = 0; ifr = 0; repeat_ = 0;
        intm = sxm = carry = hm = fsm = xf = true;
        ov = cnf = fo = txm = idle = false;
        product_shift = 0;
        data[IMR] = 0;
        data[TIM] = data[PRD] = 0xffff;
    }

    uint16_t read(uint16_t a) const {
        if (a >= 0x200 && a < 0x300 && !cnf) return b0_[a - 0x200];
        if (in_ram(a)) return ram[a & ram_mask];
        if (a == DRR && drr_read) return drr_read(drr_context, data[a]);
        return a == IMR ? data[a] & 0x3f : data[a];
    }
    void write(uint16_t a, uint16_t v) {
        if (a >= 0x200 && a < 0x300 && !cnf) { b0_[a - 0x200] = v; return; }
        if (in_ram(a)) { ram[a & ram_mask] = v; return; }
        data[a] = v;
        if (shared_from && a >= shared_from) program[a] = v;
    }
    uint16_t fetch(uint16_t a) const {
        if (cnf && a >= 0xff00) return b0_[a - 0xff00];
        return ram_program ? ram[a & ram_mask] : program[a];
    }

    void request(uint16_t interrupt) { ifr |= interrupt; }

    // One instruction, with all of its repeats, after any interrupt that is due.
    void step() {
        if (ifr && !intm && !repeat_) accept();
        const uint64_t before = cycles;
        if (idle) ++cycles;
        else instruction();
        if (!timer_enabled) return;
        const auto count = unsigned(cycles - before);
        if (count < data[TIM]) data[TIM] = uint16_t(data[TIM] - count);
        else tick(count);
    }

    // Whether it is at the top of a loop of BIT and BBZ that waits for a bit of memory,
    // with no interrupt due that could set it: then only another processor can. That takes WAIT_CYCLES each time round.
    static constexpr unsigned WAIT_CYCLES = 4;
    bool waits() const {
        const uint16_t op = fetch(pc);
        if ((op & 0xf080) != 0x9000 || fetch(uint16_t(pc + 1)) != 0xf880 || fetch(uint16_t(pc + 2)) != pc) return false;
        const uint16_t a = uint16_t(dp << 7 | (op & 0x7f));
        return a > GREG && !(read(a) >> (15 - (op >> 8 & 15)) & 1) && !idle && !repeat_ &&
               !(data[IMR] & (ifr | TINT));
    }
    // Go round it so many times.
    void wait(uint64_t times) {
        if (!times) return;
        tc = false;
        cycles += times * WAIT_CYCLES;
        if (timer_enabled) tick(unsigned(times * WAIT_CYCLES));
    }

private:
    Board &board_;
    std::array<uint16_t, 256> b0_{};
    unsigned repeat_ = 0;

    bool in_ram(uint16_t a) const { return a >= ram_from && a < ram_to; }

    void accept() {
        const uint16_t due = ifr & data[IMR] & 0x3f;
        if (!due) return;
        static constexpr uint8_t VECTOR[] = {0x02, 0x04, 0x06, 0x18, 0x1a, 0x1c};
        unsigned n = 0;
        while (!(due >> n & 1)) ++n;
        ifr &= uint16_t(~(1u << n));
        push(pc);
        pc = VECTOR[n];
        intm = true;
        idle = false;
    }
    // The timer counts down to zero, and is loaded again on the next cycle.
    void tick(unsigned count) {
        while (count) {
            if (count <= data[TIM]) {
                data[TIM] = uint16_t(data[TIM] - count);
                if (!data[TIM]) request(TINT);
                return;
            }
            count -= data[TIM] + 1u;
            if (data[TIM]) request(TINT);
            data[TIM] = data[PRD];
            if (!data[PRD]) { request(TINT); return; }
        }
    }

    void push(uint16_t v) {
        for (unsigned i = 7; i; --i) stack[i] = stack[i - 1];
        stack[0] = v;
    }
    uint16_t pop() {
        const uint16_t v = stack[0];
        for (unsigned i = 0; i < 7; ++i) stack[i] = stack[i + 1];
        return v;
    }

    static uint16_t reversed(uint16_t v) {
        uint16_t r = 0;
        for (unsigned i = 0; i < 16; ++i) r = uint16_t(r << 1 | (v >> i & 1));
        return r;
    }
    void modify(unsigned mode) {
        uint16_t &r = ar[arp];
        switch (mode & 7) {
        case 1: --r; break;
        case 2: ++r; break;
        case 4: r = reversed(uint16_t(reversed(r) - reversed(ar[0]))); break;
        case 5: r = uint16_t(r - ar[0]); break;
        case 6: r = uint16_t(r + ar[0]); break;
        case 7: r = reversed(uint16_t(reversed(r) + reversed(ar[0]))); break;
        }
    }
    // The status instructions leave ARP alone.
    uint16_t address(uint16_t op, bool next_arp = true) {
        if (!(op & 0x80)) return uint16_t(dp << 7 | (op & 0x7f));
        const uint16_t a = ar[arp];
        modify(op >> 4);
        if (next_arp && (op & 8)) { arb = arp; arp = op & 7; }
        return a;
    }
    uint16_t operand(uint16_t op) { return read(address(op)); }

    int64_t extend(uint16_t v) const { return sxm ? int64_t(int16_t(v)) : int64_t(v); }
    static int32_t low32(int64_t v) { return int32_t(uint32_t(uint64_t(v))); }
    int64_t product() const {
        static constexpr uint8_t GAIN[] = {1, 2, 16};
        return product_shift == 3 ? p >> 6 : int64_t(p) * GAIN[product_shift];
    }
    void load(int64_t v) { acc = low32(v); }
    void settle(int64_t v) {
        if (v != low32(v)) {
            ov = true;
            if (ovm) v = v > 0 ? INT32_MAX : INT32_MIN;
        }
        acc = low32(v);
    }
    void add(int64_t v) {
        carry = (uint64_t(uint32_t(acc)) + uint32_t(uint64_t(v))) >> 32;
        settle(acc + v);
    }
    void subtract(int64_t v) {
        carry = uint32_t(acc) >= uint32_t(uint64_t(v));
        settle(acc - v);
    }
    void multiply(uint16_t v) { p = int32_t(int16_t(t)) * int16_t(v); }

    uint16_t status0() const { return uint16_t(arp << 13 | ov << 12 | ovm << 11 | 0x400 | intm << 9 | dp); }
    uint16_t status1() const {
        return uint16_t(arb << 13 | cnf << 12 | tc << 11 | sxm << 10 | carry << 9 | 0x180 | hm << 6 | fsm << 5 |
                        xf << 4 | fo << 3 | txm << 2 | product_shift);
    }
    void set_status0(uint16_t v) { arp = v >> 13; ov = v >> 12 & 1; ovm = v >> 11 & 1; dp = v & 0x1ff; }
    void set_status1(uint16_t v) {
        arb = arp = v >> 13;
        cnf = v >> 12 & 1; tc = v >> 11 & 1; sxm = v >> 10 & 1; carry = v >> 9 & 1;
        hm = v >> 6 & 1; fsm = v >> 5 & 1; xf = v >> 4 & 1; fo = v >> 3 & 1; txm = v >> 2 & 1;
        product_shift = v & 3;
    }

    void fault() { ++faults; fault_pc = uint16_t(pc - 1); }

    void instruction() {
        const uint16_t op = fetch(pc++);
        const unsigned high = op >> 8;
        const unsigned times = repeat_ ? repeat_ : 1;
        repeat_ = 0;
        // These count through program or data memory while they repeat.
        if (high == 0x5c || high == 0x5d || high == 0xfc || high == 0xfd) {
            uint16_t from = fetch(pc++);
            cycles += 2;
            for (unsigned n = 0; n < times; ++n, ++from, ++cycles) {
                const uint16_t a = address(op);
                if (high == 0xfc) write(a, fetch(from));
                else if (high == 0xfd) write(a, read(from));
                else {
                    add(product());
                    t = read(a);
                    multiply(fetch(from));
                    if (high == 0x5c) write(uint16_t(a + 1), t);
                }
            }
            return;
        }
        if (high == 0x58 || high == 0x59) {
            uint16_t from = uint16_t(acc);
            cycles += 2;
            for (unsigned n = 0; n < times; ++n, ++from, ++cycles) {
                const uint16_t a = address(op);
                if (high == 0x58) write(a, fetch(from));
                else if (!(cnf && from >= 0xff00)) {
                    if (ram_program) { ram[from & ram_mask] = read(a); continue; }
                    program[from] = read(a);
                    if (shared_from && from >= shared_from) data[from] = program[from];
                } else b0_[from - 0xff00] = read(a);
            }
            return;
        }
        if (times == 1) { ++cycles; execute(op); return; }
        const uint16_t next = pc;
        for (unsigned n = 0; n < times; ++n) { pc = next; ++cycles; execute(op); }
    }

    void execute(uint16_t op) {
        const unsigned high = op >> 8, low = op & 0xff, n = high & 15;
        switch (op >> 12) {
        case 0x0: add(extend(operand(op)) * (int64_t(1) << n)); return;
        case 0x1: subtract(extend(operand(op)) * (int64_t(1) << n)); return;
        case 0x2: load(extend(operand(op)) * (int64_t(1) << n)); return;
        case 0x3:
            if (n < 8) { const uint16_t v = operand(op); ar[n] = v; return; }
            multiplier(op, n);
            return;
        case 0x4: accumulator(op, n); return;
        case 0x5: miscellaneous(op, n); return;
        case 0x6: {
            const uint32_t v = uint32_t(acc) << (n & 7);
            write(address(op), uint16_t(n < 8 ? v : v >> 16));
            return;
        }
        case 0x7:
            if (n < 8) { const uint16_t v = ar[n]; write(address(op), v); return; }
            store(op, n);
            return;
        case 0x8: ++cycles; { const uint16_t a = address(op); write(a, board_.in(n)); } return;
        case 0x9: tc = operand(op) >> (15 - n) & 1; return;
        case 0xa: case 0xb: {
            const int k = (op & 0x1fff) - ((op & 0x1000) << 1);
            p = int32_t(int16_t(t)) * k;
            return;
        }
        case 0xc:
            if (n < 8) ar[n] = uint16_t(low);
            else if (n < 10) dp = op & 0x1ff;
            else if (n == 10) acc = int32_t(low);
            else if (n == 11) repeat_ = low + 1;
            else if (n == 12) add(low);
            else if (n == 13) subtract(low);
            else if (n == 14) control(low);
            else p = int32_t(uint32_t(t) * operand(op));
            return;
        case 0xd: long_immediate(low, n); return;
        case 0xe: ++cycles; board_.out(n, operand(op)); return;
        default: branch(op, n); return;
        }
    }

    void multiplier(uint16_t op, unsigned n) {
        const uint16_t a = address(op), v = read(a);
        switch (n) {
        case 0x8: multiply(v); break;                         // MPY
        case 0x9: add(product()); t = v; multiply(v); break;  // SQRA
        case 0xa: add(product()); multiply(v); break;         // MPYA
        case 0xb: subtract(product()); multiply(v); break;    // MPYS
        case 0xc: t = v; break;                               // LT
        case 0xd: t = v; add(product()); break;               // LTA
        case 0xe: t = v; load(product()); break;              // LTP
        case 0xf: t = v; add(product()); write(uint16_t(a + 1), v); break; // LTD
        }
    }
    void accumulator(uint16_t op, unsigned n) {
        const uint16_t v = operand(op);
        const int64_t high = int64_t(int16_t(v)) * 0x10000;
        const int64_t shifted = extend(v) * (int64_t(1) << (t & 15));
        const bool c = carry;
        switch (n) {
        case 0x0: load(high); break;                          // ZALH
        case 0x1: acc = v; break;                             // ZALS
        case 0x2: load(shifted); break;                       // LACT
        case 0x3: add(int64_t(v) + c); break;                 // ADDC
        case 0x4: subtract(high); carry = carry && c; break;  // SUBH only clears it
        case 0x5: subtract(v); break;                         // SUBS
        case 0x6: subtract(shifted); break;                   // SUBT
        case 0x7: {                                           // SUBC, a step of division
            const int64_t part = low32(int64_t(v) << 15), left = acc - part;
            if (left != low32(left)) ov = true;
            carry = uint32_t(acc) >= uint32_t(uint64_t(part));
            acc = low32(carry ? left * 2 + 1 : int64_t(acc) * 2);
            break;
        }
        case 0x8: add(high); carry = carry || c; break;       // ADDH only sets it
        case 0x9: add(v); break;                              // ADDS
        case 0xa: add(shifted); break;                        // ADDT
        case 0xb: repeat_ = (v & 0xff) + 1; break;            // RPT
        case 0xc: acc ^= v; break;
        case 0xd: acc |= v; break;
        case 0xe: acc &= v; break;
        case 0xf: subtract(int64_t(v) + !c); break;           // SUBB
        }
    }
    void miscellaneous(uint16_t op, unsigned n) {
        if (n >= 0xe) { branch(op, n); return; }              // BC, BNC
        const uint16_t a = address(op, n > 1);
        if (n == 5) return;                                   // MAR, and NOP
        const uint16_t v = read(a);
        switch (n) {
        case 0x0: set_status0(v); break;
        case 0x1: set_status1(v); break;
        case 0x2: dp = v & 0x1ff; break;
        case 0x3: p = int32_t((uint32_t(p) & 0xffff) | uint32_t(v) << 16); break; // LPH
        case 0x4: push(v); break;                             // PSHD
        case 0x6: write(uint16_t(a + 1), v); break;           // DMOV
        case 0x7: tc = v >> (15 - (t & 15)) & 1; break;       // BITT
        case 0xa: subtract(product()); t = v; multiply(v); break; // SQRS
        case 0xb: t = v; subtract(product()); break;          // LTS
        }
    }
    void store(uint16_t op, unsigned n) {
        if (n == 0xe) { ar[arp] = uint16_t(ar[arp] + (op & 0xff)); return; } // ADRK
        if (n == 0xf) { ar[arp] = uint16_t(ar[arp] - (op & 0xff)); return; } // SBRK
        if (n < 0xa) {                                        // SST, SST1: page 0 when direct
            const uint16_t v = n == 8 ? status0() : status1();
            write(op & 0x80 ? address(op, false) : op & 0x7f, v);
            return;
        }
        const uint16_t a = address(op);
        switch (n) {
        case 0xa: write(a, pop()); break;                     // POPD
        case 0xb: acc = int32_t(uint32_t(read(a)) << 16 | 0x8000); break; // ZALR
        case 0xc: write(a, uint16_t(product())); break;       // SPL
        case 0xd: write(a, uint16_t(product() >> 16)); break; // SPH
        }
    }
    void long_immediate(unsigned low, unsigned n) {
        const uint16_t k = fetch(pc++);
        ++cycles;
        const int64_t value = extend(k) * (int64_t(1) << n);
        const uint32_t bits = uint32_t(k) << n;
        switch (low) {
        case 0: ar[n & 7] = k; break;
        case 1: load(value); break;
        case 2: add(value); break;
        case 3: subtract(value); break;
        case 4: acc = int32_t(uint32_t(acc) & bits); break;
        case 5: acc = int32_t(uint32_t(acc) | bits); break;
        case 6: acc = int32_t(uint32_t(acc) ^ bits); break;
        default: fault();
        }
    }
    void branch(uint16_t op, unsigned n) {
        const uint16_t target = fetch(pc++);
        ++cycles;
        bool taken = true;
        if (op >> 12 == 5) taken = (n == 0xe) == carry;
        else switch (n) {
        case 0x0: taken = ov; ov = false; break;              // BV
        case 0x1: taken = acc > 0; break;
        case 0x2: taken = acc <= 0; break;
        case 0x3: taken = acc < 0; break;
        case 0x4: taken = acc >= 0; break;
        case 0x5: taken = acc != 0; break;
        case 0x6: taken = acc == 0; break;
        case 0x7: taken = !ov; ov = false; break;             // BNV
        case 0x8: taken = !tc; break;
        case 0x9: taken = tc; break;
        case 0xa: taken = board_.bio_low(); break;
        case 0xb: taken = ar[arp] != 0; break;                // BANZ, before AR changes
        }
        if (op & 0x80) address(op);
        if (!taken) return;
        if (op >> 8 == 0xfe) push(pc);
        pc = target;
        ++cycles;
    }
    void control(unsigned low) {
        const uint32_t bits = uint32_t(acc);
        switch (low) {
        case 0x00: case 0x01: intm = low & 1; return;
        case 0x02: case 0x03: ovm = low & 1; return;
        case 0x04: case 0x05: cnf = low & 1; return;
        case 0x06: case 0x07: sxm = low & 1; return;
        case 0x08: case 0x09: case 0x0a: case 0x0b: product_shift = low & 3; return;
        case 0x0c: case 0x0d: xf = low & 1; return;
        case 0x0e: case 0x0f: fo = low & 1; return;
        case 0x14: load(product()); return;                   // PAC
        case 0x15: add(product()); return;
        case 0x16: subtract(product()); return;
        case 0x18: carry = bits >> 31; acc = int32_t(bits << 1); return;
        case 0x19: carry = bits & 1; acc = sxm ? acc >> 1 : int32_t(bits >> 1); return;
        case 0x1b:                                            // ABS
            carry = false;
            if (acc < 0) settle(-int64_t(acc));
            return;
        case 0x1c: push(uint16_t(acc)); return;
        case 0x1d: acc = pop(); return;
        case 0x1e: push(pc); pc = 0x1e; ++cycles; return;     // TRAP
        case 0x1f: idle = true; intm = false; return;
        case 0x20: case 0x21: txm = low & 1; return;
        case 0x23: {                                          // NEG
            const int64_t v = acc;
            acc = 0;
            subtract(v);
            return;
        }
        case 0x24: push(pc); pc = uint16_t(acc); ++cycles; return; // CALA
        case 0x25: pc = uint16_t(acc); ++cycles; return;
        case 0x26: pc = pop(); ++cycles; return;
        case 0x27: acc = ~acc; return;
        case 0x30: case 0x31: carry = low & 1; return;
        case 0x32: case 0x33: tc = low & 1; return;
        case 0x34: acc = int32_t(bits << 1 | carry); carry = bits >> 31; return;
        case 0x35: acc = int32_t(bits >> 1 | uint32_t(carry) << 31); carry = bits & 1; return;
        case 0x36: case 0x37: fsm = low & 1; return;
        case 0x38: case 0x39: hm = low & 1; return;
        case 0x50: tc = ar[arp] == ar[0]; return;             // CMPR
        case 0x51: tc = ar[arp] < ar[0]; return;
        case 0x52: tc = ar[arp] > ar[0]; return;
        case 0x53: tc = ar[arp] != ar[0]; return;
        }
        if ((low & 0x8f) == 0x82) {                           // NORM
            tc = !acc || ((bits >> 31) ^ (bits >> 30 & 1));
            if (!tc) { acc = int32_t(bits << 1); modify(low >> 4); }
            return;
        }
        fault();
    }
};

}  // namespace courier_board
