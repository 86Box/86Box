/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: its board.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The Courier's board: the 80C186EB, its flash, RAM and settings EEPROM, the
// front panel, the serial cable, and the wiring to the signal processor.
#include "courieremulib.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <iterator>
#include <memory>
#include <vector>

#include "boot_block_flash.hpp"
#include "dsp.hpp"
#include "eb186.hpp"
#include "eeprom.hpp"
#include "factory_settings.hpp"
#include "i186.hpp"

using namespace courier_board;

namespace {
// By COURIER_MODEL_*. The signal processor's clock comes from an oscillator of
// its own, and is the same on both.
constexpr uint32_t CPU_CLOCKS[] = {20160000, 25804800};
// An average over the firmware rather than Intel's table of each instruction:
// the 5.93 CourierEmu found against the codec's sample count. In 1/65536ths.
constexpr uint32_t CYCLES_PER_INSTRUCTION = 388628;
constexpr size_t BUFFER = 4096;
// How far the signal processor may fall behind while the 80186 is not looking
// at it: 25 microseconds, a fifth of a codec sample.
constexpr uint32_t DSP_SLICE = 512;
constexpr uint32_t ROM_BASE = 0x80000;
// Divides all the clocks, so that a ratio of two does not need large numbers.
constexpr uint32_t CLOCK_STEP = 161280;
static_assert(DSP_CLOCK % CLOCK_STEP == 0 && CPU_CLOCKS[0] % CLOCK_STEP == 0 && CPU_CLOCKS[1] % CLOCK_STEP == 0);
} // namespace

struct courier_modem {
    courier_modem(int model, int board) : clock(CPU_CLOCKS[model]), board_id(board), cpu(*this), memory(0x100000) {}

    // --- What the processor sees ---
    uint8_t get(uint32_t a) const { return a < ROM_BASE || rom.array() ? memory[a] : rom.read(a); }
    uint8_t read8(uint32_t a) { return in_registers(a) ? uint8_t(register_read(a & 0xfe) >> (a & 1 ? 8 : 0)) : get(a); }
    uint16_t read16(uint32_t a) {
        if (in_registers(a)) return register_read(a & 0xfe);
        return uint16_t(get(a) | get((a + 1) & 0xfffff) << 8);
    }
    void write8(uint32_t a, uint8_t v) {
        if (in_registers(a)) register_write(a & 0xfe, v);
        else if (a < ROM_BASE) memory[a] = v;
        else rom.write(a, uint16_t(a & 1 ? v << 8 : v), a & 1 ? 0xff00 : 0xff, rom_power());
    }
    void write16(uint32_t a, uint16_t v) {
        if (in_registers(a)) { register_write(a & 0xfe, v); return; }
        if (a >= ROM_BASE && !(a & 1)) { rom.write(a, v, 0xffff, rom_power()); return; }
        write8(a, uint8_t(v));
        write8((a + 1) & 0xfffff, uint8_t(v >> 8));
    }
    uint16_t in(uint16_t port, int size) {
        if (registers_in_io && port >= registers_base) return register_read(port & 0xfe);
        if (port >= 0x18 && port < 0x80) catch_up();
        const uint16_t v = port_read(port);
        return size == 1 ? v : uint16_t(v | port_read(uint16_t(port + 1)) << 8);
    }
    void out(uint16_t port, uint16_t v, int size) {
        if (registers_in_io && port >= registers_base) { register_write(port & 0xfe, v); return; }
        port_write(port, uint8_t(v));
        if (size == 2) port_write(uint16_t(port + 1), uint8_t(v >> 8));
        schedule();
    }

    // P1.6 is the flash's programming voltage: on when low.
    bool rom_power() const { return !(other[0x56 / 2] & 0x40); }

    // --- The processor's own registers ---
    bool in_registers(uint32_t a) const { return !registers_in_io && (a & 0xfff00) == registers_base; }
    uint16_t register_read(unsigned reg) {
        settle();
        if (reg >= 0x02 && reg <= 0x1e) return interrupts.read(reg);
        if (reg >= 0x30 && reg <= 0x46) return timers.read(reg);
        if (reg >= 0x60 && reg <= 0x6a) return serial.read(reg);
        if (reg == 0x52) return pins(0x50, 0xff);
        // Port 2: bit 5 is the receive line, bit 7 the EEPROM's data. Bits 0, 2,
        // 4 and 5 are inputs whatever the direction register says. Bit 6 is
        // option switch 1, the DTR override: high when it is off.
        if (reg == 0x5a) return pins(0x58, uint8_t((switches & COURIER_SWITCH_DTR_OVERRIDE ? 0x1f : 0x5f) | (line.level() ? 0x20 : 0) | (eeprom.out() ? 0x80 : 0)), 0x35);
        return other[reg / 2];
    }
    // A pin gives its latch if it is an output and its input if it is not.
    uint8_t pins(unsigned port, uint8_t input, uint8_t only_inputs = 0) const {
        const uint16_t inputs = other[port / 2] | only_inputs, latched = other[(port + 6) / 2];
        return uint8_t((input & inputs) | (latched & ~inputs));
    }
    void register_write(unsigned reg, uint16_t v) {
        settle();
        if (reg >= 0x02 && reg <= 0x1e) interrupts.write(reg, v);
        else if (reg >= 0x30 && reg <= 0x46) timers.write(reg, v);
        else if (reg >= 0x60 && reg <= 0x6a) {
            const int byte = serial.write(reg, v, cycles());
            if (byte >= 0 && from_modem.size() < BUFFER) from_modem.push_back(uint8_t(byte));
        } else {
            other[reg / 2] = v;
            if (reg == 0xa8) {
                registers_in_io = !(v & 0x1000);
                registers_base = registers_in_io ? (v & 0xffu) << 8 : (v & 0xfffu) << 8;
                cpu.escape_trap = v & 0x8000;
            }
            if (reg == 0x56 && dsp) { catch_up(); dsp->pins(!(v & 0x02), !(v & 0x08), !(v & 0x80)); }
            if (reg == 0x56 || reg == 0x5e)
                eeprom.pins(other[0x56 / 2] & 0x20, other[0x56 / 2] & 0x04, other[0x5e / 2] & 0x80);
        }
        schedule();
    }

    // --- The board's ports ---
    void port_write(uint16_t port, uint8_t v) {
        if (dsp && Mailbox::cpu_port(port)) { catch_up(); dsp->mailbox.cpu_write(port, v); return; }
        if (port >= sizeof latch) return;
        // The firmware pulses this bit at least every 0.4 s. The board
        // resets itself about 1.5 s after the pulses stop.
        if (port == 0 && (v & ~latch[0] & 0x40)) { watchdog = cycles() + clock * 3ull / 2; schedule(); }
        latch[port] = v;
        if (port == 0x10) relays_set = true;
        if (!dsp) return;
        catch_up();
        dsp->off_hook = off_hook();
        // The gate is open when low. The level is ATL's two bits; what each
        // step is worth has not been measured.
        static constexpr double GAIN[] = {0.25, 0.4, 0.63, 1.0};
        dsp->speaker_gain = latch[0x12] & 0x10 ? 0 : GAIN[latch[0x12] >> 5 & 3];
    }
    // Bit 0 is the hook relay. In most countries bit 2 goes low 10 ms after it, but not
    // as the UK, where all of them stay high. They are too before the first write.
    bool off_hook() const { return relays_set && (latch[0x10] & 0x01); }
    // The board returns what the computer sends by itself while this is low. The
    // firmware has it so after ATE1, until a call.
    bool echo() const { return !(latch[0x0c] & 0x20); }
    uint8_t port_read(uint16_t port) const {
        if (dsp && Mailbox::cpu_port(port)) return dsp->mailbox.cpu_read(port);
        switch (port) {
        // Four inputs nothing drives, the latch's own outputs, and the second
        // serial port's receive flag, which has nothing to receive.
        case 0x00: return uint8_t(0x33 | (latch[0] & 0xc4));
        case 0x12: return uint8_t(~switch_pins());
        case 0x14: {
            uint8_t v = switches & COURIER_SWITCH_CARRIER_OVERRIDE ? 0xfb : 0xff;
            // The ring detector follows the ringing current, 20 cycles a
            // second, and pulls low on one half of each.
            if (ringing && cycles() / (clock / 40) % 2) v &= uint8_t(~0x02);
            if (signals & COURIER_DTR) v &= uint8_t(~0x01); // DTR is low when asserted
            if (!strap()) v &= uint8_t(~0x08);
            return v;
        }
        default: return 0xff;
        }
    }
    // The option switches that pull a pin of port 12h low when closed, found by
    // what the firmware does, and says in ATY15, with each pin low. They are in
    // the flags' order, but the external modem has two the other way round.
    uint8_t switch_pins() const {
        const uint8_t low = uint8_t(switches), two = low & (COURIER_SWITCH_QUIET_ANSWER | COURIER_SWITCH_FACTORY);
        if (board_id == COURIER_BOARD_INTERNAL || !two || two == (COURIER_SWITCH_QUIET_ANSWER | COURIER_SWITCH_FACTORY)) return low;
        return uint8_t(low ^ (COURIER_SWITCH_QUIET_ANSWER | COURIER_SWITCH_FACTORY));
    }
    // The firmware pulls four lines low in turn to read the board's number.
    bool strap() const {
        static constexpr struct { uint8_t port, mask, bit; } LINES[] = {
            {0x14, 0x40, 3}, {0x12, 0x02, 2}, {0x14, 0x10, 1}, {0x14, 0x20, 0}};
        for (const auto &l : LINES)
            if (!(latch[l.port] & l.mask)) return board_id >> l.bit & 1;
        return true;
    }

    // --- Time ---
    uint64_t cycles() const { return now >> 16; }
    void request(unsigned events) {
        for (int i = 0; i < 3; ++i) if (events >> i & 1) interrupts.timer(i);
        // Timer 0 runs at exactly 5 ms with its interrupt off, which leaves
        // only its output pin to be the 5 ms tick that INT3's handler counts.
        // Inferred from the firmware, not traced on a board.
        if (events & Timers::T0OUT) { interrupts.pin(Interrupts::INT3, false); interrupts.pin(Interrupts::INT3, true); }
    }
    void line_changed() {
        const bool high = line.level();
        // The line goes to INT1 as it is and to timer 1's input inverted, so
        // the timer runs for the length of a start bit and INT1 ends it.
        request(timers.advance(cycles()));
        timers.gate(!high);
        interrupts.pin(Interrupts::INT1, high);
        serial.line(high, cycles());
    }
    // The DSP's XF pin drops for a moment every third codec sample. It goes to
    // INT0, and its return is the edge the 80186 takes.
    void catch_up() {
        if (!dsp) return;
        if (dsp->advance(cycles() * (DSP_CLOCK / CLOCK_STEP) / (clock / CLOCK_STEP))) {
            interrupts.pin(Interrupts::INT0, false);
            interrupts.pin(Interrupts::INT0, true);
        }
    }
    // Bring every device up to the present.
    void settle() {
        if (!line.busy() && !to_modem.empty()) {
            line.send(to_modem.front(), cycles());
            to_modem.pop_front();
            line_changed();
        }
        while (line.next() <= cycles()) {
            line.advance();
            if (!line.busy() && echo() && from_modem.size() < BUFFER) from_modem.push_back(line.character());
            if (!line.busy() && !to_modem.empty()) {
                line.send(to_modem.front(), cycles());
                to_modem.pop_front();
            }
            line_changed();
        }
        request(timers.advance(cycles()));
        const unsigned events = serial.advance(cycles());
        if (events & Serial::RECEIVED) interrupts.serial(false);
        if (events & Serial::SENT) interrupts.serial(true);
        catch_up();
    }
    void schedule() { next_event = std::min({line.next(), timers.next(), serial.next(), dsp ? cycles() + DSP_SLICE : NEVER, watchdog}); }

    void run(uint64_t length) {
        // The last instruction usually runs a little past the end. The next
        // run is shorter by that much, or the line would gain a sample.
        const uint64_t end = due += length;
        settle();
        schedule();
        while (now < end) {
            if (cycles() >= watchdog) {
                // What it has already sent is on its way to the computer.
                auto sent = std::move(from_modem);
                reset();
                from_modem = std::move(sent);
            }
            if (cycles() >= next_event) { settle(); schedule(); }
            if (interrupts.pending() && (cpu.f & cpu.IF) && !cpu.shadow) {
                const unsigned vector = interrupts.acknowledge();
                ++taken[vector];
                cpu.interrupt(vector);
            }
            if (cpu.halted) {
                now = std::max(now, std::min(end, next_event == NEVER ? end : next_event << 16));
                if (cycles() < next_event) break;
                continue;
            }
            cpu.step();
            ++instructions;
            now += CYCLES_PER_INSTRUCTION;
        }
    }

    void reset() {
        std::fill(memory.begin(), memory.begin() + ROM_BASE, uint8_t(0));
        std::memset(latch, 0xff, sizeof latch);
        latch[0] = 0;
        relays_set = false;
        watchdog = NEVER;
        std::memset(other, 0, sizeof other);
        rom.reset();
        registers_in_io = true;
        registers_base = 0xff00;
        to_modem.clear();
        from_modem.clear();
        interrupts.reset();
        timers.reset(cycles());
        serial.reset();
        serial.cts(signals & COURIER_RTS, cycles());
        if (dsp) { dsp->pins(true, false, false); dsp->mailbox.reset(); dsp->off_hook = false; dsp->speaker_gain = 0; }
        cpu.reset();
        cpu.escape_trap = false;
        line_changed();
        schedule();
    }

    const uint32_t clock;
    uint64_t part = 0; // of a cycle that run() still owes, in millionths
    int board_id;
    unsigned signals = 0, switches = COURIER_SWITCHES_DEFAULT;
    bool ringing = false;
    std::unique_ptr<SignalProcessor> dsp;
    I186<courier_modem> cpu;
    std::vector<uint8_t> memory;
    BootBlockFlash rom{memory.data() + ROM_BASE};
    Interrupts interrupts;
    Timers timers;
    Serial serial;
    SerialLine line;
    Eeprom eeprom;
    uint8_t latch[0x60]{};
    bool relays_set = false;
    uint16_t other[128]{};
    bool registers_in_io = true;
    uint32_t registers_base = 0xff00;
    uint64_t now = 0, due = 0, next_event = 0, watchdog = NEVER, instructions = 0, taken[32]{};
    std::deque<uint8_t> to_modem, from_modem;
};

extern "C" {

// Its table has a name in 16 bytes, filled up with !, and what goes with it. In
// versions before 7.4.16 an entry is 110 bytes. NULL if there is no such country.
static const uint8_t *country_entry(const uint8_t *rom, size_t size, int country) {
    static const char first[] = "US/Canada!";
    constexpr size_t entry = 121;
    if (courier_rom_model(rom, size) < 0 || country < 0 || country > 0xff) return nullptr;
    const uint8_t *at = std::search(rom, rom + size, first, first + sizeof first - 1);
    if (size_t(rom + size - at) < entry * size_t(country + 1)) return nullptr;
    if (country && at[entry] != 'J') return nullptr; // Japan is the second
    at += entry * size_t(country);
    int length = 0;
    while (length < COURIER_COUNTRY_LENGTH && at[length] >= ' ' && at[length] < 0x7f && at[length] != '!') ++length;
    return length >= 2 && length < COURIER_COUNTRY_LENGTH && at[length] == '!' ? at : nullptr;
}
int courier_rom_country(const uint8_t *rom, size_t size, int country, char *name) {
    const uint8_t *at = country_entry(rom, size, country);
    if (!at) return -1;
    while (*at != '!') *name++ = char(*at++);
    *name = 0;
    return 0;
}
int courier_settings_set_country(uint8_t *settings, const uint8_t *rom, size_t rom_size, int country) {
    static const struct { const char *name; int at; } TIMES[] = {{"S6", 23}, {"S7", 26}, {"S8", 30}, {"S11", 37}};
    const uint8_t *entry = country_entry(rom, rom_size, country);
    if (!entry || courier_settings_set(settings, "COUNTRY", country) < 0) return -1;
    for (const auto &x : TIMES) courier_settings_set(settings, x.name, entry[x.at]);
    // The byte before S39 has the signal made louder by up to 15 dB, which S39 takes
    // back. Where it is 0 the level is the usual one.
    uint8_t factory[COURIER_SETTINGS_SIZE];
    courier_settings_factory(factory);
    courier_settings_set(settings, "S39", entry[49] ? entry[49] : courier_settings_get(factory, "S39"));
    return 0;
}

int courier_rom_model(const uint8_t *rom, size_t size) {
    static const char name[] = "USRobotics";
    // Every one opens the reset vector with CLI and MOV DX,0FFA4h.
    if (!rom || size != COURIER_ROM_SIZE || std::memcmp(rom + size - 16, "\xfa\xba\xa4\xff", 4) ||
        std::search(rom, rom + size, name, name + sizeof name - 1) == rom + size)
        return -1;
    // The firmware sets timer 0 to 5 ms of its own board's clock, a quarter of
    // which the timer counts: MOV word ptr [0FF32h],count.
    static const uint8_t set[] = {0xc7, 0x06, 0x32, 0xff};
    const uint8_t *at = std::search(rom, rom + size - 16, set, set + sizeof set);
    const uint32_t count = at[4] | at[5] << 8;
    for (size_t i = 0; i < std::size(CPU_CLOCKS); ++i)
        if (count == CPU_CLOCKS[i] / 4 / 200) return int(i);
    return -1;
}
courier_t *courier_new(const uint8_t *rom, size_t size, const uint8_t *dsp_rom, size_t dsp_size,
                       const uint8_t *settings, int board_id) {
    const int model = courier_rom_model(rom, size);
    if (model < 0) return nullptr;
    // The DSP's starts with a branch, 7980, low byte first: this catches a dump
    // with its bytes swapped, which is otherwise a modem without a dial tone.
    if (dsp_rom && (dsp_size != COURIER_DSP_ROM_SIZE || dsp_rom[0] != 0x80 || dsp_rom[1] != 0x79)) return nullptr;
    auto modem = std::make_unique<courier_modem>(model, board_id & 15);
    std::memcpy(modem->memory.data() + ROM_BASE, rom, size);
    if (dsp_rom) modem->dsp = std::make_unique<SignalProcessor>(dsp_rom);
    std::memcpy(modem->eeprom.data.data(), settings ? settings : FACTORY_SETTINGS, COURIER_SETTINGS_SIZE);
    modem->reset();
    return modem.release();
}
void courier_free(courier_t *m) { delete m; }
void courier_reset(courier_t *m) { m->reset(); }
void courier_run(courier_t *m, uint32_t us) {
    m->part += uint64_t(us) * m->clock;
    const uint64_t whole = m->part / 1000000;
    m->part %= 1000000;
    m->run(whole << 16);
}

void courier_set_line(courier_t *m, uint32_t baud, int data, int parity, int stop) {
    if (baud) m->line.format(double(m->clock) / baud, std::clamp(data, 5, 8), char(parity), std::clamp(stop, 1, 2));
}
void courier_set_signals(courier_t *m, unsigned signals) {
    m->signals = signals;
    m->serial.cts(signals & COURIER_RTS, m->cycles());
}
void courier_set_switches(courier_t *m, unsigned switches) { m->switches = switches; }
size_t courier_write(courier_t *m, const uint8_t *data, size_t size) {
    size = std::min(size, BUFFER - std::min(BUFFER, m->to_modem.size()));
    m->to_modem.insert(m->to_modem.end(), data, data + size);
    return size;
}
size_t courier_read(courier_t *m, uint8_t *data, size_t size) {
    size = std::min(size, m->from_modem.size());
    std::copy_n(m->from_modem.begin(), size, data);
    m->from_modem.erase(m->from_modem.begin(), m->from_modem.begin() + long(size));
    return size;
}
static size_t take(std::deque<int16_t> &from, int16_t *to, size_t count) {
    count = std::min(count, from.size());
    std::copy_n(from.begin(), count, to);
    from.erase(from.begin(), from.begin() + long(count));
    return count;
}
size_t courier_line_write(courier_t *m, const int16_t *samples, size_t count) {
    if (!m->dsp) return count;
    auto &q = m->dsp->line_in;
    count = std::min(count, COURIER_LINE_RATE - std::min<size_t>(COURIER_LINE_RATE, q.size()));
    q.insert(q.end(), samples, samples + count);
    return count;
}
size_t courier_line_read(courier_t *m, int16_t *s, size_t n) { return m->dsp ? take(m->dsp->line_out, s, n) : 0; }
size_t courier_speaker_read(courier_t *m, int16_t *s, size_t n) { return m->dsp ? take(m->dsp->speaker_out, s, n) : 0; }
int courier_off_hook(const courier_t *m) { return m->off_hook(); }
void courier_set_ring(courier_t *m, int ringing) { m->ringing = ringing; }

unsigned courier_lamps(const courier_t *m) {
    const uint8_t panel = m->latch[0x14];
    return (panel & 0x10 ? 0 : COURIER_LAMP_AA) | (panel & 0x01 ? 0 : COURIER_LAMP_CD) |
           (m->off_hook() ? COURIER_LAMP_OH : 0) |
           (m->latch[0x12] & 0x02 ? 0 : COURIER_LAMP_MR) | (panel & 0x02 ? 0 : COURIER_LAMP_CS) |
           (panel & 0x80 ? 0 : COURIER_LAMP_SYN) | (panel & 0x20 ? 0 : COURIER_LAMP_ARQ);
}
unsigned courier_status(const courier_t *m) {
    const uint8_t panel = m->latch[0x14];
    return (panel & 0x02 ? 0 : COURIER_CTS) | (panel & 0x08 ? 0 : COURIER_DSR) | (panel & 0x01 ? 0 : COURIER_DCD);
}
const uint8_t *courier_settings(const courier_t *m) { return m->eeprom.data.data(); }
void courier_stats(const courier_t *m, courier_stats_t *s) {
    s->cycles = m->cycles();
    s->instructions = m->instructions;
    std::memcpy(s->interrupts, m->taken, sizeof s->interrupts);
    s->faults = m->cpu.faults;
    s->cs = m->cpu.s[m->cpu.CS];
    s->ip = m->cpu.ip;
    s->dsp_pc = s->codec_rate = 0;
    s->dsp_instructions = s->dsp_faults = 0;
    if (m->dsp) {
        s->dsp_pc = m->dsp->core().program_counter();
        s->codec_rate = m->dsp->sample_rate();
        s->dsp_instructions = m->dsp->core().instruction_count();
        s->dsp_faults = m->dsp->faults();
    }
}
const uint8_t *courier_rom(const courier_t *m, uint64_t *changes) {
    if (changes) *changes = m->rom.changes;
    return m->memory.data() + ROM_BASE;
}
uint8_t courier_peek(const courier_t *m, uint32_t a) { return m->memory[a & 0xfffff]; }
}
