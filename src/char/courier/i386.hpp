/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the I-modem's 80386's instructions.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// A 386 in real mode, which is all the I-modem uses of its 80386EX: the
// instruction set and nothing around it. `Bus` supplies read8/16, write8/16, in
// and out, with addresses of up to 26 bits. Protected mode is not here, and the
// instructions that lead to it are taken as ones that do not exist.
#pragma once
#include <cstdint>

namespace courier_board {

template <class Bus>
class I386 {
public:
    enum { AX, CX, DX, BX, SP, BP, SI, DI };
    enum { ES, CS, SS, DS, FS, GS };
    enum : uint32_t { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, TF = 256, IF = 512, DF = 1024, OF = 2048 };

    uint32_t r[8]{};
    uint16_t s[6]{}, ip = 0;
    uint32_t f = 2;
    bool halted = false;
    bool shadow = false; // the instruction after STI or a load of SS
    uint64_t faults = 0;
    uint32_t fault_at = 0; // where the last was

    explicit I386(Bus &bus) : bus_(bus) {}

    void reset() {
        for (auto &x : r) x = 0;
        for (auto &x : s) x = 0;
        s[CS] = 0xf000;
        ip = 0xfff0;
        f = 2;
        halted = shadow = false;
    }

    void interrupt(unsigned vector) {
        halted = false;
        push(f, 2);
        push(s[CS], 2);
        push(ip, 2);
        f &= ~uint32_t(IF | TF);
        ip = bus_.read16(vector * 4);
        s[CS] = bus_.read16(vector * 4 + 2);
    }

    // Returns the clocks it takes, as far as clocks_ has them.
    unsigned step() {
        shadow = false;
        start_ = ip;
        seg_ = -1;
        size_ = 2;
        wide_address_ = false;
        int rep = 0;
        uint8_t op = uint8_t(fetch(1));
        for (int prefixes = 0;; op = uint8_t(fetch(1))) {
            if (++prefixes > 15) { fault(13); return 37; }
            if (op == 0x26 || op == 0x2e || op == 0x36 || op == 0x3e) seg_ = (op >> 3) & 3;
            else if (op == 0x64 || op == 0x65) seg_ = op - 0x60;
            else if (op == 0x66) size_ = 4;
            else if (op == 0x67) wide_address_ = true;
            else if (op == 0xf2 || op == 0xf3) rep = op;
            else if (op != 0xf0) break;
        }
        extra_ = 0;
        execute(op, rep);
        return clocks(op) + extra_;
    }

private:
    Bus &bus_;
    uint16_t start_ = 0, ea_seg_ = 0;
    uint32_t ea_off_ = 0;
    int seg_ = -1, size_ = 2;
    bool wide_address_ = false;
    uint8_t modrm_ = 0;
    unsigned extra_ = 0;

    // Clocks from the instruction set summary of Intel's 386 manuals, for real mode
    // and memory that does not wait, a jump's target being two clocks to decode.
    // The shift and arithmetic groups are an average; so is the 0F page.
    static constexpr unsigned JUMP = 6;
    unsigned clocks(uint8_t op) const {
        static constexpr uint8_t whole[256] = {
            2,2,2,2,2,2,2,7, 2,2,2,2,2,2,2,3, 2,2,2,2,2,2,2,7, 2,2,2,2,2,2,2,7,
            2,2,2,2,2,2,0,4, 2,2,2,2,2,2,0,4, 2,2,2,2,2,2,0,4, 2,2,2,2,2,2,0,4,
            2,2,2,2,2,2,2,2, 2,2,2,2,2,2,2,2, 2,2,2,2,2,2,2,2, 4,4,4,4,4,4,4,4,
            18,24,10,20,0,0,0,0, 2,14,2,14,15,15,14,14, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3,
            2,2,2,2,2,2,3,3, 2,2,2,2,2,2,2,5, 3,3,3,3,3,3,3,3, 3,2,19,6,4,5,3,2,
            4,4,2,2,7,7,10,10, 2,2,4,4,5,5,7,7, 2,2,2,2,2,2,2,2, 2,2,2,2,2,2,2,2,
            3,3,12,12,7,7,2,2, 10,4,20,20,33,37,3,24, 3,3,3,3,17,19,3,5, 2,2,2,2,2,2,2,2,
            7,7,7,3,12,12,10,10, 9,9,14,3,13,13,11,11, 0,3,0,0,5,2,2,2, 2,2,3,3,2,2,2,2,
        };
        unsigned n = whole[op];
        const bool wide = size_ == 4;
        const int group = (modrm_ >> 3) & 7;
        if (op < 0x40 && (op & 7) < 4) { if (!direct()) n = (op & 0x38) == 0x38 ? 5 : op & 2 ? 6 : 7; }
        else if (op >= 0x80 && op < 0x84) { if (!direct()) n = group == 7 ? 5 : 7; }
        else if (op >= 0x84 && op < 0x88) { if (!direct()) n = 5; }
        else if (op == 0x8a || op == 0x8b) { if (!direct()) n = 4; }
        else if (op == 0x8e) { if (!direct()) n = 5; }
        else if (op == 0xc0 || op == 0xc1 || (op >= 0xd0 && op < 0xd4)) { if (!direct()) n = 7; }
        else if (op == 0xf6 || op == 0xf7) {
            static constexpr uint8_t costs[] = {2, 2, 2, 2, 14, 14, 20, 24};
            n = costs[group] + (direct() ? 0u : group < 2 ? 3u : 4u);
        } else if (op == 0xfe || op == 0xff) {
            static constexpr uint8_t costs[] = {2, 2, 9, 24, 9, 19, 2, 2};
            n = costs[group] + (direct() ? 0u : group < 2 ? 4u : 3u);
        }
        return wide ? n + 2 : n;
    }
    static uint32_t mask(int n) { return n == 1 ? 0xffu : n == 2 ? 0xffffu : 0xffffffffu; }
    static uint32_t sign(int n) { return n == 1 ? 0x80u : n == 2 ? 0x8000u : 0x80000000u; }
    static int64_t extend(uint32_t v, int n) { return n == 1 ? int8_t(v) : n == 2 ? int16_t(v) : int32_t(v); }

    uint32_t load(uint16_t seg, uint32_t off, int n) {
        const uint32_t a = uint32_t(seg) * 16 + (wide_address_ ? off : off & 0xffff);
        return n == 1 ? bus_.read8(a) : n == 2 ? bus_.read16(a) : uint32_t(bus_.read16(a)) | uint32_t(bus_.read16(a + 2)) << 16;
    }
    void store(uint16_t seg, uint32_t off, uint32_t v, int n) {
        const uint32_t a = uint32_t(seg) * 16 + (wide_address_ ? off : off & 0xffff);
        if (n == 1) bus_.write8(a, uint8_t(v));
        else bus_.write16(a, uint16_t(v));
        if (n == 4) bus_.write16(a + 2, uint16_t(v >> 16));
    }
    uint32_t fetch(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) v |= uint32_t(bus_.read8(uint32_t(s[CS]) * 16 + ip++)) << 8 * i;
        return v;
    }
    void set_sp(uint32_t v) { r[SP] = (r[SP] & 0xffff0000) | (v & 0xffff); }
    void push(uint32_t v, int n) {
        set_sp(r[SP] - uint32_t(n));
        const uint32_t a = uint32_t(s[SS]) * 16 + (r[SP] & 0xffff);
        bus_.write16(a, uint16_t(v));
        if (n == 4) bus_.write16(a + 2, uint16_t(v >> 16));
    }
    uint32_t pop(int n) {
        const uint32_t a = uint32_t(s[SS]) * 16 + (r[SP] & 0xffff);
        const uint32_t v = n == 2 ? bus_.read16(a) : uint32_t(bus_.read16(a)) | uint32_t(bus_.read16(a + 2)) << 16;
        set_sp(r[SP] + uint32_t(n));
        return v;
    }
    uint16_t data_seg() const { return s[seg_ < 0 ? int(DS) : seg_]; }

    uint32_t get(int k, int n) const { return n == 1 ? (r[k & 3] >> (k & 4 ? 8 : 0)) & 0xff : r[k] & mask(n); }
    void put(int k, int n, uint32_t v) {
        if (n == 4) r[k] = v;
        else if (n == 2) r[k] = (r[k] & 0xffff0000) | (v & 0xffff);
        else if (k & 4) r[k & 3] = (r[k & 3] & 0xffff00ff) | (v & 0xff) << 8;
        else r[k] = (r[k] & 0xffffff00) | (v & 0xff);
    }
    // The count and index registers, as wide as the addresses.
    uint32_t index(int k) const { return wide_address_ ? r[k] : r[k] & 0xffff; }
    void set_index(int k, uint32_t v) { put(k, wide_address_ ? 4 : 2, v); }

    void decode() {
        modrm_ = uint8_t(fetch(1));
        const int mod = modrm_ >> 6, rm = modrm_ & 7;
        if (mod == 3) return;
        uint32_t off = 0;
        bool stack = false;
        if (wide_address_) {
            if (rm == 4) {
                const uint8_t sib = uint8_t(fetch(1));
                const int base = sib & 7, scaled = sib >> 3 & 7;
                if (base == BP && !mod) off = fetch(4);
                else { off = r[base]; stack = base == SP || base == BP; }
                if (scaled != SP) off += r[scaled] << (sib >> 6);
            } else if (rm == BP && !mod) off = fetch(4);
            else { off = r[rm]; stack = rm == BP; }
            if (mod == 1) off += uint32_t(int8_t(fetch(1)));
            else if (mod == 2) off += fetch(4);
        } else {
            switch (rm) {
            case 0: off = r[BX] + r[SI]; break;
            case 1: off = r[BX] + r[DI]; break;
            case 2: off = r[BP] + r[SI]; stack = true; break;
            case 3: off = r[BP] + r[DI]; stack = true; break;
            case 4: off = r[SI]; break;
            case 5: off = r[DI]; break;
            case 6: if (mod) { off = r[BP]; stack = true; } else off = fetch(2); break;
            case 7: off = r[BX]; break;
            }
            if (mod == 1) off += uint32_t(int8_t(fetch(1)));
            else if (mod == 2) off += fetch(2);
            off &= 0xffff;
        }
        ea_off_ = off;
        ea_seg_ = seg_ >= 0 ? s[seg_] : s[stack ? SS : DS];
    }
    int reg() const { return (modrm_ >> 3) & 7; }
    bool direct() const { return modrm_ >= 0xc0; }
    uint32_t rm(int n) { return direct() ? get(modrm_ & 7, n) : load(ea_seg_, ea_off_, n); }
    void rm(int n, uint32_t v) { if (direct()) put(modrm_ & 7, n, v); else store(ea_seg_, ea_off_, v, n); }

    void flag(uint32_t bit, bool on) { f = on ? f | bit : f & ~bit; }
    void result_flags(uint32_t v, int n) {
        flag(ZF, !(v & mask(n)));
        flag(SF, v & sign(n));
        flag(PF, !__builtin_parity(v & 0xff));
    }
    uint32_t logic(uint32_t v, int n) {
        v &= mask(n);
        f &= ~uint32_t(CF | OF | AF);
        result_flags(v, n);
        return v;
    }
    uint32_t alu(int op, uint32_t a, uint32_t b, int n) {
        if (op == 1) return logic(a | b, n);
        if (op == 4) return logic(a & b, n);
        if (op == 6) return logic(a ^ b, n);
        const uint32_t carry = (op == 2 || op == 3) ? f & CF : 0;
        const bool add = op == 0 || op == 2;
        const uint64_t wide = add ? uint64_t(a) + b + carry : uint64_t(a) - b - carry;
        const uint32_t v = uint32_t(wide) & mask(n);
        flag(CF, wide & (uint64_t(mask(n)) + 1));
        flag(OF, (add ? ~(a ^ b) & (a ^ v) : (a ^ b) & (a ^ v)) & sign(n));
        flag(AF, (a ^ b ^ v) & 16);
        result_flags(v, n);
        return v;
    }
    uint32_t incdec(uint32_t v, int n, bool down) {
        const bool carry = f & CF;
        v = alu(down ? 5 : 0, v, 1, n);
        flag(CF, carry);
        return v;
    }
    bool condition(int c) const {
        bool t = false;
        switch (c >> 1 & 7) {
        case 0: t = f & OF; break;
        case 1: t = f & CF; break;
        case 2: t = f & ZF; break;
        case 3: t = f & (CF | ZF); break;
        case 4: t = f & SF; break;
        case 5: t = f & PF; break;
        case 6: t = bool(f & SF) != bool(f & OF); break;
        case 7: t = (f & ZF) || bool(f & SF) != bool(f & OF); break;
        }
        return t != bool(c & 1);
    }
    void branch(bool taken) { const int8_t d = int8_t(fetch(1)); if (taken) { ip = uint16_t(ip + d); extra_ = JUMP; } }
    void fault(unsigned vector) { ++faults; ip = start_; fault_at = uint32_t(s[CS]) * 16 + ip; interrupt(vector); }

    void shift(int n, unsigned count) {
        count &= 31;
        uint32_t v = rm(n);
        if (!count) return;
        const int bits = n * 8, kind = reg();
        const uint32_t before = v;
        uint32_t carry = f & CF;
        for (unsigned i = 0; i < count; ++i) {
            const uint32_t top = v & sign(n) ? 1 : 0, low = v & 1;
            switch (kind) {
            case 0: v = (v << 1 | top) & mask(n); carry = top; break;
            case 1: v = v >> 1 | low << (bits - 1); carry = low; break;
            case 2: v = (v << 1 | carry) & mask(n); carry = top; break;
            case 3: v = v >> 1 | carry << (bits - 1); carry = low; break;
            case 5: v >>= 1; carry = low; break;
            case 7: v = v >> 1 | (v & sign(n)); carry = low; break;
            default: v = (v << 1) & mask(n); carry = top; break;
            }
        }
        const uint32_t top = v & sign(n) ? 1 : 0;
        flag(CF, carry);
        flag(OF, kind == 5 ? before & sign(n) : kind == 7 ? false : kind & 1 ? top != (v & sign(n) >> 1 ? 1u : 0u) : top != carry);
        if (kind >= 4) result_flags(v, n);
        rm(n, v);
    }
    // SHLD and SHRD.
    void shift_double(int n, bool right, unsigned count) {
        count &= 31;
        if (!count) return;
        const unsigned bits = unsigned(n) * 8;
        const uint32_t a = rm(n), b = get(reg(), n);
        uint32_t v = a, from = b, carry = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (i == bits) from = b; // what the part gives past the width is undefined
            if (right) { carry = v & 1; v = v >> 1 | (from & 1) << (bits - 1); from >>= 1; }
            else { carry = v & sign(n) ? 1 : 0; v = (v << 1 | (from & sign(n) ? 1 : 0)) & mask(n); from <<= 1; }
        }
        flag(CF, carry);
        flag(OF, (a ^ v) & sign(n));
        result_flags(v, n);
        rm(n, v);
    }

    void group3(int n) {
        const uint32_t v = rm(n);
        switch (reg()) {
        case 0: case 1: logic(v & fetch(n), n); break;
        case 2: rm(n, ~v & mask(n)); break;
        case 3: rm(n, alu(5, 0, v, n)); break;
        case 4: case 5: {
            uint64_t p;
            bool wide;
            if (reg() == 4) { p = uint64_t(get(AX, n)) * v; wide = p > mask(n); }
            else { const int64_t q = extend(get(AX, n), n) * extend(v, n); p = uint64_t(q); wide = q != extend(uint32_t(q), n); }
            if (n == 1) put(AX, 2, uint32_t(p));
            else { put(AX, n, uint32_t(p)); put(DX, n, uint32_t(p >> 8 * n)); }
            flag(CF, wide);
            flag(OF, wide);
            break;
        }
        case 6: {
            const uint64_t d = n == 1 ? get(AX, 2) : uint64_t(get(DX, n)) << 8 * n | get(AX, n);
            if (!v || d / v > mask(n)) { fault(0); return; }
            put(AX, n, uint32_t(d / v));
            put(n == 1 ? 4 : int(DX), n, uint32_t(d % v));
            break;
        }
        case 7: {
            const uint64_t raw = n == 1 ? get(AX, 2) : uint64_t(get(DX, n)) << 8 * n | get(AX, n);
            const int64_t d = n == 1 ? int16_t(raw) : n == 2 ? int32_t(raw) : int64_t(raw), by = extend(v, n);
            const int64_t limit = int64_t(mask(n) >> 1);
            if (!by || (by == -1 && d < -limit)) { fault(0); return; }
            if (d / by > limit || d / by < -limit - 1) { fault(0); return; }
            put(AX, n, uint32_t(d / by));
            put(n == 1 ? 4 : int(DX), n, uint32_t(d % by));
            break;
        }
        }
    }

    void string(uint8_t op, int rep) {
        // One element per step, so an interrupt can come between two of them.
        if (rep && !index(CX)) return;
        const int n = op & 1 ? size_ : 1;
        const uint32_t d = uint32_t(f & DF ? -n : n);
        bool compare = false;
        auto source = [&] { const uint32_t v = load(data_seg(), index(SI), n); set_index(SI, r[SI] + d); return v; };
        auto store_to = [&](uint32_t v) { store(s[ES], index(DI), v, n); set_index(DI, r[DI] + d); };
        auto target = [&] { const uint32_t v = load(s[ES], index(DI), n); set_index(DI, r[DI] + d); return v; };
        switch (op & 0xfe) {
        case 0x6c: store_to(in(uint16_t(r[DX]), n)); break;
        case 0x6e: out(uint16_t(r[DX]), source(), n); break;
        case 0xa4: store_to(source()); break;
        case 0xa6: { const uint32_t a = source(); alu(7, a, target(), n); compare = true; break; }
        case 0xaa: store_to(get(AX, n)); break;
        case 0xac: put(AX, n, source()); break;
        case 0xae: alu(7, get(AX, n), target(), n); compare = true; break;
        }
        if (!rep) return;
        set_index(CX, r[CX] - 1);
        if (index(CX) && (!compare || bool(f & ZF) == (rep == 0xf3))) ip = start_;
    }
    uint32_t in(uint16_t port, int n) { return n < 4 ? bus_.in(port, n) : uint32_t(bus_.in(port, 2)) | uint32_t(bus_.in(uint16_t(port + 2), 2)) << 16; }
    void out(uint16_t port, uint32_t v, int n) {
        bus_.out(port, uint16_t(v), n == 1 ? 1 : 2);
        if (n == 4) bus_.out(uint16_t(port + 2), uint16_t(v >> 16), 2);
    }

    // BT, BTS, BTR and BTC. A bit number from a register can be far from the word.
    void bit(int kind, uint32_t number, bool far_away) {
        if (far_away && !direct()) ea_off_ += uint32_t((extend(number, size_) >> (size_ == 2 ? 4 : 5)) * size_);
        const uint32_t one = 1u << (number & uint32_t(size_ * 8 - 1)), v = rm(size_);
        flag(CF, v & one);
        if (kind == 1) rm(size_, v | one);
        else if (kind == 2) rm(size_, v & ~one);
        else if (kind == 3) rm(size_, v ^ one);
    }

    void two_byte() {
        const uint8_t op = uint8_t(fetch(1));
        const int n = size_;
        if (op >= 0x80 && op < 0x90) { const uint32_t d = fetch(n); if (condition(op)) { ip = uint16_t(ip + d); extra_ = JUMP; } return; }
        extra_ = 3;
        if (op >= 0x90 && op < 0xa0) { decode(); rm(1, condition(op)); return; }
        switch (op) {
        case 0xa0: push(s[FS], n); break;
        case 0xa1: s[FS] = uint16_t(pop(n)); break;
        case 0xa8: push(s[GS], n); break;
        case 0xa9: s[GS] = uint16_t(pop(n)); break;
        case 0xa3: case 0xab: case 0xb3: case 0xbb: decode(); bit(op >> 3 & 3, get(reg(), n), true); break;
        case 0xba: { decode(); const uint32_t number = fetch(1); if (reg() < 4) fault(6); else bit(reg() & 3, number, false); break; }
        case 0xa4: case 0xac: { decode(); const unsigned count = fetch(1); shift_double(n, op == 0xac, count); break; }
        case 0xa5: case 0xad: decode(); shift_double(n, op == 0xad, r[CX] & 0xff); break;
        case 0xaf: { decode(); put(reg(), n, multiply(get(reg(), n), rm(n), n)); break; }
        case 0xb2: load_far(SS); shadow = true; break;
        case 0xb4: load_far(FS); break;
        case 0xb5: load_far(GS); break;
        case 0xb6: case 0xb7: decode(); put(reg(), n, rm(op & 1 ? 2 : 1)); break;
        case 0xbe: case 0xbf: { decode(); const int from = op & 1 ? 2 : 1; put(reg(), n, uint32_t(extend(rm(from), from))); break; }
        case 0xbc: case 0xbd: {
            decode();
            const uint32_t v = rm(n);
            flag(ZF, !v);
            if (v) put(reg(), n, uint32_t(op == 0xbc ? __builtin_ctz(v) : 31 - __builtin_clz(v)));
            break;
        }
        default: fault(6); break;
        }
    }
    uint32_t multiply(uint32_t a, uint32_t b, int n) {
        const int64_t p = extend(a, n) * extend(b, n);
        const bool wide = p != extend(uint32_t(p), n);
        flag(CF, wide);
        flag(OF, wide);
        return uint32_t(p);
    }
    void load_far(int segment) {
        decode();
        if (direct()) { fault(6); return; }
        const uint32_t off = load(ea_seg_, ea_off_, size_), seg = load(ea_seg_, ea_off_ + uint32_t(size_), 2);
        put(reg(), size_, off);
        s[segment] = uint16_t(seg);
    }
    void far_jump(uint16_t seg, uint32_t off) { s[CS] = seg; ip = uint16_t(off); }
    void set_flags(uint32_t v, int n) {
        const uint32_t kept = n == 2 ? f & 0xffff0000 : 0;
        f = kept | (v & 0x7fd5u) | 2;
    }

    void execute(uint8_t op, int rep) {
        const int n = op & 1 ? size_ : 1;
        if (op < 0x40 && (op & 7) < 6) {
            const int kind = op >> 3;
            if ((op & 7) >= 4) {
                const uint32_t v = alu(kind, get(AX, n), fetch(n), n);
                if (kind != 7) put(AX, n, v);
                return;
            }
            decode();
            const uint32_t a = rm(n), b = get(reg(), n);
            const uint32_t v = op & 2 ? alu(kind, b, a, n) : alu(kind, a, b, n);
            if (kind != 7) { if (op & 2) put(reg(), n, v); else rm(n, v); }
            return;
        }
        if (op >= 0x40 && op < 0x50) { put(op & 7, size_, incdec(get(op & 7, size_), size_, op & 8)); return; }
        if (op >= 0x50 && op < 0x58) { push(r[op & 7], size_); return; }
        if (op >= 0x58 && op < 0x60) { const uint32_t v = pop(size_); put(op & 7, size_, v); return; }
        if (op >= 0x70 && op < 0x80) { branch(condition(op)); return; }
        if (op >= 0xb0 && op < 0xc0) { const int m = op & 8 ? size_ : 1; put(op & 7, m, fetch(m)); return; }
        switch (op) {
        case 0x06: case 0x0e: case 0x16: case 0x1e: push(s[op >> 3], size_); break;
        case 0x07: case 0x1f: s[op >> 3] = uint16_t(pop(size_)); break;
        case 0x17: s[SS] = uint16_t(pop(size_)); shadow = true; break;
        case 0x0f: two_byte(); break;
        case 0x27: case 0x2f: decimal(op == 0x2f); break;
        case 0x37: case 0x3f: {
            const bool adjust = (r[AX] & 15) > 9 || (f & AF);
            if (adjust) put(AX, 2, op == 0x37 ? r[AX] + 0x106 : r[AX] - 6 - 0x100);
            put(AX, 1, r[AX] & 15);
            flag(AF, adjust);
            flag(CF, adjust);
            break;
        }
        case 0x60: { const uint32_t sp = r[SP]; for (int k = AX; k <= DI; ++k) push(k == SP ? sp : r[k], size_); break; }
        case 0x61: for (int k = DI; k >= AX; --k) { const uint32_t v = pop(size_); if (k != SP) put(k, size_, v); } break;
        case 0x62: {
            decode();
            if (direct()) { fault(6); break; }
            const int64_t v = extend(get(reg(), size_), size_);
            if (v < extend(load(ea_seg_, ea_off_, size_), size_) || v > extend(load(ea_seg_, ea_off_ + uint32_t(size_), size_), size_)) fault(5);
            break;
        }
        case 0x68: push(fetch(size_), size_); break;
        case 0x6a: push(uint32_t(int8_t(fetch(1))), size_); break;
        case 0x69: case 0x6b: {
            decode();
            const uint32_t a = rm(size_), b = op == 0x69 ? fetch(size_) : uint32_t(int8_t(fetch(1)));
            put(reg(), size_, multiply(a, b, size_));
            break;
        }
        case 0x6c: case 0x6d: case 0x6e: case 0x6f: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
        case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf: string(op, rep); break;
        case 0x80: case 0x81: case 0x82: case 0x83: {
            decode();
            const uint32_t a = rm(n), b = op == 0x81 ? fetch(n) : uint32_t(int8_t(fetch(1))) & mask(n);
            const uint32_t v = alu(reg(), a, b, n);
            if (reg() != 7) rm(n, v);
            break;
        }
        case 0x84: case 0x85: decode(); logic(rm(n) & get(reg(), n), n); break;
        case 0x86: case 0x87: { decode(); const uint32_t v = rm(n); rm(n, get(reg(), n)); put(reg(), n, v); break; }
        case 0x88: case 0x89: decode(); rm(n, get(reg(), n)); break;
        case 0x8a: case 0x8b: decode(); put(reg(), n, rm(n)); break;
        case 0x8c: decode(); if (reg() > GS) fault(6); else rm(direct() ? size_ : 2, s[reg()]); break;
        case 0x8d: decode(); if (direct()) fault(6); else put(reg(), size_, ea_off_); break;
        case 0x8e: decode(); if (reg() > GS || reg() == CS) fault(6); else { s[reg()] = uint16_t(rm(2)); shadow = reg() == SS; } break;
        case 0x8f: { const uint32_t v = pop(size_); decode(); rm(size_, v); break; }
        case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
            const uint32_t v = get(AX, size_); put(AX, size_, get(op & 7, size_)); put(op & 7, size_, v); break;
        }
        case 0x98: put(AX, size_, uint32_t(extend(get(AX, size_ / 2), size_ / 2))); break;
        case 0x99: put(DX, size_, get(AX, size_) & sign(size_) ? ~0u : 0); break;
        case 0x9a: { const uint32_t off = fetch(size_); const uint16_t seg = uint16_t(fetch(2)); push(s[CS], size_); push(ip, size_); far_jump(seg, off); break; }
        case 0x9b: break;
        case 0x9c: push(f, size_); break;
        case 0x9d: set_flags(pop(size_), size_); break;
        case 0x9e: f = (f & ~0xffu) | (r[AX] >> 8 & 0xd5) | 2; break;
        case 0x9f: put(4, 1, f); break;
        case 0xa0: case 0xa1: { const uint32_t off = fetch(wide_address_ ? 4 : 2); put(AX, n, load(data_seg(), off, n)); break; }
        case 0xa2: case 0xa3: { const uint32_t off = fetch(wide_address_ ? 4 : 2); store(data_seg(), off, get(AX, n), n); break; }
        case 0xa8: case 0xa9: logic(get(AX, n) & fetch(n), n); break;
        case 0xc0: case 0xc1: { decode(); const unsigned count = fetch(1); shift(n, count); break; }
        case 0xd0: case 0xd1: decode(); shift(n, 1); break;
        case 0xd2: case 0xd3: decode(); shift(n, r[CX] & 0xff); break;
        case 0xc2: { const uint32_t extra = fetch(2); ip = uint16_t(pop(size_)); set_sp(r[SP] + extra); break; }
        case 0xc3: ip = uint16_t(pop(size_)); break;
        case 0xc4: load_far(ES); break;
        case 0xc5: load_far(DS); break;
        case 0xc6: case 0xc7: { decode(); const uint32_t v = fetch(n); rm(n, v); break; }
        case 0xc8: {
            const uint32_t room = fetch(2);
            const int level = int(fetch(1) & 31);
            push(r[BP], size_);
            const uint32_t frame = r[SP];
            for (int i = 1; i < level; ++i) { put(BP, 2, r[BP] - uint32_t(size_)); push(load(s[SS], r[BP] & 0xffff, size_), size_); }
            if (level) push(frame, size_);
            put(BP, size_, frame);
            set_sp(r[SP] - room);
            break;
        }
        case 0xc9: set_sp(r[BP]); put(BP, size_, pop(size_)); break;
        case 0xca: case 0xcb: {
            const uint32_t extra = op == 0xca ? fetch(2) : 0, off = pop(size_);
            far_jump(uint16_t(pop(size_)), off);
            set_sp(r[SP] + extra);
            break;
        }
        case 0xcc: interrupt(3); break;
        case 0xcd: interrupt(fetch(1)); break;
        case 0xce: if (f & OF) interrupt(4); break;
        case 0xcf: { const uint32_t off = pop(size_); far_jump(uint16_t(pop(size_)), off); set_flags(pop(size_), size_); break; }
        case 0xd4: {
            const uint32_t base = fetch(1), al = r[AX] & 0xff;
            if (!base) { fault(0); break; }
            put(AX, 2, (al / base) << 8 | al % base);
            result_flags(r[AX], 1);
            break;
        }
        case 0xd5: put(AX, 2, uint8_t(r[AX] + (r[AX] >> 8 & 0xff) * fetch(1))); result_flags(r[AX], 1); break;
        case 0xd7: put(AX, 1, load(data_seg(), index(BX) + (r[AX] & 0xff), 1)); break;
        // The board has no 387.
        case 0xd8: case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde: case 0xdf: decode(); break;
        case 0xe0: set_index(CX, r[CX] - 1); branch(index(CX) && !(f & ZF)); break;
        case 0xe1: set_index(CX, r[CX] - 1); branch(index(CX) && (f & ZF)); break;
        case 0xe2: set_index(CX, r[CX] - 1); branch(index(CX)); break;
        case 0xe3: branch(!index(CX)); break;
        case 0xe4: case 0xe5: { const uint16_t port = uint16_t(fetch(1)); put(AX, n, in(port, n)); break; }
        case 0xe6: case 0xe7: { const uint16_t port = uint16_t(fetch(1)); out(port, get(AX, n), n); break; }
        case 0xec: case 0xed: put(AX, n, in(uint16_t(r[DX]), n)); break;
        case 0xee: case 0xef: out(uint16_t(r[DX]), get(AX, n), n); break;
        case 0xe8: { const uint32_t d = fetch(size_); push(ip, size_); ip = uint16_t(ip + d); break; }
        case 0xe9: { const uint32_t d = fetch(size_); ip = uint16_t(ip + d); break; }
        case 0xea: { const uint32_t off = fetch(size_); far_jump(uint16_t(fetch(2)), off); break; }
        case 0xeb: branch(true); break;
        case 0xf4: halted = true; break;
        case 0xf5: f ^= CF; break;
        case 0xf6: case 0xf7: decode(); group3(n); break;
        case 0xf8: flag(CF, false); break;
        case 0xf9: flag(CF, true); break;
        case 0xfa: flag(IF, false); break;
        case 0xfb: if (!(f & IF)) shadow = true; flag(IF, true); break;
        case 0xfc: flag(DF, false); break;
        case 0xfd: flag(DF, true); break;
        case 0xfe: case 0xff: {
            decode();
            const int kind = reg();
            if (kind > 1 && (n == 1 || kind == 7 || ((kind == 3 || kind == 5) && direct()))) { fault(6); break; }
            const uint32_t v = rm(n);
            if (kind < 2) rm(n, incdec(v, n, kind));
            else if (kind == 2) { push(ip, size_); ip = uint16_t(v); }
            else if (kind == 4) ip = uint16_t(v);
            else if (kind == 6) push(v, size_);
            else {
                const uint16_t seg = uint16_t(load(ea_seg_, ea_off_ + uint32_t(size_), 2));
                if (kind == 3) { push(s[CS], size_); push(ip, size_); }
                far_jump(seg, v);
            }
            break;
        }
        default: fault(6); break; // 63, D6, F1
        }
    }

    void decimal(bool subtract) {
        uint8_t al = uint8_t(r[AX]);
        const uint8_t old = al;
        const bool carry = f & CF, low = (al & 15) > 9 || (f & AF), high = old > 0x99 || carry;
        if (low) al = uint8_t(subtract ? al - 6 : al + 6);
        if (high) al = uint8_t(subtract ? al - 0x60 : al + 0x60);
        put(AX, 1, al);
        flag(AF, low);
        flag(CF, high || (subtract && low && old < 6));
        result_flags(al, 1);
    }
};

} // namespace courier_board
