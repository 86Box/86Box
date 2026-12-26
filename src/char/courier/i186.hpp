/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the 80186's instructions.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// An 80186-family processor: the instruction set and nothing around it.
// `Bus` supplies read8/16, write8/16, in and out.
#pragma once
#include <cstdint>

namespace courier_board {

template <class Bus>
class I186 {
public:
    enum { AX, CX, DX, BX, SP, BP, SI, DI };
    enum { ES, CS, SS, DS };
    enum : uint16_t { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, TF = 256, IF = 512, DF = 1024, OF = 2048 };

    uint16_t r[8]{}, s[4]{}, ip = 0, f = 2;
    bool halted = false;
    bool shadow = false;      // the instruction after STI or a load of SS
    bool escape_trap = false; // RELREG's ET bit
    uint64_t faults = 0;

    explicit I186(Bus &bus) : bus_(bus) {}

    void reset() {
        for (auto &x : r) x = 0;
        s[ES] = s[SS] = s[DS] = 0;
        s[CS] = 0xffff;
        ip = 0;
        f = 2;
        halted = shadow = false;
    }

    void interrupt(unsigned vector) {
        halted = false;
        push(f | 0xf000);
        push(s[CS]);
        push(ip);
        f &= ~(IF | TF);
        ip = bus_.read16(vector * 4);
        s[CS] = bus_.read16(vector * 4 + 2);
    }

    void step() {
        shadow = false;
        start_ = ip;
        seg_ = -1;
        int rep = 0;
        uint8_t op = fetch();
        // The part would go on for ever in a segment full of prefixes.
        for (int prefixes = 0;; op = fetch()) {
            if (++prefixes > 64) { fault(6); return; }
            if (op == 0x26 || op == 0x2e || op == 0x36 || op == 0x3e) seg_ = (op >> 3) & 3;
            else if (op == 0xf2 || op == 0xf3) rep = op;
            else if (op != 0xf0) break;
        }
        execute(op, rep);
    }

private:
    Bus &bus_;
    uint16_t start_ = 0, ea_seg_ = 0, ea_off_ = 0;
    int seg_ = -1;
    uint8_t modrm_ = 0;

    static uint32_t linear(uint16_t seg, uint16_t off) { return (uint32_t(seg) * 16 + off) & 0xfffff; }
    uint8_t  load8(uint16_t seg, uint16_t off) { return bus_.read8(linear(seg, off)); }
    uint16_t load16(uint16_t seg, uint16_t off) { return bus_.read16(linear(seg, off)); }
    void store8(uint16_t seg, uint16_t off, uint8_t v) { bus_.write8(linear(seg, off), v); }
    void store16(uint16_t seg, uint16_t off, uint16_t v) { bus_.write16(linear(seg, off), v); }
    uint8_t fetch() { return bus_.read8(linear(s[CS], ip++)); }
    uint16_t fetch16() { uint16_t lo = fetch(); return uint16_t(lo | fetch() << 8); }
    void push(uint16_t v) { r[SP] -= 2; store16(s[SS], r[SP], v); }
    uint16_t pop() { uint16_t v = load16(s[SS], r[SP]); r[SP] += 2; return v; }
    uint16_t data_seg() const { return s[seg_ < 0 ? DS : seg_]; }

    uint32_t get(int k, int n) const { return n == 2 ? r[k] : (r[k & 3] >> (k & 4 ? 8 : 0)) & 0xff; }
    void put(int k, int n, uint32_t v) {
        if (n == 2) r[k] = uint16_t(v);
        else if (k & 4) r[k & 3] = uint16_t((r[k & 3] & 0x00ff) | (v & 0xff) << 8);
        else r[k] = uint16_t((r[k] & 0xff00) | (v & 0xff));
    }

    // ModRM: the address is worked out once, so that a read-modify-write
    // touches the same place twice.
    void decode() {
        modrm_ = fetch();
        const int mod = modrm_ >> 6, rm = modrm_ & 7;
        if (mod == 3) return;
        uint16_t off = 0;
        bool stack = false;
        switch (rm) {
        case 0: off = r[BX] + r[SI]; break;
        case 1: off = r[BX] + r[DI]; break;
        case 2: off = r[BP] + r[SI]; stack = true; break;
        case 3: off = r[BP] + r[DI]; stack = true; break;
        case 4: off = r[SI]; break;
        case 5: off = r[DI]; break;
        case 6: if (mod) { off = r[BP]; stack = true; } else off = fetch16(); break;
        case 7: off = r[BX]; break;
        }
        if (mod == 1) off += int8_t(fetch());
        else if (mod == 2) off += fetch16();
        ea_off_ = off;
        ea_seg_ = seg_ >= 0 ? s[seg_] : s[stack ? SS : DS];
    }
    int reg() const { return (modrm_ >> 3) & 7; }
    bool direct() const { return modrm_ >= 0xc0; }
    uint32_t rm(int n) { return direct() ? get(modrm_ & 7, n) : n == 2 ? load16(ea_seg_, ea_off_) : load8(ea_seg_, ea_off_); }
    void rm(int n, uint32_t v) {
        if (direct()) put(modrm_ & 7, n, v);
        else if (n == 2) store16(ea_seg_, ea_off_, uint16_t(v));
        else store8(ea_seg_, ea_off_, uint8_t(v));
    }

    void result_flags(uint32_t v, int n) {
        f &= ~(PF | ZF | SF);
        if (!(v & (n == 1 ? 0xffu : 0xffffu))) f |= ZF;
        if (v & (n == 1 ? 0x80u : 0x8000u)) f |= SF;
        if (!__builtin_parity(v & 0xff)) f |= PF;
    }
    uint32_t logic(uint32_t v, int n) {
        v &= n == 1 ? 0xffu : 0xffffu;
        f &= ~(CF | OF | AF);
        result_flags(v, n);
        return v;
    }
    uint32_t alu(int op, uint32_t a, uint32_t b, int n) {
        const uint32_t mask = n == 1 ? 0xffu : 0xffffu, sign = n == 1 ? 0x80u : 0x8000u;
        if (op == 1) return logic(a | b, n);
        if (op == 4) return logic(a & b, n);
        if (op == 6) return logic(a ^ b, n);
        const uint32_t carry = (op == 2 || op == 3) ? f & CF : 0;
        const bool add = op == 0 || op == 2;
        const uint32_t wide = add ? a + b + carry : a - b - carry, v = wide & mask;
        f &= ~(CF | OF | AF);
        if (wide & (mask + 1)) f |= CF;
        if ((add ? ~(a ^ b) & (a ^ v) : (a ^ b) & (a ^ v)) & sign) f |= OF;
        if ((a ^ b ^ v) & 16) f |= AF;
        result_flags(v, n);
        return v;
    }
    uint32_t incdec(uint32_t v, int n, bool down) {
        const uint16_t carry = f & CF;
        v = alu(down ? 5 : 0, v, 1, n);
        f = uint16_t((f & ~CF) | carry);
        return v;
    }
    bool condition(int c) const {
        bool t = false;
        switch (c >> 1) {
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
    void branch(bool taken) { const int8_t d = int8_t(fetch()); if (taken) ip += d; }

    // Traps leave the address of the instruction that caused them.
    void fault(unsigned vector) { ++faults; ip = start_; interrupt(vector); }

    void shift(int n, unsigned count) {
        count &= 31;
        uint32_t v = rm(n);
        if (!count) return;
        const unsigned bits = n * 8;
        const uint32_t mask = n == 1 ? 0xffu : 0xffffu, sign = n == 1 ? 0x80u : 0x8000u, before = v;
        uint32_t carry = f & CF;
        const int kind = reg();
        for (unsigned i = 0; i < count; ++i) {
            const uint32_t top = (v & sign) ? 1 : 0, low = v & 1;
            switch (kind) {
            case 0: v = (v << 1 | top) & mask; carry = top; break;
            case 1: v = v >> 1 | low << (bits - 1); carry = low; break;
            case 2: v = (v << 1 | carry) & mask; carry = top; break;
            case 3: v = v >> 1 | carry << (bits - 1); carry = low; break;
            case 5: v >>= 1; carry = low; break;
            case 7: v = v >> 1 | (v & sign); carry = low; break;
            default: v = (v << 1) & mask; carry = top; break;
            }
        }
        f = uint16_t((f & ~(CF | OF)) | carry);
        const uint32_t top = (v & sign) ? 1 : 0;
        bool overflow = false;
        switch (kind) {
        case 0: case 2: case 4: case 6: overflow = top != carry; break;
        case 1: case 3: overflow = top != ((v & (sign >> 1)) ? 1u : 0u); break;
        case 5: overflow = before & sign; break;
        default: break;
        }
        if (overflow) f |= OF;
        if (kind >= 4) result_flags(v, n);
        rm(n, v);
    }

    void group3(int n) {
        const uint32_t v = rm(n), mask = n == 1 ? 0xffu : 0xffffu;
        switch (reg()) {
        case 0: case 1: logic(v & (n == 2 ? fetch16() : fetch()), n); break;
        case 2: rm(n, ~v & mask); break;
        case 3: rm(n, alu(5, 0, v, n)); break;
        case 4: case 5: {
            int32_t p;
            bool wide;
            if (reg() == 4) {
                const uint32_t u = get(AX, n) * v;
                p = int32_t(u);
                wide = u > mask;
            } else if (n == 1) { p = int8_t(r[AX]) * int8_t(v); wide = p != int8_t(p); }
            else { p = int16_t(r[AX]) * int16_t(v); wide = p != int16_t(p); }
            r[AX] = uint16_t(p);
            if (n == 2) r[DX] = uint16_t(uint32_t(p) >> 16);
            f = uint16_t((f & ~(CF | OF)) | (wide ? CF | OF : 0));
            break;
        }
        case 6: {
            const uint32_t d = n == 1 ? r[AX] : uint32_t(r[DX]) << 16 | r[AX];
            if (!v || d / v > mask) { fault(0); return; }
            if (n == 1) r[AX] = uint16_t(d / v | (d % v) << 8);
            else { r[AX] = uint16_t(d / v); r[DX] = uint16_t(d % v); }
            break;
        }
        case 7: {
            const int64_t d = n == 1 ? int16_t(r[AX]) : int32_t(uint32_t(r[DX]) << 16 | r[AX]);
            const int64_t by = n == 1 ? int8_t(v) : int16_t(v), limit = n == 1 ? 127 : 32767;
            if (!by || d / by > limit || d / by < -limit - 1) { fault(0); return; }
            const int64_t q = d / by, m = d % by;
            if (n == 1) r[AX] = uint16_t((q & 0xff) | (m & 0xff) << 8);
            else { r[AX] = uint16_t(q); r[DX] = uint16_t(m); }
            break;
        }
        }
    }

    void string(uint8_t op, int rep) {
        // One element per step, so an interrupt can come between two of them.
        if (rep && !r[CX]) return;
        const int n = op & 1 ? 2 : 1;
        const uint16_t d = uint16_t(f & DF ? -n : n);
        bool compare = false;
        auto source = [&] { uint32_t v = n == 2 ? load16(data_seg(), r[SI]) : load8(data_seg(), r[SI]); r[SI] += d; return v; };
        auto store = [&](uint32_t v) { if (n == 2) store16(s[ES], r[DI], uint16_t(v)); else store8(s[ES], r[DI], uint8_t(v)); r[DI] += d; };
        auto target = [&] { uint32_t v = n == 2 ? load16(s[ES], r[DI]) : load8(s[ES], r[DI]); r[DI] += d; return v; };
        switch (op & 0xfe) {
        case 0x6c: store(bus_.in(r[DX], n)); break;
        case 0x6e: bus_.out(r[DX], uint16_t(source()), n); break;
        case 0xa4: store(source()); break;
        case 0xa6: { const uint32_t a = source(); alu(7, a, target(), n); compare = true; break; }
        case 0xaa: store(get(AX, n)); break;
        case 0xac: put(AX, n, source()); break;
        case 0xae: alu(7, get(AX, n), target(), n); compare = true; break;
        }
        if (rep && --r[CX] && (!compare || bool(f & ZF) == (rep == 0xf3))) ip = start_;
    }

    void execute(uint8_t op, int rep) {
        if (op < 0x40 && (op & 7) < 6) {
            const int kind = op >> 3, n = op & 1 ? 2 : 1;
            if ((op & 7) >= 4) {
                const uint32_t v = alu(kind, get(AX, n), n == 2 ? fetch16() : fetch(), n);
                if (kind != 7) put(AX, n, v);
                return;
            }
            decode();
            const uint32_t a = rm(n), b = get(reg(), n);
            const uint32_t v = op & 2 ? alu(kind, b, a, n) : alu(kind, a, b, n);
            if (kind != 7) { if (op & 2) put(reg(), n, v); else rm(n, v); }
            return;
        }
        if (op >= 0x40 && op < 0x50) { r[op & 7] = uint16_t(incdec(r[op & 7], 2, op & 8)); return; }
        if (op >= 0x70 && op < 0x80) { branch(condition(op & 15)); return; }
        if (op >= 0xb0 && op < 0xc0) { if (op & 8) r[op & 7] = fetch16(); else put(op & 7, 1, fetch()); return; }
        const int n = op & 1 ? 2 : 1;
        switch (op) {
        case 0x06: case 0x0e: case 0x16: case 0x1e: push(s[op >> 3]); break;
        case 0x07: case 0x1f: s[op >> 3] = pop(); break;
        case 0x17: s[SS] = pop(); shadow = true; break;
        case 0x27: case 0x2f: decimal(op == 0x2f); break;
        case 0x37: case 0x3f: {
            const bool adjust = (r[AX] & 15) > 9 || (f & AF);
            if (adjust) {
                const int d = op == 0x37 ? 1 : -1;
                const uint8_t al = uint8_t(r[AX] + 6 * d), ah = uint8_t((r[AX] >> 8) + d);
                r[AX] = uint16_t(ah << 8 | al);
            }
            r[AX] &= 0xff0f;
            f = uint16_t((f & ~(AF | CF)) | (adjust ? AF | CF : 0));
            break;
        }
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x55: case 0x56: case 0x57: push(r[op & 7]); break;
        case 0x54: push(uint16_t(r[SP] - 2)); break; // before the 286, the new value
        case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f: {
            const uint16_t v = pop();
            r[op & 7] = v;
            break;
        }
        case 0x60: { const uint16_t sp = r[SP]; for (int k = AX; k <= DI; ++k) push(k == SP ? sp : r[k]); break; }
        case 0x61: for (int k = DI; k >= AX; --k) { const uint16_t v = pop(); if (k != SP) r[k] = v; } break;
        case 0x62: {
            decode();
            const int16_t v = int16_t(r[reg()]);
            if (v < int16_t(load16(ea_seg_, ea_off_)) || v > int16_t(load16(ea_seg_, uint16_t(ea_off_ + 2)))) fault(5);
            break;
        }
        case 0x68: push(fetch16()); break;
        case 0x6a: push(uint16_t(int8_t(fetch()))); break;
        case 0x69: case 0x6b: {
            decode();
            const int32_t a = int16_t(rm(2)), b = op == 0x69 ? int16_t(fetch16()) : int8_t(fetch()), p = a * b;
            r[reg()] = uint16_t(p);
            f = uint16_t((f & ~(CF | OF)) | (p != int16_t(p) ? CF | OF : 0));
            break;
        }
        case 0x6c: case 0x6d: case 0x6e: case 0x6f: case 0xa4: case 0xa5: case 0xa6: case 0xa7:
        case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf: string(op, rep); break;
        case 0x80: case 0x81: case 0x82: case 0x83: {
            decode();
            const uint32_t a = rm(n), b = op == 0x81 ? fetch16() : op == 0x83 ? uint16_t(int8_t(fetch())) : fetch();
            const uint32_t v = alu(reg(), a, b, n);
            if (reg() != 7) rm(n, v);
            break;
        }
        case 0x84: case 0x85: decode(); logic(rm(n) & get(reg(), n), n); break;
        case 0x86: case 0x87: { decode(); const uint32_t v = rm(n); rm(n, get(reg(), n)); put(reg(), n, v); break; }
        case 0x88: case 0x89: decode(); rm(n, get(reg(), n)); break;
        case 0x8a: case 0x8b: decode(); put(reg(), n, rm(n)); break;
        case 0x8c: decode(); rm(2, s[reg() & 3]); break;
        case 0x8d: decode(); if (direct()) { fault(6); break; } r[reg()] = ea_off_; break;
        case 0x8e: decode(); s[reg() & 3] = uint16_t(rm(2)); shadow = (reg() & 3) == SS; break;
        case 0x8f: { const uint16_t v = pop(); decode(); rm(2, v); break; }
        case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
            const uint16_t v = r[AX]; r[AX] = r[op & 7]; r[op & 7] = v; break;
        }
        case 0x98: r[AX] = uint16_t(int8_t(r[AX])); break;
        case 0x99: r[DX] = r[AX] & 0x8000 ? 0xffff : 0; break;
        case 0x9a: { const uint16_t off = fetch16(), seg = fetch16(); push(s[CS]); push(ip); s[CS] = seg; ip = off; break; }
        case 0x9b: break;
        case 0x9c: push(f | 0xf000); break; // the top four always read as ones
        case 0x9d: f = uint16_t((pop() & 0x0fd5) | 2); break;
        case 0x9e: f = uint16_t((f & 0xff00) | ((r[AX] >> 8) & 0xd5) | 2); break;
        case 0x9f: put(4, 1, f); break;
        case 0xa0: case 0xa1: { const uint16_t off = fetch16(); put(AX, n, n == 2 ? load16(data_seg(), off) : load8(data_seg(), off)); break; }
        case 0xa2: store8(data_seg(), fetch16(), uint8_t(r[AX])); break;
        case 0xa3: store16(data_seg(), fetch16(), r[AX]); break;
        case 0xa8: logic(r[AX] & fetch(), 1); break;
        case 0xa9: logic(r[AX] & fetch16(), 2); break;
        case 0xc0: case 0xc1: { decode(); const uint8_t count = fetch(); shift(n, count); break; }
        case 0xd0: case 0xd1: decode(); shift(n, 1); break;
        case 0xd2: case 0xd3: decode(); shift(n, r[CX] & 0xff); break;
        case 0xc2: { const uint16_t extra = fetch16(); ip = pop(); r[SP] += extra; break; }
        case 0xc3: ip = pop(); break;
        case 0xc4: case 0xc5:
            decode();
            if (direct()) { fault(6); break; }
            { const uint16_t off = load16(ea_seg_, ea_off_), seg = load16(ea_seg_, uint16_t(ea_off_ + 2));
              r[reg()] = off; s[op == 0xc4 ? ES : DS] = seg; }
            break;
        case 0xc6: decode(); rm(1, fetch()); break;
        case 0xc7: decode(); rm(2, fetch16()); break;
        case 0xc8: {
            const uint16_t size = fetch16();
            const int level = fetch() & 31;
            push(r[BP]);
            const uint16_t frame = r[SP];
            for (int i = 1; i < level; ++i) { r[BP] -= 2; push(load16(s[SS], r[BP])); }
            if (level) push(frame);
            r[BP] = frame;
            r[SP] -= size;
            break;
        }
        case 0xc9: r[SP] = r[BP]; r[BP] = pop(); break;
        case 0xca: { const uint16_t extra = fetch16(); ip = pop(); s[CS] = pop(); r[SP] += extra; break; }
        case 0xcb: ip = pop(); s[CS] = pop(); break;
        case 0xcc: interrupt(3); break;
        case 0xcd: { const uint8_t vector = fetch(); interrupt(vector); break; }
        case 0xce: if (f & OF) interrupt(4); break;
        case 0xcf: ip = pop(); s[CS] = pop(); f = uint16_t((pop() & 0x0fd5) | 2); break;
        case 0xd4: {
            const uint8_t base = fetch(), al = uint8_t(r[AX]);
            if (!base) { fault(0); break; }
            r[AX] = uint16_t((al / base) << 8 | al % base);
            result_flags(r[AX], 1);
            break;
        }
        case 0xd5: {
            const uint8_t base = fetch();
            r[AX] = uint8_t(r[AX] + (r[AX] >> 8) * base);
            result_flags(r[AX], 1);
            break;
        }
        case 0xd7: put(AX, 1, load8(data_seg(), uint16_t(r[BX] + (r[AX] & 0xff)))); break;
        case 0xd8: case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde: case 0xdf:
            if (escape_trap) { fault(7); break; }
            decode();
            if (!direct()) rm(2);
            break;
        case 0xe0: --r[CX]; branch(r[CX] && !(f & ZF)); break;
        case 0xe1: --r[CX]; branch(r[CX] && (f & ZF)); break;
        case 0xe2: --r[CX]; branch(r[CX] != 0); break;
        case 0xe3: branch(!r[CX]); break;
        case 0xe4: case 0xe5: put(AX, n, bus_.in(fetch(), n)); break;
        case 0xe6: case 0xe7: bus_.out(fetch(), uint16_t(get(AX, n)), n); break;
        case 0xec: case 0xed: put(AX, n, bus_.in(r[DX], n)); break;
        case 0xee: case 0xef: bus_.out(r[DX], uint16_t(get(AX, n)), n); break;
        case 0xe8: { const uint16_t d = fetch16(); push(ip); ip += d; break; }
        case 0xe9: { const uint16_t d = fetch16(); ip += d; break; }
        case 0xea: { const uint16_t off = fetch16(); s[CS] = fetch16(); ip = off; break; }
        case 0xeb: branch(true); break;
        case 0xf4: halted = true; break;
        case 0xf5: f ^= CF; break;
        case 0xf6: case 0xf7: decode(); group3(n); break;
        case 0xf8: f &= ~CF; break;
        case 0xf9: f |= CF; break;
        case 0xfa: f &= ~IF; break;
        case 0xfb: if (!(f & IF)) shadow = true; f |= IF; break;
        case 0xfc: f &= ~DF; break;
        case 0xfd: f |= DF; break;
        case 0xfe: case 0xff: {
            decode();
            const int kind = reg();
            if (kind > 1 && (n == 1 || kind == 7 || ((kind == 3 || kind == 5) && direct()))) { fault(6); break; }
            const uint32_t v = rm(n);
            if (kind < 2) rm(n, incdec(v, n, kind));
            else if (kind == 2) { push(ip); ip = uint16_t(v); }
            else if (kind == 4) ip = uint16_t(v);
            else if (kind == 6) push(uint16_t(v));
            else {
                const uint16_t seg = load16(ea_seg_, uint16_t(ea_off_ + 2));
                if (kind == 3) { push(s[CS]); push(ip); }
                s[CS] = seg;
                ip = uint16_t(v);
            }
            break;
        }
        default: fault(6); break; // 0F, 63-67, F1 and so on
        }
    }

    void decimal(bool subtract) {
        uint8_t al = uint8_t(r[AX]);
        const uint8_t old = al;
        const bool carry = f & CF, low = (al & 15) > 9 || (f & AF), high = old > 0x99 || carry;
        if (low) al = uint8_t(subtract ? al - 6 : al + 6);
        if (high) al = uint8_t(subtract ? al - 0x60 : al + 0x60);
        put(AX, 1, al);
        const bool borrow = subtract && low && old < 6;
        f = uint16_t((f & ~(AF | CF)) | (low ? AF : 0) | (high || borrow ? CF : 0));
        result_flags(al, 1);
    }
};

} // namespace courier_board
