// license:BSD-3-Clause
// copyright-holders:Steve Ellenoff, Manuel Abadia, Couriersud
/*****************************************************************************
 *
 * Portable MCS-51 Family Emulator (adapted from MAME for 86Box)
 * Copyright Steve Ellenoff
 *
 *****************************************************************************/

#include <algorithm>
#include <cstdint>
#include <cstring>
#include "mcs51.h"

using u8  = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using s8  = int8_t;
using s16 = int16_t;
using offs_t = uint32_t;

static constexpr u8 BIT(u32 v, int b) { return static_cast<u8>((v >> b) & 1U); }

enum {
    V_RESET = 0x000,
    V_IE0   = 0x003,
    V_TF0   = 0x00b,
    V_IE1   = 0x013,
    V_TF1   = 0x01b,
    V_RITI  = 0x023
};

enum {
    PSW_CY = 7,
    PSW_AC = 6,
    PSW_FO = 5,
    PSW_RS = 3,
    PSW_OV = 2,
    PSW_P  = 0
};

enum {
    IE_A  = 7,
    IE_T2 = 6,
    IE_S  = 4,
    IE_T1 = 3,
    IE_X1 = 2,
    IE_T0 = 1,
    IE_X0 = 0
};

enum {
    TCON_TF1 = 7,
    TCON_TR1 = 6,
    TCON_TF0 = 5,
    TCON_TR0 = 4,
    TCON_IE1 = 3,
    TCON_IT1 = 2,
    TCON_IE0 = 1,
    TCON_IT0 = 0
};

enum {
    SCON_SM0 = 7,
    SCON_SM1 = 6,
    SCON_SM2 = 5,
    SCON_REN = 4,
    SCON_TB8 = 3,
    SCON_RB8 = 2,
    SCON_TI  = 1,
    SCON_RI  = 0
};

enum {
    TMOD_GATE1 = 7,
    TMOD_CT1   = 6,
    TMOD_M1_1  = 5,
    TMOD_M1_0  = 4,
    TMOD_GATE0 = 3,
    TMOD_CT0   = 2,
    TMOD_M0_1  = 1,
    TMOD_M0_0  = 0
};

enum {
    PCON_SMOD = 7,
    PCON_GF1  = 3,
    PCON_GF0  = 2,
    PCON_PD   = 1,
    PCON_IDL  = 0
};

enum serial_state : u8 {
    SIO_IDLE,
    SIO_START_LE,
    SIO_START,
    SIO_DATA0,
    SIO_DATA1,
    SIO_DATA2,
    SIO_DATA3,
    SIO_DATA4,
    SIO_DATA5,
    SIO_DATA6,
    SIO_DATA7,
    SIO_DATA8,
    SIO_STOP
};

struct mcs51_t {
    mcs51_callbacks_t cb{};

    u16 m_ppc = 0;
    u16 m_pc = 0;
    u8  m_rwm = 0;
    int m_inst_cycles = 0;
    u32 m_last_line_state = 0;
    int m_t0_cnt = 0;
    int m_t1_cnt = 0;
    int m_cur_irq_prio = -1;
    u8  m_irq_active = 0;
    u8  m_irq_prio[8]{};
    u16 m_irq_delayed = 0;
    u8  m_forced_inputs[4]{};
    u8  m_last_op = 0;
    u8  m_last_bit = 0;
    int m_icount = 0;
    u8  m_rtemp = 0;

    struct {
        u8  data_out = 0;
        u8  data_in = 0;
        u8  txbit = SIO_IDLE;
        u8  txd = 1;
        u8  rxbit = SIO_IDLE;
        u8  rxb8 = 0;
        int smod_div = 0;
        int rx_clk = 0;
        int tx_clk = 0;
    } m_uart{};

    u16 m_dptr = 0;
    u8  m_acc = 0, m_psw = 0, m_b = 0, m_sp = 0, m_pcon = 0, m_tcon = 0, m_tmod = 0, m_scon = 0, m_sbuf = 0, m_ie = 0, m_ip = 0;
    u8  m_p0 = 0xff, m_p1 = 0xff, m_p2 = 0xff, m_p3 = 0xff;
    u8  m_tl0 = 0, m_tl1 = 0, m_th0 = 0, m_th1 = 0;
    u8  m_internal_ram[128]{};

    static const u8 mcs51_cycles[256];
    static const u8 parity_value[256];

    template<int bit> void set_bit(u8 &reg, bool state) {
        if (state) reg |= (1u << bit);
        else       reg &= ~(1u << bit);
    }

    void set_cy (bool state) { set_bit<PSW_CY>(m_psw, state); }
    void set_ac (bool state) { set_bit<PSW_AC>(m_psw, state); }
    void set_fo (bool state) { set_bit<PSW_FO>(m_psw, state); }
    void set_rs (u8 state)   { m_psw = (m_psw & ~(3 << PSW_RS)) | (state << PSW_RS); }
    void set_ov (bool state) { set_bit<PSW_OV>(m_psw, state); }
    void set_p  (bool state) { set_bit<PSW_P >(m_psw, state); }

    void set_tf1(bool state) { set_bit<TCON_TF1>(m_tcon, state); }
    void set_tr1(bool state) { set_bit<TCON_TR1>(m_tcon, state); }
    void set_tf0(bool state) { set_bit<TCON_TF0>(m_tcon, state); }
    void set_tr0(bool state) { set_bit<TCON_TR0>(m_tcon, state); }
    void set_ie1(bool state) { set_bit<TCON_IE1>(m_tcon, state); }
    void set_it1(bool state) { set_bit<TCON_IT1>(m_tcon, state); }
    void set_ie0(bool state) { set_bit<TCON_IE0>(m_tcon, state); }
    void set_it0(bool state) { set_bit<TCON_IT0>(m_tcon, state); }

    void set_rb8(bool state) { set_bit<SCON_RB8>(m_scon, state); }
    void set_ti (bool state) { set_bit<SCON_TI >(m_scon, state); }
    void set_ri (bool state) { set_bit<SCON_RI >(m_scon, state); }

    u8   prog_r(u16 addr) const { return cb.read_code ? cb.read_code(cb.priv, addr) : 0xff; }
    u8   xdata_r(u16 addr) const { return cb.read_xdata ? cb.read_xdata(cb.priv, addr) : 0xff; }
    void xdata_w(u16 addr, u8 val) const { if (cb.write_xdata) cb.write_xdata(cb.priv, addr, val); }
    u8   port_in(int port) const { return cb.read_port ? cb.read_port(cb.priv, port) : 0xff; }
    void port_out(int port, u8 val) const { if (cb.write_port) cb.write_port(cb.priv, port, val); }

    u8   iram_r(offs_t offset) const { return m_internal_ram[offset & 0x7f]; }
    void iram_w(offs_t offset, u8 data) { m_internal_ram[offset & 0x7f] = data; }

    u8 read_direct(u8 r) { return r < 0x80 ? iram_r(r) : sfr_r(r); }
    void write_direct(u8 r, u8 data) { if (r < 0x80) iram_w(r, data); else sfr_w(r, data); }

    u8 sfr_r(u8 r) {
        switch (r) {
            case 0x80: return m_rwm ? m_p0 : ((m_p0 | m_forced_inputs[0]) & port_in(0));
            case 0x81: return m_sp;
            case 0x82: return m_dptr & 0xff;
            case 0x83: return (m_dptr >> 8) & 0xff;
            case 0x87: return m_pcon;
            case 0x88: return m_tcon;
            case 0x89: return m_tmod;
            case 0x8a: return m_tl0;
            case 0x8b: return m_tl1;
            case 0x8c: return m_th0;
            case 0x8d: return m_th1;
            case 0x90: return m_rwm ? m_p1 : ((m_p1 | m_forced_inputs[1]) & port_in(1));
            case 0x98: return m_scon;
            case 0x99: return m_sbuf;
            case 0xa0: return m_rwm ? m_p2 : ((m_p2 | m_forced_inputs[2]) & port_in(2));
            case 0xa8: return m_ie;
            case 0xb0:
                return m_rwm ? m_p3 :
                    ((m_p3 | m_forced_inputs[3]) & port_in(3)
                     & ~(BIT(m_last_line_state, MCS51_INT0_LINE) ? 4 : 0)
                     & ~(BIT(m_last_line_state, MCS51_INT1_LINE) ? 8 : 0)
                     & ~(BIT(m_last_line_state, MCS51_T0_LINE) ? 0x10 : 0)
                     & ~(BIT(m_last_line_state, MCS51_T1_LINE) ? 0x20 : 0));
            case 0xb8: return m_ip;
            case 0xd0: return m_psw;
            case 0xe0: return m_acc;
            case 0xf0: return m_b;
            default:   return 0xff;
        }
    }

    void sfr_w(u8 r, u8 data) {
        switch (r) {
            case 0x80: m_p0 = data; port_out(0, m_p0); break;
            case 0x81: m_sp = data; break;
            case 0x82: m_dptr = (m_dptr & 0xff00) | data; break;
            case 0x83: m_dptr = (m_dptr & 0x00ff) | (static_cast<u16>(data) << 8); break;
            case 0x87: m_pcon = data; break;
            case 0x88: m_tcon = data; break;
            case 0x89: m_tmod = data; break;
            case 0x8a: m_tl0 = data; break;
            case 0x8b: m_tl1 = data; break;
            case 0x8c: m_th0 = data; break;
            case 0x8d: m_th1 = data; break;
            case 0x90: m_p1 = data; port_out(1, m_p1); break;
            case 0x98:
                m_scon = data;
                if ((m_scon & 0xc0) == 0)
                    m_uart.rxbit = SIO_IDLE;
                break;
            case 0x99:
                m_uart.data_out = data;
                m_uart.txbit = SIO_START;
                break;
            case 0xa0: m_p2 = data; port_out(2, m_p2); break;
            case 0xa8:
                m_ie = data;
                m_irq_delayed = 0xffff;
                break;
            case 0xb0:
                m_p3 = data;
                port_out(3, m_uart.txd ? m_p3 : (m_p3 & ~0x02));
                break;
            case 0xb8:
                m_ip = data;
                update_irq_prio();
                m_irq_delayed = 0xffff;
                break;
            case 0xd0: m_psw = data; break;
            case 0xe0: acc_w(data); break;
            case 0xf0: m_b = data; break;
            default:   break;
        }
    }

    offs_t external_ram_iaddr(offs_t offset, offs_t mem_mask) const {
        if (mem_mask == 0x00ff)
            return (offset & 0x00ff) | (static_cast<u32>(m_p2) << 8);
        return offset;
    }

    void clear_current_irq() {
        if (m_cur_irq_prio >= 0)
            m_irq_active &= ~(1u << m_cur_irq_prio);
        if (m_irq_active & 4)      m_cur_irq_prio = 2;
        else if (m_irq_active & 2) m_cur_irq_prio = 1;
        else if (m_irq_active & 1) m_cur_irq_prio = 0;
        else                       m_cur_irq_prio = -1;
    }

    void transmit(int state) {
        if (m_uart.txd != state) {
            m_uart.txd = static_cast<u8>(state);
            if (BIT(m_p3, 1))
                port_out(3, state ? m_p3 : (m_p3 & ~0x02));
        }
    }

    void handle_8bit_uart_clock(int source) {
        if (source == 1) {
            m_uart.tx_clk += !m_uart.smod_div;
            m_uart.rx_clk += !m_uart.smod_div;
        }
    }

    void transmit_receive(int source) {
        int mode = (BIT(m_scon, SCON_SM0) << 1) | BIT(m_scon, SCON_SM1);

        if (source == 1)
            m_uart.smod_div = (m_uart.smod_div + 1) & !BIT(m_pcon, PCON_SMOD);

        switch (mode) {
            case 0:
                if (source == 0) {
                    switch (m_uart.txbit) {
                        case SIO_IDLE: break;
                        case SIO_START:
                            m_uart.txbit = SIO_DATA0;
                            break;
                        case SIO_DATA0: case SIO_DATA1: case SIO_DATA2: case SIO_DATA3:
                        case SIO_DATA4: case SIO_DATA5: case SIO_DATA6: case SIO_DATA7:
                            transmit(BIT(m_uart.data_out, m_uart.txbit - SIO_DATA0));
                            if (m_uart.txbit == SIO_DATA7)
                                m_uart.txbit = SIO_STOP;
                            else
                                m_uart.txbit++;
                            break;
                        case SIO_STOP:
                            set_ti(1);
                            m_uart.txbit = SIO_IDLE;
                            break;
                    }
                }
                return;
            case 1:
            case 3:
                if (source == 1)
                    handle_8bit_uart_clock(source);
                break;
            case 2:
                if (source == 0) {
                    m_uart.tx_clk += BIT(m_pcon, PCON_SMOD) ? 2 : 1;
                    m_uart.rx_clk += BIT(m_pcon, PCON_SMOD) ? 2 : 1;
                }
                break;
        }

        if (m_uart.tx_clk >= 16) {
            m_uart.tx_clk &= 0x0f;
            switch (m_uart.txbit) {
                case SIO_IDLE:
                    transmit(1);
                    break;
                case SIO_START:
                    transmit(0);
                    m_uart.txbit = SIO_DATA0;
                    break;
                case SIO_DATA0: case SIO_DATA1: case SIO_DATA2: case SIO_DATA3:
                case SIO_DATA4: case SIO_DATA5: case SIO_DATA6: case SIO_DATA7:
                    transmit(BIT(m_uart.data_out, m_uart.txbit - SIO_DATA0));
                    if (mode == 1 && m_uart.txbit == SIO_DATA7)
                        m_uart.txbit = SIO_STOP;
                    else
                        m_uart.txbit++;
                    break;
                case SIO_DATA8:
                    transmit(BIT(m_scon, SCON_TB8));
                    m_uart.txbit = SIO_STOP;
                    break;
                case SIO_STOP:
                    transmit(1);
                    set_ti(1);
                    m_uart.txbit = SIO_IDLE;
                    break;
            }
        }

        if (m_uart.rx_clk >= 16 || m_uart.rxbit < SIO_START) {
            m_uart.rx_clk &= 0x0f;
            if (BIT(m_scon, SCON_REN)) {
                int const data = BIT(port_in(3), 0);
                switch (m_uart.rxbit) {
                    case SIO_IDLE:
                        if (data) m_uart.rxbit = SIO_START_LE;
                        break;
                    case SIO_START_LE:
                        if (!data) {
                            m_uart.rxbit = SIO_START;
                            m_uart.rx_clk = 8;
                        }
                        break;
                    case SIO_START:
                        if (!data) {
                            m_uart.data_in = 0;
                            m_uart.rxbit = SIO_DATA0;
                        } else {
                            m_uart.rxbit = SIO_START_LE;
                        }
                        break;
                    case SIO_DATA0: case SIO_DATA1: case SIO_DATA2: case SIO_DATA3:
                    case SIO_DATA4: case SIO_DATA5: case SIO_DATA6: case SIO_DATA7:
                        if (data)
                            m_uart.data_in |= 1u << (m_uart.rxbit - SIO_DATA0);
                        if (mode == 1 && m_uart.rxbit == SIO_DATA7)
                            m_uart.rxbit = SIO_STOP;
                        else
                            m_uart.rxbit++;
                        break;
                    case SIO_DATA8:
                        m_uart.rxb8 = static_cast<u8>(data);
                        m_uart.rxbit = SIO_STOP;
                        break;
                    case SIO_STOP:
                        if (!BIT(m_scon, SCON_RI)) {
                            switch (mode) {
                                case 1:
                                    m_sbuf = m_uart.data_in;
                                    if (!BIT(m_scon, SCON_SM2)) {
                                        set_rb8(data);
                                        set_ri(1);
                                    } else if (data) {
                                        set_ri(1);
                                    }
                                    break;
                                case 2:
                                case 3:
                                    m_sbuf = m_uart.data_in;
                                    set_rb8(m_uart.rxb8);
                                    if (!BIT(m_scon, SCON_SM2) || BIT(m_scon, SCON_RB8))
                                        set_ri(1);
                                    break;
                            }
                        }
                        m_uart.rxbit = data ? SIO_START_LE : SIO_IDLE;
                        break;
                }
            }
        }
    }

    bool timer_running(u32 timer) const {
        return BIT(m_tcon, timer ? TCON_TR1 : TCON_TR0) != 0;
    }

    void update_timer_t0(int cycles) {
        u8 mode = (BIT(m_tmod, TMOD_M0_1) << 1) | BIT(m_tmod, TMOD_M0_0);
        u32 count;
        if (BIT(m_tcon, TCON_TR0)) {
            u32 delta = BIT(m_tmod, TMOD_CT0) ? static_cast<u32>(m_t0_cnt) : static_cast<u32>(cycles);
            m_t0_cnt = 0;
            if (BIT(m_tmod, TMOD_GATE0) && BIT(m_last_line_state, MCS51_INT0_LINE))
                delta = 0;
            u32 overflow = 0;
            switch (mode) {
                case 0:
                    count = (m_th0 << 5) | (m_tl0 & 0x1f);
                    count += delta;
                    overflow = count & 0xffffe000;
                    m_th0 = (count >> 5) & 0xff;
                    m_tl0 = count & 0x1f;
                    break;
                case 1:
                    count = (m_th0 << 8) | m_tl0;
                    count += delta;
                    overflow = count & 0xffff0000;
                    m_th0 = (count >> 8) & 0xff;
                    m_tl0 = count & 0xff;
                    break;
                case 2:
                    count = static_cast<u32>(m_tl0) + delta;
                    overflow = count & 0xffffff00;
                    if (overflow) count += m_th0;
                    m_tl0 = count & 0xff;
                    break;
                case 3:
                    count = static_cast<u32>(m_tl0) + delta;
                    overflow = count & 0xffffff00;
                    m_tl0 = count & 0xff;
                    break;
            }
            if (overflow) set_tf0(1);
        }
        if (mode == 3 && BIT(m_tcon, TCON_TR1)) {
            u32 count_th = static_cast<u32>(m_th0) + static_cast<u32>(cycles);
            u32 ov = count_th & 0xffffff00;
            m_th0 = count_th & 0xff;
            if (ov) set_tf1(1);
        }
    }

    void update_timer_t1(int cycles) {
        u8 mode = (BIT(m_tmod, TMOD_M1_1) << 1) | BIT(m_tmod, TMOD_M1_0);
        u8 mode_0 = (BIT(m_tmod, TMOD_M0_1) << 1) | BIT(m_tmod, TMOD_M0_0);
        u32 count;
        if (mode_0 != 3) {
            if (BIT(m_tcon, TCON_TR1)) {
                u32 delta = BIT(m_tmod, TMOD_CT1) ? static_cast<u32>(m_t1_cnt) : static_cast<u32>(cycles);
                m_t1_cnt = 0;
                if (BIT(m_tmod, TMOD_GATE1) && BIT(m_last_line_state, MCS51_INT1_LINE))
                    delta = 0;
                u32 overflow = 0;
                switch (mode) {
                    case 0:
                        count = (m_th1 << 5) | (m_tl1 & 0x1f);
                        count += delta;
                        overflow = count & 0xffffe000;
                        m_th1 = (count >> 5) & 0xff;
                        m_tl1 = count & 0x1f;
                        break;
                    case 1:
                        count = (m_th1 << 8) | m_tl1;
                        count += delta;
                        overflow = count & 0xffff0000;
                        m_th1 = (count >> 8) & 0xff;
                        m_tl1 = count & 0xff;
                        break;
                    case 2:
                        count = static_cast<u32>(m_tl1) + delta;
                        overflow = count & 0xffffff00;
                        if (overflow) count += m_th1;
                        m_tl1 = count & 0xff;
                        break;
                    case 3:
                        break;
                }
                if (overflow) {
                    set_tf1(1);
                    transmit_receive(1);
                }
            }
        } else {
            u32 delta = static_cast<u32>(cycles);
            m_t1_cnt = 0;
            u32 overflow = 0;
            switch (mode) {
                case 0:
                    count = (m_th1 << 5) | (m_tl1 & 0x1f);
                    count += delta;
                    overflow = count & 0xffffe000;
                    m_th1 = (count >> 5) & 0xff;
                    m_tl1 = count & 0x1f;
                    break;
                case 1:
                    count = (m_th1 << 8) | m_tl1;
                    count += delta;
                    overflow = count & 0xffff0000;
                    m_th1 = (count >> 8) & 0xff;
                    m_tl1 = count & 0xff;
                    break;
                case 2:
                    count = static_cast<u32>(m_tl1) + delta;
                    overflow = count & 0xffffff00;
                    if (overflow) count += m_th1;
                    m_tl1 = count & 0xff;
                    break;
                case 3:
                    break;
            }
            if (overflow) transmit_receive(1);
        }
    }

    void update_irq_prio() {
        for (int i = 0; i < 8; i++)
            m_irq_prio[i] = (m_ip >> i) & 1;
    }

    u16 pending_irq_flags(u16 int_mask) const {
        u16 ints = (BIT(m_tcon, TCON_IE0) |
                    (BIT(m_tcon, TCON_TF0) << 1) |
                    (BIT(m_tcon, TCON_IE1) << 2) |
                    (BIT(m_tcon, TCON_TF1) << 3) |
                    ((BIT(m_scon, SCON_RI) | BIT(m_scon, SCON_TI)) << 4));
        return ints & int_mask;
    }

    void check_irqs() {
        u16 ints = pending_irq_flags(BIT(m_ie, IE_A) ? m_ie : 0);
        ints &= ~m_irq_delayed;
        m_irq_delayed = 0;
        if (!ints) return;

        int source = 0;
        int priority_request = -1;
        for (int i = 0; i < 5; i++) {
            if (!BIT(ints, i)) continue;
            int const priority = m_irq_prio[i];
            if (priority > priority_request) {
                priority_request = priority;
                source = i;
            }
        }
        if (priority_request < 0) return;
        if (m_irq_active && (priority_request <= m_cur_irq_prio)) return;

        u8 const int_vec = static_cast<u8>((source << 3) | 3);
        if (int_vec == V_IE0 && m_last_op == 0x20 && m_last_bit == 0xb2)
            m_pc = m_ppc + 3;
        else if (int_vec == V_IE1 && m_last_op == 0x20 && m_last_bit == 0xb3)
            m_pc = m_ppc + 3;

        prog_r(m_pc);
        push_pc();
        m_pc = int_vec;
        m_cur_irq_prio = priority_request;
        m_irq_active |= static_cast<u8>(1u << priority_request);

        switch (int_vec) {
            case V_IE0: if (BIT(m_tcon, TCON_IT0)) set_ie0(0); break;
            case V_TF0: set_tf0(0); break;
            case V_IE1: if (BIT(m_tcon, TCON_IT1)) set_ie1(0); break;
            case V_TF1: set_tf1(0); break;
            case V_RITI: break;
        }
        m_inst_cycles += 2;
    }

    void burn_cycles(int cycles) {
        while (cycles--) {
            u16 const before = cycles ? 0 : pending_irq_flags(0xffff);
            m_icount--;
            if (cb.tick_cycle)
                cb.tick_cycle(cb.priv);
            update_timer_t0(1);
            update_timer_t1(1);
            transmit_receive(0);
            if (!cycles)
                m_irq_delayed |= pending_irq_flags(0xffff) & ~before;
        }
    }

    void reset() {
        m_last_line_state = 0;
        m_t0_cnt = 0;
        m_t1_cnt = 0;
        m_irq_active = 0;
        m_cur_irq_prio = -1;
        m_last_op = 0;
        m_last_bit = 0;
        m_irq_delayed = 0;
        std::fill(std::begin(m_irq_prio), std::end(m_irq_prio), 0);
        std::fill(std::begin(m_internal_ram), std::end(m_internal_ram), 0);

        m_rwm = 0;
        m_ppc = 0;
        m_pc = 0;
        m_sp = 7;
        m_psw = 0;
        m_acc = 0;
        m_dptr = 0;
        m_b = 0;
        m_ip = 0;
        m_ie = 0;
        m_scon = 0;
        m_sbuf = 0;
        m_tcon = 0;
        m_tmod = 0;
        m_pcon = 0;
        m_th1 = 0;
        m_th0 = 0;
        m_tl1 = 0;
        m_tl0 = 0;

        m_uart = {};
        m_uart.txbit = SIO_IDLE;
        m_uart.txd = 1;
        m_uart.rxbit = SIO_IDLE;

        sfr_w(0xb0, 0xff);
        sfr_w(0xa0, 0xff);
        sfr_w(0x90, 0xff);
        sfr_w(0x80, 0xff);
        update_irq_prio();
    }

    int execute(int cycles) {
        m_icount = cycles;
        do {
            check_irqs();
            if (!BIT(m_pcon, PCON_IDL)) {
                m_ppc = m_pc;
                u8 op = prog_r(m_pc++);
                m_last_op = op;
                m_inst_cycles += mcs51_cycles[op];
                execute_op(op);
            } else {
                m_inst_cycles++;
            }
            burn_cycles(m_inst_cycles);
            m_inst_cycles = 0;
        } while (m_icount > 0);
        return cycles - m_icount;
    }

    void set_irq_line(int line, int state) {
        u32 new_state = (m_last_line_state & ~(1u << line)) | ((state ? 1u : 0u) << line);
        u32 tr_state = (~m_last_line_state) & new_state;
        m_last_line_state = new_state;
        switch (line) {
            case MCS51_INT0_LINE:
                if (state) {
                    if (!BIT(m_tcon, TCON_IT0) || BIT(tr_state, MCS51_INT0_LINE))
                        set_ie0(1);
                } else if (!BIT(m_tcon, TCON_IT0)) {
                    set_ie0(0);
                }
                break;
            case MCS51_INT1_LINE:
                if (state) {
                    if (!BIT(m_tcon, TCON_IT1) || BIT(tr_state, MCS51_INT1_LINE))
                        set_ie1(1);
                } else if (!BIT(m_tcon, TCON_IT1)) {
                    set_ie1(0);
                }
                break;
            case MCS51_T0_LINE:
                if (BIT(tr_state, MCS51_T0_LINE) && timer_running(0)) m_t0_cnt++;
                break;
            case MCS51_T1_LINE:
                if (BIT(tr_state, MCS51_T1_LINE) && timer_running(1)) m_t1_cnt++;
                break;
        }
    }

    u8 bit_address_r(u8 offset);
    void bit_address_w(u8 offset, u8 bit);
    void set_reg(u8 r, u8 v);
    u8 r_reg(u8 r);
    void acc_w(u8 data);
    void do_add_flags(u8 a, u8 data, u8 c);
    void do_sub_flags(u8 a, u8 data, u8 c);
    void push_pc();
    void pop_pc();
    void execute_op(u8 op);

    void acall(u8 r); void add_a_byte(u8 r); void add_a_mem(u8 r); void add_a_ir(u8 r); void add_a_r(u8 r);
    void addc_a_byte(u8 r); void addc_a_mem(u8 r); void addc_a_ir(u8 r); void addc_a_r(u8 r);
    void ajmp(u8 r); void anl_mem_a(u8 r); void anl_mem_byte(u8 r); void anl_a_byte(u8 r);
    void anl_a_mem(u8 r); void anl_a_ir(u8 r); void anl_a_r(u8 r); void anl_c_bitaddr(u8 r);
    void anl_c_nbitaddr(u8 r); void cjne_a_byte(u8 r); void cjne_a_mem(u8 r); void cjne_ir_byte(u8 r);
    void cjne_r_byte(u8 r); void clr_bitaddr(u8 r); void clr_c(u8 r); void clr_a(u8 r);
    void cpl_bitaddr(u8 r); void cpl_c(u8 r); void cpl_a(u8 r); void da_a(u8 r);
    void dec_a(u8 r); void dec_mem(u8 r); void dec_ir(u8 r); void dec_r(u8 r);
    void div_ab(u8 r); void djnz_mem(u8 r); void djnz_r(u8 r); void inc_a(u8 r);
    void inc_mem(u8 r); void inc_ir(u8 r); void inc_r(u8 r); void inc_dptr(u8 r);
    void jb(u8 r); void jbc(u8 r); void jc(u8 r); void jmp_iadptr(u8 r);
    void jnb(u8 r); void jnc(u8 r); void jnz(u8 r); void jz(u8 r);
    void lcall(u8 r); void ljmp(u8 r); void mov_a_byte(u8 r); void mov_a_mem(u8 r);
    void mov_a_ir(u8 r); void mov_a_r(u8 r); void mov_mem_byte(u8 r); void mov_mem_mem(u8 r);
    void mov_ir_byte(u8 r); void mov_r_byte(u8 r); void mov_mem_ir(u8 r); void mov_mem_r(u8 r);
    void mov_dptr_byte(u8 r); void mov_bitaddr_c(u8 r); void mov_ir_mem(u8 r); void mov_r_mem(u8 r);
    void mov_mem_a(u8 r); void mov_ir_a(u8 r); void mov_r_a(u8 r); void movc_a_iapc(u8 r);
    void mov_c_bitaddr(u8 r); void movc_a_iadptr(u8 r); void movx_a_idptr(u8 r); void movx_a_ir(u8 r);
    void movx_idptr_a(u8 r); void movx_ir_a(u8 r); void mul_ab(u8 r); void nop(u8 r);
    void orl_mem_a(u8 r); void orl_mem_byte(u8 r); void orl_a_byte(u8 r); void orl_a_mem(u8 r);
    void orl_a_ir(u8 r); void orl_a_r(u8 r); void orl_c_bitaddr(u8 r); void orl_c_nbitaddr(u8 r);
    void pop(u8 r); void push(u8 r); void ret(u8 r); void reti(u8 r);
    void rl_a(u8 r); void rlc_a(u8 r); void rr_a(u8 r); void rrc_a(u8 r);
    void setb_c(u8 r); void setb_bitaddr(u8 r); void sjmp(u8 r); void subb_a_byte(u8 r);
    void subb_a_mem(u8 r); void subb_a_ir(u8 r); void subb_a_r(u8 r); void swap_a(u8 r);
    void xch_a_mem(u8 r); void xch_a_ir(u8 r); void xch_a_r(u8 r); void xchd_a_ir(u8 r);
    void xrl_mem_a(u8 r); void xrl_mem_byte(u8 r); void xrl_a_byte(u8 r); void xrl_a_mem(u8 r);
    void xrl_a_ir(u8 r); void xrl_a_r(u8 r); void illegal(u8 r);
};


const u8 mcs51_t::mcs51_cycles[256] =
{
	1,2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,1,2,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,1,2,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,1,2,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,2,2,1,2,1,1,1,1,1,1,1,1,1,1,
	2,2,2,2,4,2,2,2,2,2,2,2,2,2,2,2,
	2,2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,1,2,4,1,2,2,2,2,2,2,2,2,2,2,
	2,2,1,1,2,2,2,2,2,2,2,2,2,2,2,2,
	2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,1,1,1,2,1,1,2,2,2,2,2,2,2,2,
	2,2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,
	2,2,2,2,1,1,1,1,1,1,1,1,1,1,1,1
};

const u8 mcs51_t::parity_value[256] =
{
	0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
	1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
	1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
	0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
	1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
	0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
	0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
	1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
	1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
	0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
	0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
	1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
	0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
	1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
	1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
	0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
};

u8 mcs51_t::bit_address_r(u8 offset)
{
	u8 word;
	u8 mask;
	int bit_pos;
	int distance; // distance between bit addressable words (1 for normal bits, 8 for sfr bit addresses)

	m_last_bit = offset;

	// User defined bit addresses 0x20-0x2f (values are 0x0-0x7f)
	if (offset < 0x80)
	{
		distance = 1;
		word = ((offset & 0x78) >> 3) * distance + 0x20;
		bit_pos = offset & 0x7;
		mask = (0x1 << bit_pos);
		return((iram_r(word) & mask) >> bit_pos);
	}
	// SFR bit addressable registers
	else
	{
		distance = 8;
		word = ((offset & 0x78) >> 3) * distance + 0x80;
		bit_pos = offset & 0x7;
		mask = (0x1 << bit_pos);
		return ((sfr_r(word) & mask) >> bit_pos);
	}
}

void mcs51_t::bit_address_w(u8 offset, u8 bit)
{
	int word;
	u8 mask;
	int bit_pos;
	u8 result;
	int distance;

	// User defined bit addresses 0x20-0x2f (values are 0x0-0x7f)
	if (offset < 0x80)
	{
		distance = 1;
		word = ((offset & 0x78) >> 3) * distance + 0x20;
		bit_pos = offset & 0x7;
		bit = (bit & 0x1) << bit_pos;
		mask = ~(1 << bit_pos) & 0xff;
		result = iram_r(word) & mask;
		result = result | bit;
		iram_w(word, result);
	}
	// SFR bit addressable registers
	else
	{
		distance = 8;
		word = ((offset & 0x78) >> 3) * distance + 0x80;
		bit_pos = offset & 0x7;
		bit = (bit & 0x1) << bit_pos;
		mask = ~(1 << bit_pos) & 0xff;
		result = sfr_r(word) & mask;
		result = result | bit;
		sfr_w(word, result);
	}
}

void mcs51_t::set_reg(u8 r, u8 v)
{
	m_internal_ram[r | (m_psw & 0x18)] = v;
}

u8 mcs51_t::r_reg(u8 r)
{
	return m_internal_ram[r | (m_psw & 0x18)];
}

void mcs51_t::acc_w (u8 data)
{
	m_acc = data;
	m_psw = (m_psw & 0xfe) | parity_value[m_acc];
}

void mcs51_t::do_add_flags(u8 a, u8 data, u8 c)
{
	u16 result = a + data + c;
	s16 result1 = (s8)a + (s8)data + c;

	m_psw = (m_psw & 0x7f) | ((result & 0x100) >> 1);
	result = (a & 0x0f) + (data & 0x0f) + c;
	set_ac((result & 0x10) >> 4);
	set_ov(result1 < -128 || result1 > 127);
}

void mcs51_t::do_sub_flags(u8 a, u8 data, u8 c)
{
	u16 result = a - (data + c);
	s16 result1 = (s8)a - (s8)(data + c);

	m_psw = (m_psw & 0x7f) | ((result & 0x100) >> 1);
	result = (a & 0x0f) - ((data & 0x0f) + c);
	set_ac((result & 0x10) >> 4);
	set_ov((result1 < -128 || result1 > 127));
}


/*Push the current m_pc to the stack*/
void mcs51_t::push_pc()
{
	iram_w(++m_sp, m_pc);        //Store low byte of m_pc to Internal Ram
	iram_w(++m_sp, m_pc >> 8);   //Store hi byte of m_pc to next address in Internal Ram
}

/*Pop the current m_pc off the stack and into the pc*/
void mcs51_t::pop_pc()
{
	m_pc = iram_r(m_sp--) << 8;   //Store hi byte to m_pc
	m_pc = m_pc | iram_r(m_sp--); //Store lo byte to m_pc
}

//ACALL code addr                           /* 1: aaa1 0001 */
void mcs51_t::acall(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab code address byte
	push_pc();                              //Save m_pc to the stack
	//Thanks Gerrit for help with this! :)
	m_pc = (m_pc & 0xf800) | ((r & 0xe0) << 3) | addr;
}

//ADD A, #data                              /* 1: 0010 0100 */
void mcs51_t::add_a_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	u8 result = m_acc + data;            //Add data to accumulator
	do_add_flags(m_acc, data, 0);             //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//ADD A, data addr                          /* 1: 0010 0101 */
void mcs51_t::add_a_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data from data address
	u8 result = m_acc + data;            //Add data to accumulator
	do_add_flags(m_acc, data, 0);             //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//ADD A, @R0/@R1                            /* 1: 0010 011i */
void mcs51_t::add_a_ir(u8 r)
{
	u8 data = iram_r(r_reg(r));    //Grab data from memory pointed to by R0 or R1
	u8 result = m_acc + data;            //Add data to accumulator
	do_add_flags(m_acc, data, 0);             //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//ADD A, R0 to R7                           /* 1: 0010 1rrr */
void mcs51_t::add_a_r(u8 r)
{
	u8 data = r_reg(r);                //Grab data from R0 - R7
	u8 result = m_acc + data;            //Add data to accumulator
	do_add_flags(m_acc, data, 0);             //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//ADDC A, #data                             /* 1: 0011 0100 */
void mcs51_t::addc_a_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	u8 result = m_acc + data + BIT(m_psw, PSW_CY);   //Add data + carry flag to accumulator
	do_add_flags(m_acc, data, BIT(m_psw, PSW_CY));        //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//ADDC A, data addr                         /* 1: 0011 0101 */
void mcs51_t::addc_a_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data from data address
	u8 result = m_acc + data + BIT(m_psw, PSW_CY);   //Add data + carry flag to accumulator
	do_add_flags(m_acc, data, BIT(m_psw, PSW_CY));        //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//ADDC A, @R0/@R1                           /* 1: 0011 011i */
void mcs51_t::addc_a_ir(u8 r)
{
	u8 data = iram_r(r_reg(r));    //Grab data from memory pointed to by R0 or R1
	u8 result = m_acc + data + BIT(m_psw, PSW_CY);   //Add data + carry flag to accumulator
	do_add_flags(m_acc, data, BIT(m_psw, PSW_CY));        //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//ADDC A, R0 to R7                          /* 1: 0011 1rrr */
void mcs51_t::addc_a_r(u8 r)
{
	u8 data = r_reg(r);                //Grab data from R0 - R7
	u8 result = m_acc + data + BIT(m_psw, PSW_CY);   //Add data + carry flag to accumulator
	do_add_flags(m_acc, data, BIT(m_psw, PSW_CY));        //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//AJMP code addr                            /* 1: aaa0 0001 */
void mcs51_t::ajmp(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab code address byte
	//Thanks Gerrit for help with this! :)
	m_pc = (m_pc & 0xf800) | ((r & 0xe0) << 3) | addr;
}

//ANL data addr, A                          /* 1: 0101 0010 */
void mcs51_t::anl_mem_a(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data from data address
	write_direct(addr, data & m_acc);               //Set data address value to it's value Logical AND with m_acc
}

//ANL data addr, #data                      /* 1: 0101 0011 */
void mcs51_t::anl_mem_byte(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = prog_r(m_pc++);           //Grab data
	u8 srcdata = read_direct(addr);         //Grab data from data address
	write_direct(addr, srcdata & data);           //Set data address value to it's value Logical AND with Data
}

//ANL A, #data                              /* 1: 0101 0100 */
void mcs51_t::anl_a_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	acc_w(m_acc & data);                    //Set ACC to value of ACC Logical AND with Data
}

//ANL A, data addr                          /* 1: 0101 0101 */
void mcs51_t::anl_a_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data from data address
	acc_w(m_acc & data);                    //Set ACC to value of ACC Logical AND with Data
}

//ANL A, @RO/@R1                            /* 1: 0101 011i */
void mcs51_t::anl_a_ir(u8 r)
{
	u8 data = iram_r(r_reg(r));  //Grab data from address R0 or R1 points to
	acc_w(m_acc & data);                    //Set ACC to value of ACC Logical AND with Data
}

//ANL A, RO to R7                           /* 1: 0101 1rrr */
void mcs51_t::anl_a_r(u8 r)
{
	u8 data = r_reg(r);                //Grab data from R0 - R7
	acc_w(m_acc & data);                    //Set ACC to value of ACC Logical AND with Data
}

//ANL C, bit addr                           /* 1: 1000 0010 */
void mcs51_t::anl_c_bitaddr(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	u8 bit = bit_address_r(addr);              //Grab bit data from bit address
	m_psw &= (bit << 7) | 0x7f;        //Set Carry flag to Carry Flag Value Logical AND with Bit
}

//ANL C,/bit addr                           /* 1: 1011 0000 */
void mcs51_t::anl_c_nbitaddr(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	u8 bit = bit_address_r(addr);              //Grab bit data from bit address
	bit = (~bit & 1);                       //Complement bit
	m_psw &= (bit << 7) | 0x7f;                       //Set Carry flag to Carry Flag Value Logical AND with Complemented Bit
}

//CJNE A, #data, code addr                  /* 1: 1011 0100 */
void mcs51_t::cjne_a_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address

	if (m_acc != data)                        //Jump if values are not equal
	{
		m_pc = m_pc + rel_addr;
	}

	//Set carry flag to 1 if 1st compare value is < 2nd compare value
	set_cy(m_acc < data);
}

//CJNE A, data addr, code addr              /* 1: 1011 0101 */
void mcs51_t::cjne_a_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	u8 data = read_direct(addr);            //Pull value from data address

	if (m_acc != data)                        //Jump if values are not equal
	{
		m_pc = m_pc + rel_addr;
	}

	//Set carry flag to 1 if 1st compare value is < 2nd compare value
	set_cy(m_acc < data);
}

//CJNE @R0/@R1, #data, code addr            /* 1: 1011 011i */
void mcs51_t::cjne_ir_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	u8 srcdata = iram_r(r_reg(r));    //Grab value pointed to by R0 or R1

	if (srcdata != data)                    //Jump if values are not equal
	{
		m_pc = m_pc + rel_addr;
	}

	//Set carry flag to 1 if 1st compare value is < 2nd compare value
	set_cy(srcdata < data);
}

//CJNE R0 to R7, #data, code addr           /* 1: 1011 1rrr */
void mcs51_t::cjne_r_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	u8 srcdata = r_reg(r);             //Grab value of R0 - R7

	if (srcdata != data)                    //Jump if values are not equal
	{
		m_pc = m_pc + rel_addr;
	}

	//Set carry flag to 1 if 1st compare value is < 2nd compare value
	set_cy(srcdata < data);
}

//CLR bit addr                              /* 1: 1100 0010 */
void mcs51_t::clr_bitaddr(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	bit_address_w(addr, 0);                         //Clear bit at specified bit address
}

//CLR C                                     /* 1: 1100 0011 */
void mcs51_t::clr_c(u8 r)
{
	m_psw &= 0x7f;                              //Clear Carry Flag
}

//CLR A                                     /* 1: 1110 0100 */
void mcs51_t::clr_a(u8 r)
{
	acc_w(0);                             //Clear Accumulator
}

//CPL bit addr                              /* 1: 1011 0010 */
void mcs51_t::cpl_bitaddr(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	u8 data = (~bit_address_r(addr)) & 1;
	bit_address_w(addr, data);                      //Complement bit at specified bit address
}

//CPL C                                     /* 1: 1011 0011 */
void mcs51_t::cpl_c(u8 r)
{
	m_psw ^= 0x80;            //Complement Carry Flag
}

//CPL A                                     /* 1: 1111 0100 */
void mcs51_t::cpl_a(u8 r)
{
	u8 data = ((~m_acc) & 0xff);
	acc_w(data);                          //Complement Accumulator
}

//DA A                                      /* 1: 1101 0100 */
void mcs51_t::da_a(u8 r)
{
/*From several sources, since none said the same thing:
 The decimal adjust instruction is associated with the use of the ADD and ADDC instructions.
 The eight-bit value in the accumulator is adjusted to form two BCD digits of four bits each.
 If the accumulator contents bits 0-3 are greater than 9, OR the AC flag is set, then six is added to
 produce a proper BCD digit.
 If the carry is set, OR the four high bits 4-7 exceed nine, six is added to the value of these bits.
 The carry flag will be set if the result is > 0x99, but not cleared otherwise */

	u16 new_acc = m_acc & 0xff;
	if (BIT(m_psw, PSW_AC) || (new_acc & 0x0f) > 0x09)
		new_acc += 0x06;
	if (BIT(m_psw, PSW_CY) || ((new_acc & 0xf0) > 0x90) || (new_acc & ~0xff))
		new_acc += 0x60;
	acc_w(new_acc & 0xff);
	if (new_acc & ~0xff)
		m_psw |= 0x80;
}

//DEC A                                     /* 1: 0001 0100 */
void mcs51_t::dec_a(u8 r)
{
	acc_w(m_acc - 1);
}

//DEC data addr                             /* 1: 0001 0101 */
void mcs51_t::dec_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);
	write_direct(addr, data - 1);
}

//DEC @R0/@R1                               /* 1: 0001 011i */
void mcs51_t::dec_ir(u8 r)
{
	u8 data = iram_r(r_reg(r));
	iram_w(r_reg(r), data - 1);
}

//DEC R0 to R7                              /* 1: 0001 1rrr */
void mcs51_t::dec_r(u8 r)
{
	set_reg(r, r_reg(r) - 1);
}

//DIV AB                                    /* 1: 1000 0100 */
void mcs51_t::div_ab(u8 r)
{
	if (m_b == 0)
	{
		//Overflow flag is set!
		set_ov(1);
		//Really the values are undefined according to the manual, but we'll just leave them as is..
		//acc_w(0xff);
		//SFR_W(B, 0xff);
	}
	else
	{
		u8 a = m_acc / m_b;
		u8 b = m_acc % m_b;
		//A gets quotient byte, B gets remainder byte
		acc_w(a);
		m_b = b;
		//Overflow flag is cleared
		set_ov(0);
	}
	//Carry Flag is always cleared
	m_psw &= 0x7f;
}

//DJNZ data addr, code addr                 /* 1: 1101 0101 */
void mcs51_t::djnz_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	u8 data = read_direct(addr) - 1;         //Decrement value contained at data address
	write_direct(addr, data);
	if (data != 0)                  //Branch if decremented value is not 0
	{
		m_pc = m_pc + rel_addr;
	}
}

//DJNZ R0 to R7,code addr                   /* 1: 1101 1rrr */
void mcs51_t::djnz_r(u8 r)
{
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	set_reg(r, r_reg(r) - 1);               //Decrement value
	if (r_reg(r) != 0)                      //Branch if contents of R0 - R7 is not 0
	{
		m_pc = m_pc + rel_addr;
	}
}

//INC A                                     /* 1: 0000 0100 */
void mcs51_t::inc_a(u8 r)
{
	acc_w(m_acc + 1);
}

//INC data addr                             /* 1: 0000 0101 */
void mcs51_t::inc_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);
	write_direct(addr, data + 1);
}

//INC @R0/@R1                               /* 1: 0000 011i */
void mcs51_t::inc_ir(u8 r)
{
	u8 data = iram_r(r_reg(r));
	iram_w(r_reg(r), data + 1);
}

//INC R0 to R7                              /* 1: 0000 1rrr */
void mcs51_t::inc_r(u8 r)
{
	u8 data = r_reg(r);
	set_reg(r, data + 1);
}

//INC m_dptr                                  /* 1: 1010 0011 */
void mcs51_t::inc_dptr(u8 r)
{
	m_dptr++;
}

//JB  bit addr, code addr                   /* 1: 0010 0000 */
void mcs51_t::jb(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	if (bit_address_r(addr))                        //If bit set at specified bit address, jump
	{
		m_pc = m_pc + rel_addr;
	}
}

//JBC bit addr, code addr                   /* 1: 0001 0000 */
void mcs51_t::jbc(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	if (bit_address_r(addr))                        //If bit set at specified bit address, jump
	{
		m_pc = m_pc + rel_addr;
		bit_address_w(addr, 0);                     //Clear Bit also
	}
}

//JC code addr                              /* 1: 0100 0000 */
void mcs51_t::jc(u8 r)
{
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	if (BIT(m_psw, PSW_CY))                             //Jump if Carry Flag Set
	{
		m_pc = m_pc + rel_addr;
	}
}

//JMP @A+m_dptr                               /* 1: 0111 0011 */
void mcs51_t::jmp_iadptr(u8 r)
{
	m_pc = m_acc + m_dptr;
}

//JNB bit addr, code addr                   /* 1: 0011 0000 */
void mcs51_t::jnb(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	if (!bit_address_r(addr))                       //If bit NOT set at specified bit address, jump
	{
		m_pc = m_pc + rel_addr;
	}
}

//JNC code addr                             /* 1: 0101 0000 */
void mcs51_t::jnc(u8 r)
{
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	if (!BIT(m_psw, PSW_CY))                            //Jump if Carry Flag not set
	{
		m_pc = m_pc + rel_addr;
	}
}

//JNZ code addr                             /* 1: 0111 0000 */
void mcs51_t::jnz(u8 r)
{
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	if (m_acc != 0)                           //Branch if m_acc is not 0
	{
		m_pc = m_pc + rel_addr;
	}
}

//JZ code addr                              /* 1: 0110 0000 */
void mcs51_t::jz(u8 r)
{
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	if (m_acc == 0)                           //Branch if m_acc is 0
	{
		m_pc = m_pc + rel_addr;
	}
}

//LCALL code addr                           /* 1: 0001 0010 */
void mcs51_t::lcall(u8 r)
{
	u8 addr_hi, addr_lo;
	addr_hi = prog_r(m_pc++);
	addr_lo = prog_r(m_pc++);
	push_pc();
	m_pc = (u16)((addr_hi << 8) | addr_lo);
}

//LJMP code addr                            /* 1: 0000 0010 */
void mcs51_t::ljmp(u8 r)
{
	u8 addr_hi, addr_lo;
	addr_hi = prog_r(m_pc++);
	addr_lo = prog_r(m_pc++);
	m_pc = (u16)((addr_hi << 8) | addr_lo);
}

//MOV A, #data                              /* 1: 0111 0100 */
void mcs51_t::mov_a_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	acc_w(data);                          //Store data to ACC
}

//MOV A, data addr                          /* 1: 1110 0101 */
void mcs51_t::mov_a_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	acc_w(read_direct(addr));                  //Store contents of data address to ACC
}

//MOV A,@RO/@R1                             /* 1: 1110 011i */
void mcs51_t::mov_a_ir(u8 r)
{
	acc_w(iram_r(r_reg(r)));             //Store contents of address pointed by R0 or R1 to ACC
}

//MOV A,R0 to R7                            /* 1: 1110 1rrr */
void mcs51_t::mov_a_r(u8 r)
{
	acc_w(r_reg(r));                      //Store contents of R0 - R7 to ACC
}

//MOV data addr, #data                      /* 1: 0111 0101 */
void mcs51_t::mov_mem_byte(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = prog_r(m_pc++);           //Grab data
	write_direct(addr, data);                     //Store data to data address location
}

//MOV data addr, data addr                  /* 1: 1000 0101 */
void mcs51_t::mov_mem_mem(u8 r)
{
	//1st address is src, 2nd is dst, but the mov command works as mov dst,src)
	u8 src,dst;
	src = prog_r(m_pc++);                    //Grab source data address
	dst = prog_r(m_pc++);                    //Grab destination data address
	write_direct(dst, read_direct(src));               //Read source address contents and store to destination address
}

//MOV @R0/@R1, #data                        /* 1: 0111 011i */
void mcs51_t::mov_ir_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	iram_w(r_reg(r), data);                //Store data to address pointed by R0 or R1
}

//MOV R0 to R7, #data                       /* 1: 0111 1rrr */
void mcs51_t::mov_r_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	set_reg(r, data);                       //Store to R0 - R7
}

//MOV data addr, @R0/@R1                    /* 1: 1000 011i */
void mcs51_t::mov_mem_ir(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	write_direct(addr, iram_r(r_reg(r)));        //Store contents pointed to by R0 or R1 to data address
}

//MOV data addr,R0 to R7                    /* 1: 1000 1rrr */
void mcs51_t::mov_mem_r(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	write_direct(addr, r_reg(r));                 //Store contents of R0 - R7 to data address
}

//MOV m_dptr, #data16                         /* 1: 1001 0000 */
void mcs51_t::mov_dptr_byte(u8 r)
{
	u8 data_hi, data_lo;
	data_hi = prog_r(m_pc++);                //Grab hi byte
	data_lo = prog_r(m_pc++);                //Grab lo byte
	m_dptr = (data_hi << 8) | data_lo;      //Store to DPTR
}

//MOV bit addr, C                           /* 1: 1001 0010 */
void mcs51_t::mov_bitaddr_c(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	bit_address_w(addr, BIT(m_psw, PSW_CY));                    //Store Carry Flag to Bit Address
}

//MOV @R0/@R1, data addr                    /* 1: 1010 011i */
void mcs51_t::mov_ir_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	iram_w(r_reg(r), read_direct(addr));        //Store data from data address to address pointed to by R0 or R1
}

//MOV R0 to R7, data addr                   /* 1: 1010 1rrr */
void mcs51_t::mov_r_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	set_reg(r, read_direct(addr));               //Store to R0 - R7
}

//MOV data addr, A                          /* 1: 1111 0101 */
void mcs51_t::mov_mem_a(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	write_direct(addr, m_acc);                      //Store A to data address
}

//MOV @R0/@R1, A                            /* 1: 1111 011i */
void mcs51_t::mov_ir_a(u8 r)
{
	iram_w(r_reg(r), m_acc);                 //Store A to location pointed to by R0 or R1
}

//MOV R0 to R7, A                           /* 1: 1111 1rrr */
void mcs51_t::mov_r_a(u8 r)
{
	set_reg(r, m_acc);                        //Store A to R0-R7
}

//MOVC A, @A + m_pc                           /* 1: 1000 0011 */
void mcs51_t::movc_a_iapc(u8 r)
{
	u8 data;
	data = prog_r(m_acc + m_pc);             //Move a byte from CODE(Program) Memory and store to ACC
	acc_w(data);
}

//MOV C, bit addr                           /* 1: 1010 0010 */
void mcs51_t::mov_c_bitaddr(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	set_cy(bit_address_r(addr));                    //Store Bit from Bit Address to Carry Flag
}

//MOVC A, @A + m_dptr                         /* 1: 1001 0011 */
void mcs51_t::movc_a_iadptr(u8 r)
{
	u8 data = prog_r(m_acc + m_dptr);           //Move a byte from CODE(Program) Memory and store to ACC
	acc_w(data);
}

//MOVX A,@m_dptr                              /* 1: 1110 0000 */
//(Move External Ram 16 bit address to A)
void mcs51_t::movx_a_idptr(u8 r)
{
	u32 addr = external_ram_iaddr(m_dptr, 0xffff);
	u8 byte = xdata_r(addr);         //Grab 1 byte from External DATA memory pointed to by dptr
	acc_w(byte);                          //Store to ACC
}

//MOVX A, @R0/@R1                           /* 1: 1110 001i */
//(Move External Ram 8 bit address to A)
void mcs51_t::movx_a_ir(u8 r)
{
	u32 addr = external_ram_iaddr(r_reg(r), 0xff); //Grab address by reading location pointed to by R0 or R1
	u8 byte = xdata_r(addr);         //Grab 1 byte from External DATA memory pointed to by address
	acc_w(byte);                          //Store to ACC
}

//MOVX @m_dptr,A                              /* 1: 1111 0000 */
//(Move A to External Ram 16 bit address)
void mcs51_t::movx_idptr_a(u8 r)
{
	u32 addr = external_ram_iaddr(m_dptr, 0xffff);
	xdata_w(addr, m_acc);                   //Store m_acc to External DATA memory address pointed to by DPTR
}

//MOVX @R0/@R1,A                            /* 1: 1111 001i */
//(Move A to External Ram 8 bit address)
void mcs51_t::movx_ir_a(u8 r)
{
	u32 addr = external_ram_iaddr(r_reg(r), 0xff); //Grab address by reading location pointed to by R0 or R1
	xdata_w(addr, m_acc);                   //Store m_acc to External DATA memory address
}

//MUL AB                                    /* 1: 1010 0100 */
void mcs51_t::mul_ab(u8 r)
{
	u16 result = m_acc * m_b;
	//A gets lo bits, B gets hi bits of result
	m_b = (u8)((result & 0xff00) >> 8);
	acc_w((u8)(result & 0x00ff));
	//Set flags
	set_ov((result & 0x100) >> 8);          //Set/Clear Overflow Flag if result > 255
	m_psw &= 0x7f;                          //Carry Flag always cleared
}

//NOP                                       /* 1: 0000 0000 */
void mcs51_t::nop(u8 r)
{
}

//ORL data addr, A                          /* 1: 0100 0010 */
void mcs51_t::orl_mem_a(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data from data address
	write_direct(addr, data | m_acc);               //Set data address value to it's value Logical OR with ACC
}

//ORL data addr, #data                      /* 1: 0100 0011 */
void mcs51_t::orl_mem_byte(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = prog_r(m_pc++);           //Grab data
	u8 srcdata = read_direct(addr);         //Grab data from data address
	write_direct(addr, srcdata | data);           //Set data address value to it's value Logical OR with Data
}

//ORL A, #data                              /* 1: 0100 0100 */
void mcs51_t::orl_a_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	acc_w(m_acc | data);                    //Set ACC to value of ACC Logical OR with Data
}

//ORL A, data addr                          /* 1: 0100 0101 */
void mcs51_t::orl_a_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data from data address
	acc_w(m_acc | data);                    //Set ACC to value of ACC Logical OR with Data
}

//ORL A, @RO/@R1                            /* 1: 0100 011i */
void mcs51_t::orl_a_ir(u8 r)
{
	u8 data = iram_r(r_reg(r));       //Grab data from address R0 or R1 points to
	acc_w(m_acc | data);                    //Set ACC to value of ACC Logical OR with Data
}

//ORL A, RO to R7                           /* 1: 0100 1rrr */
void mcs51_t::orl_a_r(u8 r)
{
	u8 data = r_reg(r);                //Grab data from R0 - R7
	acc_w(m_acc | data);                    //Set ACC to value of ACC Logical OR with Data
}

//ORL C, bit addr                           /* 1: 0111 0010 */
void mcs51_t::orl_c_bitaddr(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	u8 bit = bit_address_r(addr);              //Grab bit data from bit address
	m_psw |= bit << 7;                 //Set Carry flag to Carry Flag Value Logical OR with Bit
}

//ORL C, /bit addr                          /* 1: 1010 0000 */
void mcs51_t::orl_c_nbitaddr(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	u8 bit = bit_address_r(addr);              //Grab bit data from bit address
	bit = (~bit & 1);                       //Complement bit
	m_psw |= bit << 7;                      //Set Carry flag to Carry Flag Value Logical OR with Complemented Bit
}

//POP data addr                             /* 1: 1101 0000 */
void mcs51_t::pop(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	write_direct(addr, iram_r(m_sp));              //Store to contents of data addr, data pointed to by Stack - m_idata.read_byte needed to access upper 128 bytes of stack
	m_sp --;                                  //Decrement m_sp
}

//PUSH data addr                            /* 1: 1100 0000 */
void mcs51_t::push(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	m_sp ++;                 //Grab and Increment Stack Pointer
	iram_w(m_sp, read_direct(addr));           //Store to stack contents of data address
}

//RET                                       /* 1: 0010 0010 */
void mcs51_t::ret(u8 r)
{
	pop_pc();
}

//RETI                                      /* 1: 0011 0010 */
void mcs51_t::reti(u8 r)
{
	pop_pc();
	clear_current_irq();
	m_irq_delayed = 0xffff;
}

//RL A                                      /* 1: 0010 0011 */
void mcs51_t::rl_a(u8 r)
{
	//Left Shift A, Bit 7 carries to Bit 0
	u8 carry = ((m_acc & 0x80) >> 7);
	u8 data = (m_acc << 1) & 0xfe;
	acc_w(data | carry);
}

//RLC A                                     /* 1: 0011 0011 */
void mcs51_t::rlc_a(u8 r)
{
	//Left Shift A, Bit 7 goes to Carry Flag, Original Carry Flag goes to Bit 0 of ACC
	u8 carry = ((m_acc & 0x80) >> 7);
	u8 data = ((m_acc << 1) & 0xfe) | BIT(m_psw, PSW_CY);
	acc_w(data);
	set_cy(carry);
}

//RR A                                      /* 1: 0000 0011 */
void mcs51_t::rr_a(u8 r)
{
	//Right Shift A, Bit 0 carries to Bit 7
	u8 carry = ((m_acc & 1) << 7);
	u8 data = (m_acc >> 1) & 0x7f;
	acc_w(data | carry);
}

//RRC A                                     /* 1: 0001 0011 */
void mcs51_t::rrc_a(u8 r)
{
	//Right Shift A, Bit 0 goes to Carry Flag, Bit 7 of ACC gets set to original Carry Flag
	u8 carry = (m_acc & 1);
	u8 data = ((m_acc >> 1) & 0x7f) | (BIT(m_psw, PSW_CY) << 7);
	acc_w(data);
	set_cy(carry);
}

//SETB C                                    /* 1: 1101 0011 */
void mcs51_t::setb_c(u8 r)
{
	//Set Carry Flag
	m_psw |= 0x80;
}

//SETB bit addr                             /* 1: 1101 0010 */
void mcs51_t::setb_bitaddr(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab bit address
	bit_address_w(addr, 1);                         //Set Bit at Bit Address
}

//SJMP code addr                            /* 1: 1000 0000 */
void mcs51_t::sjmp(u8 r)
{
	s8 rel_addr = prog_r(m_pc++);        //Grab relative code address
	m_pc = m_pc + rel_addr;                     //Update m_pc
}

//SUBB A, #data                             /* 1: 1001 0100 */
void mcs51_t::subb_a_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	u8 result = m_acc - data - BIT(m_psw, PSW_CY);   //Subtract data & carry flag from accumulator
	do_sub_flags(m_acc, data, BIT(m_psw, PSW_CY));        //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC

}

//SUBB A, data addr                         /* 1: 1001 0101 */
void mcs51_t::subb_a_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data from data address
	u8 result = m_acc - data - BIT(m_psw, PSW_CY);   //Subtract data & carry flag from accumulator
	do_sub_flags(m_acc, data, BIT(m_psw, PSW_CY));        //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//SUBB A, @R0/@R1                           /* 1: 1001 011i */
void mcs51_t::subb_a_ir(u8 r)
{
	u8 data = iram_r(r_reg(r));       //Grab data from memory pointed to by R0 or R1
	u8 result = m_acc - data - BIT(m_psw, PSW_CY);   //Subtract data & carry flag from accumulator
	do_sub_flags(m_acc, data, BIT(m_psw, PSW_CY));        //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//SUBB A, R0 to R7                          /* 1: 1001 1rrr */
void mcs51_t::subb_a_r(u8 r)
{
	u8 data = r_reg(r);                //Grab data from R0 - R7
	u8 result = m_acc - data - BIT(m_psw, PSW_CY);   //Subtract data & carry flag from accumulator
	do_sub_flags(m_acc, data, BIT(m_psw, PSW_CY));        //Set Flags
	acc_w(result);                            //Store 8 bit result of addition in ACC
}

//SWAP A                                    /* 1: 1100 0100 */
void mcs51_t::swap_a(u8 r)
{
	u8 a_nib_lo, a_nib_hi;
	a_nib_hi = (m_acc & 0x0f) << 4;           //Grab lo byte of ACC and move to hi
	a_nib_lo = (m_acc & 0xf0) >> 4;           //Grab hi byte of ACC and move to lo
	acc_w(a_nib_hi | a_nib_lo);
}

//XCH A, data addr                          /* 1: 1100 0101 */
void mcs51_t::xch_a_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data
	u8 oldacc = m_acc;                   //Hold value of ACC
	acc_w(data);                              //Sets m_acc to data
	write_direct(addr, oldacc);                     //Sets data address to old value of ACC
}

//XCH A, @RO/@R1                            /* 1: 1100 011i */
void mcs51_t::xch_a_ir(u8 r)
{
	u8 data = iram_r(r_reg(r));       //Grab data pointed to by R0 or R1
	u8 oldacc = m_acc;                   //Hold value of ACC
	acc_w(data);                              //Sets m_acc to data
	iram_w(r_reg(r), oldacc);                //Sets data address to old value of ACC
}

//XCH A, RO to R7                           /* 1: 1100 1rrr */
void mcs51_t::xch_a_r(u8 r)
{
	u8 data = r_reg(r);                //Grab data from R0-R7
	u8 oldacc = m_acc;                   //Hold value of ACC
	acc_w(data);                              //Sets m_acc to data
	set_reg(r, oldacc);                       //Sets data address to old value of ACC
}

//XCHD A, @R0/@R1                           /* 1: 1101 011i */
void mcs51_t::xchd_a_ir(u8 r)
{
	u8 acc = m_acc;
	u8 ir_data = iram_r(r_reg(r));            //Grab data pointed to by R0 or R1
	acc_w((acc & 0xf0) | (ir_data & 0x0f)); //Set ACC to lower nibble of data pointed to by R0 or R1
	iram_w(r_reg(r), (ir_data & 0xf0) | (acc & 0x0f)); //Set data pointed to by R0 or R1 to lower nibble of ACC
}

//XRL data addr, A                          /* 1: 0110 0010 */
void mcs51_t::xrl_mem_a(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data from data address
	write_direct(addr, data ^ m_acc);               //Set data address value to it's value Logical XOR with m_acc
}

//XRL data addr, #data                      /* 1: 0110 0011 */
void mcs51_t::xrl_mem_byte(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = prog_r(m_pc++);           //Grab data
	u8 srcdata = read_direct(addr);         //Grab data from data address
	write_direct(addr, srcdata ^ data);           //Set data address value to it's value Logical XOR with Data
}

//XRL A, #data                              /* 1: 0110 0100 */
void mcs51_t::xrl_a_byte(u8 r)
{
	u8 data = prog_r(m_pc++);           //Grab data
	acc_w(m_acc ^ data);                    //Set ACC to value of ACC Logical XOR with Data
}

//XRL A, data addr                          /* 1: 0110 0101 */
void mcs51_t::xrl_a_mem(u8 r)
{
	u8 addr = prog_r(m_pc++);           //Grab data address
	u8 data = read_direct(addr);            //Grab data from data address
	acc_w(m_acc ^ data);                    //Set ACC to value of ACC Logical XOR with Data
}

//XRL A, @R0/@R1                            /* 1: 0110 011i */
void mcs51_t::xrl_a_ir(u8 r)
{
	u8 data = iram_r(r_reg(r));       //Grab data from address R0 or R1 points to
	acc_w(m_acc ^ data);                    //Set ACC to value of ACC Logical XOR with Data
}

//XRL A, R0 to R7                           /* 1: 0110 1rrr */
void mcs51_t::xrl_a_r(u8 r)
{
	u8 data = r_reg(r);                //Grab data from R0 - R7
	acc_w(m_acc ^ data);                    //Set ACC to value of ACC Logical XOR with Data
}

//illegal opcodes
void mcs51_t::illegal(u8 r)
{
	
}

void mcs51_t::execute_op(u8 op)
{
	m_last_op = op;

	switch (op)
	{
		case 0x00: nop(op);                             break; //NOP
		case 0x01: ajmp(op);                            break; //AJMP code addr
		case 0x02: ljmp(op);                            break; //LJMP code addr
		case 0x03: rr_a(op);                            break; //RR A
		case 0x04: inc_a(op);                           break; //INC A
		case 0x05: m_rwm = 1; inc_mem(op); m_rwm = 0;       break; //INC data addr

		case 0x06:
		case 0x07: inc_ir(op & 1);                      break; //INC @R0/@R1

		case 0x08:
		case 0x09:
		case 0x0a:
		case 0x0b:
		case 0x0c:
		case 0x0d:
		case 0x0e:
		case 0x0f: inc_r(op & 7);                       break; //INC R0 to R7

		case 0x10: m_rwm = 1; jbc(op); m_rwm = 0;           break; //JBC bit addr, code addr
		case 0x11: acall(op);                           break; //ACALL code addr
		case 0x12: lcall(op);                           break; //LCALL code addr
		case 0x13: rrc_a(op);                           break; //RRC A
		case 0x14: dec_a(op);                           break; //DEC A
		case 0x15: m_rwm = 1; dec_mem(op); m_rwm = 0;       break; //DEC data addr

		case 0x16:
		case 0x17: dec_ir(op & 1);                      break; //DEC @R0/@R1

		case 0x18:
		case 0x19:
		case 0x1a:
		case 0x1b:
		case 0x1c:
		case 0x1d:
		case 0x1e:
		case 0x1f: dec_r(op & 7);                       break; //DEC R0 to R7

		case 0x20: jb(op);                              break; //JB  bit addr, code addr
		case 0x21: ajmp(op);                            break; //AJMP code addr
		case 0x22: ret(op);                             break; //RET
		case 0x23: rl_a(op);                            break; //RL A
		case 0x24: add_a_byte(op);                      break; //ADD A, #data
		case 0x25: add_a_mem(op);                       break; //ADD A, data addr

		case 0x26:
		case 0x27: add_a_ir(op & 1);                    break; //ADD A, @R0/@R1

		case 0x28:
		case 0x29:
		case 0x2a:
		case 0x2b:
		case 0x2c:
		case 0x2d:
		case 0x2e:
		case 0x2f: add_a_r(op & 7);                     break; //ADD A, R0 to R7

		case 0x30: jnb(op);                             break; //JNB bit addr, code addr
		case 0x31: acall(op);                           break; //ACALL code addr
		case 0x32: reti(op);                            break; //RETI
		case 0x33: rlc_a(op);                           break; //RLC A
		case 0x34: addc_a_byte(op);                     break; //ADDC A, #data
		case 0x35: addc_a_mem(op);                      break; //ADDC A, data addr

		case 0x36:
		case 0x37: addc_a_ir(op & 1);                   break; //ADDC A, @R0/@R1

		case 0x38:
		case 0x39:
		case 0x3a:
		case 0x3b:
		case 0x3c:
		case 0x3d:
		case 0x3e:
		case 0x3f: addc_a_r(op & 7);                    break; //ADDC A, R0 to R7

		case 0x40: jc(op);                              break; //JC code addr
		case 0x41: ajmp(op);                            break; //AJMP code addr
		case 0x42: m_rwm = 1; orl_mem_a(op); m_rwm = 0;     break; //ORL data addr, A
		case 0x43: m_rwm = 1; orl_mem_byte(op); m_rwm = 0;  break; //ORL data addr, #data
		case 0x44: orl_a_byte(op);                      break;
		case 0x45: orl_a_mem(op);                       break; //ORL A, data addr

		case 0x46:
		case 0x47: orl_a_ir(op & 1);                    break; //ORL A, @RO/@R1

		case 0x48:
		case 0x49:
		case 0x4a:
		case 0x4b:
		case 0x4c:
		case 0x4d:
		case 0x4e:
		case 0x4f: orl_a_r(op & 7);                     break; //ORL A, RO to R7

		case 0x50: jnc(op);                             break; //JNC code addr
		case 0x51: acall(op);                           break; //ACALL code addr
		case 0x52: m_rwm = 1; anl_mem_a(op); m_rwm = 0;     break; //ANL data addr, A
		case 0x53: m_rwm = 1; anl_mem_byte(op); m_rwm = 0;  break; //ANL data addr, #data
		case 0x54: anl_a_byte(op);                      break; //ANL A, #data
		case 0x55: anl_a_mem(op);                       break; //ANL A, data addr

		case 0x56:
		case 0x57: anl_a_ir(op & 1);                    break; //ANL A, @RO/@R1

		case 0x58:
		case 0x59:
		case 0x5a:
		case 0x5b:
		case 0x5c:
		case 0x5d:
		case 0x5e:
		case 0x5f: anl_a_r(op & 7);                     break; //ANL A, RO to R7

		case 0x60: jz(op);                              break; //JZ code addr
		case 0x61: ajmp(op);                            break; //AJMP code addr
		case 0x62: m_rwm = 1; xrl_mem_a(op); m_rwm = 0;     break; //XRL data addr, A
		case 0x63: m_rwm = 1; xrl_mem_byte(op); m_rwm = 0;  break; //XRL data addr, #data
		case 0x64: xrl_a_byte(op);                      break; //XRL A, #data
		case 0x65: xrl_a_mem(op);                       break; //XRL A, data addr

		case 0x66:
		case 0x67: xrl_a_ir(op & 1);                    break; //XRL A, @R0/@R1

		case 0x68:
		case 0x69:
		case 0x6a:
		case 0x6b:
		case 0x6c:
		case 0x6d:
		case 0x6e:
		case 0x6f: xrl_a_r(op & 7);                     break; //XRL A, R0 to R7

		case 0x70: jnz(op);                             break; //JNZ code addr
		case 0x71: acall(op);                           break; //ACALL code addr
		case 0x72: orl_c_bitaddr(op);                   break; //ORL C, bit addr
		case 0x73: jmp_iadptr(op);                      break; //JMP @A+DPTR
		case 0x74: mov_a_byte(op);                      break; //MOV A, #data
		case 0x75: mov_mem_byte(op);                    break; //MOV data addr, #data

		case 0x76:
		case 0x77: mov_ir_byte(op & 1);                 break; //MOV @R0/@R1, #data

		case 0x78:
		case 0x79:
		case 0x7a:
		case 0x7b:
		case 0x7c:
		case 0x7d:
		case 0x7e:
		case 0x7f: mov_r_byte(op & 7);                  break; //MOV R0 to R7, #data

		case 0x80: sjmp(op);                            break; //SJMP code addr
		case 0x81: ajmp(op);                            break; //AJMP code addr
		case 0x82: anl_c_bitaddr(op);                   break; //ANL C, bit addr
		case 0x83: movc_a_iapc(op);                     break; //MOVC A, @A + m_pc
		case 0x84: div_ab(op);                          break; //DIV AB
		case 0x85: mov_mem_mem(op);                     break; //MOV data addr, data addr

		case 0x86:
		case 0x87: mov_mem_ir(op & 1);                  break; //MOV data addr, @R0/@R1

		case 0x88:
		case 0x89:
		case 0x8a:
		case 0x8b:
		case 0x8c:
		case 0x8d:
		case 0x8e:
		case 0x8f: mov_mem_r(op & 7);                   break; //MOV data addr,R0 to R7

		case 0x90: mov_dptr_byte(op);                   break; //MOV DPTR, #data
		case 0x91: acall(op);                           break; //ACALL code addr
		case 0x92: m_rwm = 1; mov_bitaddr_c(op); m_rwm = 0; break; //MOV bit addr, C
		case 0x93: movc_a_iadptr(op);                   break; //MOVC A, @A + DPTR
		case 0x94: subb_a_byte(op);                     break; //SUBB A, #data
		case 0x95: subb_a_mem(op);                      break; //SUBB A, data addr

		case 0x96:
		case 0x97: subb_a_ir(op & 1);                   break; //SUBB A, @R0/@R1

		case 0x98:
		case 0x99:
		case 0x9a:
		case 0x9b:
		case 0x9c:
		case 0x9d:
		case 0x9e:
		case 0x9f: subb_a_r(op & 7);                    break; //SUBB A, R0 to R7

		case 0xa0: orl_c_nbitaddr(op);                  break; //ORL C, /bit addr
		case 0xa1: ajmp(op);                            break; //AJMP code addr
		case 0xa2: mov_c_bitaddr(op);                   break; //MOV C, bit addr
		case 0xa3: inc_dptr(op);                        break; //INC DPTR
		case 0xa4: mul_ab(op);                          break; //MUL AB
		case 0xa5: illegal(op);                         break; //reserved

		case 0xa6:
		case 0xa7: mov_ir_mem(op & 1);                  break; //MOV @R0/@R1, data addr

		case 0xa8:
		case 0xa9:
		case 0xaa:
		case 0xab:
		case 0xac:
		case 0xad:
		case 0xae:
		case 0xaf: mov_r_mem(op & 7);                   break; //MOV R0 to R7, data addr

		case 0xb0: anl_c_nbitaddr(op);                  break; //ANL C,/bit addr
		case 0xb1: acall(op);                           break; //ACALL code addr
		case 0xb2: m_rwm = 1; cpl_bitaddr(op); m_rwm = 0;   break; //CPL bit addr
		case 0xb3: cpl_c(op);                           break; //CPL C
		case 0xb4: cjne_a_byte(op);                     break; //CJNE A, #data, code addr
		case 0xb5: cjne_a_mem(op);                      break; //CJNE A, data addr, code addr

		case 0xb6:
		case 0xb7: cjne_ir_byte(op & 1);                break; //CJNE @R0/@R1, #data, code addr

		case 0xb8:
		case 0xb9:
		case 0xba:
		case 0xbb:
		case 0xbc:
		case 0xbd:
		case 0xbe:
		case 0xbf: cjne_r_byte(op & 7);                 break; //CJNE R0 to R7, #data, code addr

		case 0xc0: push(op);                            break; //PUSH data addr
		case 0xc1: ajmp(op);                            break; //AJMP code addr
		case 0xc2: m_rwm = 1; clr_bitaddr(op); m_rwm = 0;   break; //CLR bit addr
		case 0xc3: clr_c(op);                           break; //CLR C
		case 0xc4: swap_a(op);                          break; //SWAP A
		case 0xc5: xch_a_mem(op);                       break; //XCH A, data addr

		case 0xc6:
		case 0xc7: xch_a_ir(op & 1);                    break; //XCH A, @RO/@R1

		case 0xc8:
		case 0xc9:
		case 0xca:
		case 0xcb:
		case 0xcc:
		case 0xcd:
		case 0xce:
		case 0xcf: xch_a_r(op & 7);                     break; //XCH A, RO to R7

		case 0xd0: pop(op);                             break; //POP data addr
		case 0xd1: acall(op);                           break; //ACALL code addr
		case 0xd2: m_rwm = 1; setb_bitaddr(op); m_rwm = 0;  break; //SETB bit addr
		case 0xd3: setb_c(op);                          break; //SETB C
		case 0xd4: da_a(op);                            break; //DA A
		case 0xd5: m_rwm = 1; djnz_mem(op); m_rwm = 0;      break; //DJNZ data addr, code addr

		case 0xd6:
		case 0xd7: xchd_a_ir(op & 1);                   break; //XCHD A, @R0/@R1

		case 0xd8:
		case 0xd9:
		case 0xda:
		case 0xdb:
		case 0xdc:
		case 0xdd:
		case 0xde:
		case 0xdf: djnz_r(op & 7);                      break; //DJNZ R0 to R7,code addr

		case 0xe0: movx_a_idptr(op);                    break; //MOVX A,@DPTR
		case 0xe1: ajmp(op);                            break; //AJMP code addr

		case 0xe2:
		case 0xe3: movx_a_ir(op & 1);                   break; //MOVX A, @R0/@R1

		case 0xe4: clr_a(op);                           break; //CLR A
		case 0xe5: mov_a_mem(op);                       break; //MOV A, data addr
		case 0xe6:
		case 0xe7: mov_a_ir(op & 1);                    break; //MOV A,@RO/@R1

		case 0xe8:
		case 0xe9:
		case 0xea:
		case 0xeb:
		case 0xec:
		case 0xed:
		case 0xee:
		case 0xef: mov_a_r(op & 7);                     break; //MOV A,R0 to R7

		case 0xf0: movx_idptr_a(op);                    break; //MOVX @DPTR,A
		case 0xf1: acall(op);                           break; //ACALL code addr

		case 0xf2:
		case 0xf3: movx_ir_a(op & 1);                   break; //MOVX @R0/@R1,A

		case 0xf4: cpl_a(op);                           break; //CPL A
		case 0xf5: mov_mem_a(op);                       break; //MOV data addr, A

		case 0xf6:
		case 0xf7: mov_ir_a(op & 1);                    break; //MOV @R0/@R1, A

		case 0xf8:
		case 0xf9:
		case 0xfa:
		case 0xfb:
		case 0xfc:
		case 0xfd:
		case 0xfe:
		case 0xff: mov_r_a(op & 7);                     break; //MOV R0 to R7, A
		default:
			illegal(op);
	}
}

extern "C" {

mcs51_t *
mcs51_create(const mcs51_callbacks_t *cb)
{
    mcs51_t *cpu = new mcs51_t();
    if (cb)
        cpu->cb = *cb;
    cpu->reset();
    return cpu;
}

void
mcs51_destroy(mcs51_t *cpu)
{
    delete cpu;
}

void
mcs51_reset(mcs51_t *cpu)
{
    if (cpu)
        cpu->reset();
}

int
mcs51_execute(mcs51_t *cpu, int cycles)
{
    return cpu ? cpu->execute(cycles) : 0;
}

void
mcs51_set_irq_line(mcs51_t *cpu, int line, int state)
{
    if (cpu)
        cpu->set_irq_line(line, state);
}

}
