// SPDX-License-Identifier: BSD-3-Clause
// Standalone TMS320C5x core. Opcode implementation adapted from MAME's
// BSD-3-Clause tms320c5x core, copyright Ville Linde.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <deque>
#include <string>
#include <string>
#include <vector>

namespace courier {

// Passive, opt-in board timeline shared by the CPU lane model and DSP core.
// DSP rows have no CPU timestamp: execution order is exact, but a catch-up
// batch can represent earlier CPU work. Adjacent CPU stamps are observations,
// not physical-time bounds, and must never be interpolated.
struct BoardLaneTrace {
    using Row = std::array<uint64_t, 8>;
    bool enabled = true, armed = false;
    uint64_t full_reads = 0, epoch = 0;
    uint16_t trigger_pc = 0, trigger_return = 0, trigger_data = 0, idle_word = 0;
    std::size_t post_remaining = 0, trigger_index = 0;
    std::deque<Row> recent, snapshot;

    void arm()
    {
        armed = true;
        ++epoch;
        full_reads = 0;
        post_remaining = trigger_index = 0;
        recent.clear();
        snapshot.clear();
    }
    void record(const Row &row, bool full = false, bool eligible = true)
    {
        if (!enabled || !armed) return;
        if (recent.size() >= 2048) recent.pop_front();
        recent.push_back(row);
        if (full) ++full_reads;
        if (snapshot.empty() && full && eligible) {
            snapshot = recent;
            trigger_index = snapshot.size() - 1;
            post_remaining = 256;
        } else if (post_remaining) {
            snapshot.push_back(row);
            --post_remaining;
        }
    }
};

// Default Courier TMS320C51 on-chip memory: 1056 words of DARAM, 1K of SARAM and 8K of ROM.
// The map is confirmed by the board probes in artifacts/dsp-memory-test-2806.
// Model::C53 instead selects 16K ROM and 3K SARAM at program 4000/data 0800.
//
// The guide's three maps, checked region by region against what follows:
//
// The board runs MP/MC=0 - PMST reads 00b0 - so the ROM window is live.
//
//   program, MP/MC=0   0000-1FFF on-chip ROM, 8K
//                      2000-23FF SARAM if PMST.RAM, else external
//                      2400-FDFF external
//                      FE00-FFFF DARAM B0 if CNF, else external
//   program, MP/MC=1   as above, but 0000-1FFF is external too
//   data               0000-005F memory-mapped registers
//                      0060-007F DARAM B2      0080-00FF reserved
//                      0100-02FF DARAM B0, reserved when CNF
//                      0300-04FF DARAM B1      0500-07FF reserved
//                      0800-0BFF SARAM if PMST.OVLY, else external
//                      0C00-FFFF external
//
// Two things matter for this board. The SARAM is one physical memory
// reached from both spaces, which is the point of OVLY and why the two spaces
// cannot be backed by separate storage there. And **the whole top of data
// space is external** - data space is external from 0x0C00 upward,
// and program space from 0x2400 upward with CNF clear, as
// this firmware runs it. So an external address in 0x8000-0xFEFF is an
// ordinary off-chip bus cycle in either space, and one RAM answering both is
// a board that does not separate the two strobes rather than a trick. That is
// the shared window declared below.
//
// The part is a 'C51, measured on both boards: 8K of on-chip ROM at
// 0x0000-0x1FFF and 1K of SARAM. See artifacts/dsp-memory-test-2806. MP/MC
// reads 0, so this window is mapped on the real board and is not the fixture
// it used to be - dumps/dsp-onchip-rom-20mhz-8k has its contents.
constexpr uint16_t C5X_B2_FIRST = 0x0060, C5X_B2_WORDS = 0x0020;
constexpr uint16_t C5X_B0_FIRST = 0x0100, C5X_B0_WORDS = 0x0200;
constexpr uint16_t C5X_B1_FIRST = 0x0300, C5X_B1_WORDS = 0x0200;
// SARAM. The 9K part's block is at 0x0800-0x2bff in *both* spaces, which is
// what this core used to assume. The 'C51 is not like that: its 1K sits at
// program 0x2000-0x23FF and data 0x0800-0x0BFF - **one physical memory at two
// different addresses**. Measured: writing data 0x0800 and data 0x0A00 reads
// back from program 0x2000 and program 0x2200
// (artifacts/dsp-memory-test-2806/sweep). So the two windows are separate
// windows into independent physical SARAM storage, isolated from external RAM.
constexpr uint16_t C5X_SARAM_DATA_FIRST = 0x0800;
// CNF moves B0 out of data space and into the top of program space.
constexpr uint16_t C5X_B0_PROGRAM_FIRST = 0xFE00;
constexpr uint16_t C5X_DATA_EXTERNAL_FIRST = 0x0800;
// The board's own memory, not the part's. Two 32Kx8 SRAMs give 32K words at
// program 0x8000-0xffff, and that same RAM answers data space: 302's prologue
// block-moves its mailbox helper into SARAM with `bldp` from data 0x80f5,
// which only yields code if a data read there returns the downloaded program.
// The top page is not RAM - the firmware's ASIC window is DP 0x1fe/0x1ff -
// so the shared window stops below it. See CourierEmu, docs/dsp-map-302.md.
constexpr uint16_t C5X_SHARED_FIRST = 0x8000, C5X_SHARED_LAST = 0xFEFF;
// ...but only for an image whose program actually lives there. main211.xmf
// presents a first segment at origin 0x0000 alongside one at 0x8000, and which
// of those is the real payload is unresolved (see CourierEmu, docs/dsp-map-302.md). For
// such an image the harness cannot say where the board's RAM sits, so the
// window is disabled rather than guessed at, and its data space behaves as it
// did before the window existed.

// The ASIC's TDM slot rate with no codec on the port, and the stand-in the
// board's AC01 runs at until the firmware programs its A and B dividers.
// Both are frame periods in C5x cycles.
inline constexpr unsigned TDM_FRAME_PERIOD_CYCLES = 258;
inline constexpr unsigned AC01_POWERUP_FRAME_PERIOD_CYCLES = 5600;  // 7200 Hz at 40.32 MHz

class C5xCore {
public:
    struct State {
        uint16_t pc;
        uint16_t op;
        int32_t acc;
        int32_t accb;
        int32_t preg;
        uint16_t treg0;
        uint16_t treg1;
        uint16_t treg2;
        std::array<uint16_t, 8> ar;
        uint16_t dp;
        uint16_t arp;
        uint16_t arcr;
        uint16_t indx;
        uint16_t flags;
        bool idle;
        uint64_t instructions;
        uint64_t cycles;
    };

    struct IoEvent {
        bool write;
        uint16_t port;
        uint16_t value;
        uint16_t pc;
        uint64_t instruction;
    };

    // Per-port totals, kept as the accesses happen. These used to be
    // recovered by scanning the whole m_io_events log on every query, which
    // is linear in the length of the run: the ROM-load loops in bridge.py
    // ask for them once per single-step, so the cost of loading a block grew
    // with how much had already been loaded. Counting here makes the query
    // O(1) and independent of the event log.
    struct PortStat {
        uint64_t reads, writes;
        uint16_t last_read, last_write;
        uint16_t last_read_pc, last_write_pc;
    };

    struct DataEvent {
        uint16_t address;
        uint16_t value;
        uint16_t pc;
        uint64_t instruction;
    };

    struct SerialState {
        uint16_t drr, dxr, spc;
        uint64_t drr_reads, dxr_writes, spc_writes, rx_consumed, rx_queued;
        uint64_t codec_rx_consumed, codec_rx_queued;
        uint16_t last_drr_pc, last_dxr_pc, last_spc_pc;
        uint16_t trcv, tdxr, tspc;
        uint64_t trcv_reads, tdxr_writes, tspc_writes;
        uint16_t last_trcv_pc, last_tdxr_pc, last_tspc_pc;
        uint64_t line_tx_writes, line_tx_nonzero, line_frame_interrupts;
        // Frame edges that raised neither RINT nor XINT because both halves
        // of the primary port were still in reset. A non-zero count against a
        // stalled datapump says the port was never released, rather than that
        // the frame clock stopped.
        uint64_t serial_frame_suppressed;
        // DP as the one-deep interrupt shadow currently holds it. RETE and
        // RETI restore ST0 wholesale, so this is the page an interrupt return
        // is about to reinstate.
        uint64_t shadow_dp;
        // Where DP was last written, and by what: 1 LDP #k, 2 LDP @mem,
        // 3 LST #0, 4 an interrupt return's context restore, 5 reset.
        uint64_t last_dp_pc, last_dp_value, last_dp_source;
        // The first CALA whose target left the loaded program images, with
        // the DP and ACC it ran with. A computed call into low memory is how
        // this part loses itself, and after it the ROM rewrites DP, so the
        // state has to be latched where it happens.
        uint64_t stray_cala_pc, stray_cala_target, stray_cala_dp;
        // How often the datapump wrote the line DAC slot, and how many
        // codec frames collected those writes. Their ratio is how many
        // datapump samples the model folds into one line sample.
        uint64_t line_dac_writes, line_dac_frames;
        uint16_t line_tx_last, line_tx_last_pc, imr, v8_rx_state, v8_rx_peak, codec_rx_peak;
        uint64_t negotiation_loop_entries;
        uint16_t negotiation_loop_pc, negotiation_source, negotiation_pair, negotiation_source_value, negotiation_pair_value;
        int32_t negotiation_acc;
        uint64_t v8_dispatches;
        uint16_t v8_record, v8_handler, v8_countdown, v8_flags, v8_dispatch_pc;
        uint16_t v8_dispatch_dp;
        uint16_t negotiation_d76, negotiation_d77, negotiation_d78, negotiation_d79;
        uint16_t negotiation_d26, negotiation_indx, negotiation_arp, negotiation_pm;
        // Trans-hybrid return: frames the loop delivered and the loudest one.
        uint64_t hybrid_frames;
        uint16_t hybrid_peak;
    };

    // The TLC320AC01 on the DSP's serial port. See CourierEmu, docs/ac01-codec-protocol.md:
    // the DAC word is 14 bits with two control bits in its LSBs, `11` requests a
    // secondary frame, and that frame carries a control-register write. The
    // conversion rate is the part's own, from the A and B registers off MCLK,
    // because the firmware puts it in free-run mode.
    struct CodecState {
        uint16_t registers[9];
        // Diagnostics for "the queue is fed but nothing is consumed": what the
        // native codec queue actually holds, and where the frame driver's next
        // edge sits against the cycle counter it is compared against.
        uint64_t codec_rx_size, line_frame_next_cycle, cycles, rx_empty_frames;
        int32_t line_frame_irq;
        uint32_t mclk_hz;
        uint64_t sample_rate_millihz;
        unsigned frame_period;
        uint64_t secondary_frames, register_writes, register_reads;
        uint64_t phase_shifts, primary_frames, frames_clocked;
        uint16_t last_control_word;
        bool rate_programmed, secondary_pending, force_secondary;
        bool free_run, high_pass_enabled, loopback, sixteen_bit;
        uint8_t input_gain, output_gain, monitor_gain, input_select;
    };

    // Where a C5x address lands. The two parts that move are the boot ROM,
    // which appears at the bottom of program space only in microcomputer
    // mode, and DARAM B0, which CNF swaps between data 0x0100 and program
    // 0xfe00. Everything else is off-chip or reserved.
    enum class Region { Rom, Daram, Saram, Registers, Reserved, Shared, Global, External };

    struct MemoryMap {
        // Sampled from the pin and the mode bits, so a run can report which
        // map it ran under rather than leaving it implied.
        uint16_t mpmc_pin, mpmc, ovly, ram, cnf, iptr;
        // The wait-state registers, which say which regions the firmware
        // expects to be off-chip. This core does not delay on them; it
        // records them so a run reports the board it thinks it is on.
        uint16_t pdwsr, iowsr, cwsr;
        bool rom_present;
        uint64_t program_rom, program_daram, program_saram, program_external;
        uint64_t data_registers, data_daram, data_saram, data_reserved, data_shared, data_external;
        // Fetches from on-chip ROM this harness does not have. An XMF carries
        // the downloaded program and nothing else, so in microcomputer mode
        // every one of these is a hole rather than a byte.
        uint64_t rom_holes;
    };

    using IoRead = std::function<uint16_t(uint16_t)>;
    using IoWrite = std::function<void(uint16_t, uint16_t)>;

    enum class Model { C51, C52, C53 };
    explicit C5xCore(Model model = Model::C51);
    void set_separate_global_memory(bool enabled) { m_separate_global_memory = enabled; invalidate_maps(); }
    void reset();
    void load_program(const uint16_t *words, std::size_t count, uint16_t origin = 0);
    void load_data(const uint16_t *words, std::size_t count, uint16_t origin = 0);
    void load_rom(const uint16_t *words, std::size_t count, uint16_t origin = 0);
    void set_mpmc_pin(uint16_t level);
    void set_host_io_base(uint16_t base) { m_host_io_base = base; }
    void set_shared_window(uint16_t first, uint16_t last);
    MemoryMap memory_map() const;
    void set_io_callbacks(IoRead read, IoWrite write);
    // Flash where the program is: its writes, from `first` up, are the board's to
    // act on, and change nothing here.
    void set_program_write_callback(uint16_t first, IoWrite write);
    void set_io(uint16_t port, uint16_t value);
    void queue_io_rx(uint16_t port, const uint16_t *words, std::size_t count);
    void configure_host_mailbox(bool enabled) { m_host_mailbox = enabled; }
    uint64_t xf_falling_edges() const { return m_xf_falling_edges; }
    uint64_t reset_generation() const { return m_reset_generation; }
    void host_write(uint16_t address, uint16_t value);
    void queue_serial_rx(const uint16_t *samples, std::size_t count);
    void queue_codec_rx(const uint16_t *samples, std::size_t count);
    void queue_line_rx(const uint16_t *samples, std::size_t count);
    static void prepare_line_input(double source_rate, double codec_rate);
    void set_line_input_rate(double rate, unsigned cushion, bool prepared_only);
    // `return_scale` is 1/256ths of the transmit sample; `delay` is in codec
    // frames. Zero scale opens the loop and drops the delay line.
    void set_hybrid_return(uint32_t return_scale, uint32_t delay);
    uint32_t hybrid_return() const { return m_hybrid_return; }
    std::size_t hybrid_line_size() const { return m_hybrid_line.size(); }
    uint64_t hybrid_frames() const { return m_hybrid_frames; }
    uint16_t hybrid_peak() const { return m_hybrid_peak; }
    // Quad NAC digital highway: one G.711 octet in each direction per 8 kHz
    // frame. This is deliberately separate from the AC01's 16-bit words.
    void configure_digital_pcm(bool enabled, uint16_t idle_codeword = 0xff,
        uint32_t clock_hz = 20'160'000);
    void queue_g711_rx(const uint8_t *codewords, std::size_t count);
    // Take back the last `count` queued receive octets, which are the ones
    // fed furthest ahead and so the only ones the C5x cannot have consumed.
    std::size_t drop_g711_rx_tail(std::size_t count)
    {
        count = std::min(count, m_g711_rx.size());
        for (std::size_t index = 0; index < count; ++index) m_g711_rx.pop_back();
        return count;
    }
    uint64_t g711_rx_underruns() const { return m_g711_rx_underruns; }
    std::size_t g711_rx_pending() const { return m_g711_rx.size(); }
    const std::vector<uint8_t> &g711_tx() const { return m_g711_tx; }
    // For a caller that has taken the first of them, as they are otherwise kept for ever.
    void drop_g711_tx(std::size_t count)
    {
        m_g711_tx.erase(m_g711_tx.begin(), m_g711_tx.begin() + std::ptrdiff_t(std::min(count, m_g711_tx.size())));
    }
    // The boot table the ASIC clocks into the same serial port before the
    // codec matters. It is not audio and must not be consumed by a frame sync,
    // so the ROM loader's DRR polls drain it ahead of the sample stream.
    void queue_codec_boot(const uint16_t *words, std::size_t count);
    void set_v8_calling(bool enabled);
    void set_v8_answering(bool enabled);
    void set_bio_low(bool enabled) { m_bio_low = enabled; }
    void set_line_dac_slot(uint16_t slot) { m_line_dac_slot = slot; }
    // Writes to that slot, kept apart by the TDM phase they were made in. The
    // ASIC bus carries about ten slots per codec sample; if the line channel
    // is one of them, its samples are in one of these and averaging them all
    // together is what turns a waveform into noise.
    const std::vector<uint16_t> &line_phase_samples(unsigned phase) const
        { return m_line_phase_tx[phase & 3]; }
    uint16_t line_dac_slot() const { return m_line_dac_slot; }
    uint16_t io(uint16_t port) const;
    uint16_t io_output(uint16_t port) const;
    uint16_t data_channel_status() const;
    void post_data_channels(uint16_t mask);
    void ack_data_channels(uint16_t mask);
    uint16_t program(uint16_t address) const;
    uint16_t data(uint16_t address) const;
    // Inspection only. data() returns the raw backing store, so for an address
    // below 0x60 it answers with a cell no memory-mapped register keeps up to
    // date - a harness reading PMST, CBCR or TDXR through it sees zero however
    // the firmware has set them. This reads the register itself, and unlike
    // cpuregs_r it has no side effects: DRR does not pop the codec queue and
    // TRCV does not clear its ready flag.
    uint16_t register_value(uint16_t offset) const;
    // The 8-deep hardware stack, newest first. The firmware manipulates it
    // directly (d876 is `pop ; samm @70`, a coroutine yield that discards a
    // return address), so a harness that reaches an entry by a different call
    // depth than the firmware does leaves it skewed, and a later RET underflows
    // into whatever the C5x's shift-register stack replicates at the bottom.
    uint16_t stack_entry(unsigned index) const;
    void set_data(uint16_t address, uint16_t value);
    void interrupt(unsigned irq);
    void nmi();
    void serial_frame_interrupt();
    void configure_line_frame_interrupt(unsigned irq, uint16_t vector);
    void configure_rom_codec(bool enabled);
    void configure_si3034_codec();
    void set_si3034_line(bool connected, bool off_hook, bool ringing);
    uint16_t codec_register(unsigned index) const { return m_codec.registers[index & 31]; }
    void set_codec_mclk(uint32_t hz);
    CodecState codec_state() const;
    std::array<uint64_t, 3> line_input_counts() const
    {
        return {m_codec_line_queued_total, m_codec_line_consumed_total, m_codec_line_rx.size()};
    }
    // Conversion rate in milli-hertz, so 7578.947 Hz survives the trip.
    uint64_t codec_sample_rate_millihz() const { return m_codec.sample_rate_millihz; }
    void schedule_line_frame_entry(uint16_t address) { m_line_frame_entry = address; m_ff.entry = true; }
    void schedule_call_overlay(uint16_t origin, const uint16_t *words,
        std::size_t count, uint16_t entry, const uint16_t *registers,
        uint16_t selector);
    // The V.8 state dispatcher's address is per firmware family, not a
    // constant: 2.1/2.2 runs it at c418, where 302/403 carry copies at their
    // own addresses and in overlays 6 and 7. Supplied by the caller, which
    // finds them by signature in the image it actually loaded.
    void set_v8_dispatch_pcs(const uint16_t *pcs, std::size_t count)
    {
        m_v8_dispatch_pcs.clear();
        std::fill(m_v8_dispatch_map.begin(), m_v8_dispatch_map.end(), uint8_t(0));
        for (std::size_t index = 0; index < count; ++index)
            { m_v8_dispatch_pcs.push_back(pcs[index]); m_v8_dispatch_map[pcs[index]] = 1; }
    }
    void set_call_tdm_active(bool active) { m_call_tdm_active = active; }
    bool call_tdm_active() const { return m_call_tdm_active; }
    void set_pc(uint16_t address) { m_pc = address; m_ff.idle = false; m_ff.idle2 = false; }
    void step();
    void run(uint64_t instruction_limit);
    void run_cycles(uint64_t cycle_limit, bool yield_on_pcm_frame = false);
    uint64_t instruction_count() const { return m_instructions; }
    uint64_t cycle_count() const { return m_cycles; }
    // Times TIM has reached zero since the core was made: each is a pulse on
    // TOUT, masked TINT or not. Never cleared, so a reset cannot hide one.
    uint64_t timer_expiries() const { return m_timer_expiries; }
    // A diagnostic record of the writes to one memory-mapped register:
    // the cycle, the writing instruction and the value, up to `capacity`.
    struct RegisterWrite { uint64_t cycle; uint16_t pc, value; };
    void trace_register(int reg, std::size_t capacity)
    {
        m_trace_register = reg; m_trace_capacity = capacity; m_register_trace.clear();
    }
    const std::vector<RegisterWrite> &register_trace() const { return m_register_trace; }
    std::array<uint64_t, 3> delay_move_state() const {
        return {m_delay_move_ignored, m_delay_move_last_pc, m_delay_move_last_address};
    }
    void set_data_trace(bool enabled) { m_trace_data_writes = enabled; }
    void set_data_trace_reads(bool enabled) { m_trace_selected_reads = enabled; }
    // Restrict the write trace to one cell. Unfiltered it records every
    // write and the 4096-event buffer covers a few milliseconds of a run,
    // which is no use for watching one cell across a whole dial.
    // A filtered trace records changes only by default: a cell polled with
    // the same value would otherwise fill the buffer. A stream of words (a
    // bitstream, say) needs every write, repeats included.
    void set_data_trace_changes_only(bool enabled) { m_trace_changes_only = enabled; }
    void set_data_trace_filter(uint16_t address, bool enabled)
    {
        m_trace_filter = address;
        m_trace_filter_last = address;
        m_trace_filtered = enabled;
    }
    // Watch a range of cells instead of one.
    void set_data_trace_range(uint16_t first, uint16_t last, bool enabled)
    {
        m_trace_filter = first;
        m_trace_filter_last = last;
        m_trace_filtered = enabled;
    }
    void clear_data_events() { m_data_events.clear(); }
    // How many write events the data trace keeps (oldest dropped first); 4096 by default.
    void set_data_event_limit(std::size_t limit) {
        m_data_event_limit = limit ? limit : 4096;
        while (m_data_events.size() > m_data_event_limit) m_data_events.pop_front();
    }
    State state() const;
    uint16_t program_counter() const { return m_pc; }
    std::size_t line_tx_count() const { return m_line_tx.size(); }
    SerialState serial_state() const;
    void set_board_lane_trace(std::shared_ptr<BoardLaneTrace> trace)
    {
        m_board_lane_trace = std::move(trace);
    }
    const std::deque<IoEvent> &io_events() const { return m_io_events; }
    uint64_t io_event_total() const { return m_io_event_total; }
    // The mailbox ports on their own. `m_io_events` cannot answer what the
    // DSP sent: it is unfiltered and capped, and the datapump's transmit
    // writes to 0x50 run to hundreds of thousands per call, so it holds
    // nothing but PCM by the time anyone reads it. Polling the port stats
    // instead samples an asynchronous stream and tears message boundaries -
    // it pairs one message's tag with another's word. Record the writes
    // where they happen.
    const std::deque<IoEvent> &mailbox_events() const { return m_mailbox_events; }
    const std::deque<DataEvent> &data_events() const { return m_data_events; }
    uint64_t data_write_count(uint16_t address) const { return m_data_write_counts[address]; }
    const PortStat &io_port_stat(uint16_t port) const { return m_io_port_stats[port]; }
    uint64_t data_busy_writes(unsigned bank) const { return bank < 6 ? m_data_busy_writes[bank] : 0; }
    // Each entry: pc << 48 | opcode << 32 | ACC before the instruction.
    const std::deque<uint64_t> &pc_trace() const { return m_pc_trace; }
    // Empty it, so a harness draining it between runs sees each entry once.
    void clear_pc_trace() { m_pc_trace.clear(); }
    // Read-only snapshots at an instruction boundary, for comparing a
    // signal-processing decision with the exact samples it consumed.
    void set_pc_capture(uint16_t pc, const std::vector<uint16_t> &addresses)
    {
        m_capture_pc = pc;
        m_capture_addresses = addresses;
        m_pc_captures.clear();
        update_front_aux();
    }
    const std::deque<std::vector<uint64_t>> &pc_captures() const { return m_pc_captures; }
    void clear_pc_captures() { m_pc_captures.clear(); }
    // The trace windows. Two are compiled in for the call overlay and the
    // low-page stub; a third is settable so a caller can watch a handler
    // elsewhere - 3.1.2's mailbox tag 0x13 enters ee20, which neither
    // built-in window covers.
    void set_pc_trace_range(uint16_t first, uint16_t last)
    {
        m_trace_first = first;
        m_trace_last = last;
        update_front_aux();
    }
    const std::vector<uint16_t> &line_tx_samples() const { return m_line_tx; }
    void clear_line_tx() { m_line_tx.clear(); m_line_tx_clock_events.clear(); }
    std::size_t take_monitor(int16_t *values, std::size_t capacity);
    const std::vector<std::array<uint64_t, 2>> &line_tx_clock_events() const { return m_line_tx_clock_events; }
    // The per-instruction probes in step(): the V.8 dispatch record, the
    // negotiation-loop capture, the first-execution record and the built-in
    // 0x0200..0x02FF trace window. They are off by default; a harness that
    // reads them turns them on. The window set by set_pc_trace_range() is
    // traced either way.
    // Coverage: the instruction count at which each program address first ran
    // (0 = never), kept per core. Off by default; one predictable branch per step.
    void set_coverage(bool enabled)
    {
        m_coverage = enabled;
        if (enabled && m_first_exec.empty()) m_first_exec.assign(65536, 0);
        update_front_aux();
    }
    uint64_t first_exec(uint16_t pc) const { return m_first_exec.empty() ? 0 : m_first_exec[pc]; }
    void set_step_probes(bool enabled) { m_step_probes = enabled; update_front_aux(); }
    bool step_probes() const { return m_step_probes; }

private:
    struct pmst_t { uint16_t iptr, avis, ovly, ram, mpmc, ndx, trm, braf; };
    struct st0_t { uint16_t dp, intm, ovm, ov, arp; };
    struct st1_t { uint16_t arb, cnf, tc, sxm, c, hm, xf, pm; };
    struct shadow_t {
        int32_t acc, accb;
        uint16_t arcr, indx;
        pmst_t pmst;
        int32_t preg;
        st0_t st0;
        st1_t st1;
        int32_t treg0, treg1, treg2;
    };

    // Plain function pointers: a pointer to member costs a second word, an
    // adjustment and a virtual-bit test on every dispatch.
    using opcode_func = void (*)(C5xCore *);
    template <void (C5xCore::*F)()>
    static void thunk(C5xCore *core) { (core->*F)(); }
    template <void (C5xCore::*F)()>
    static void threaded(C5xCore *core);
    // An opcode's handler on its own, and threaded for run_cycles.
    struct OpcodeEntry { opcode_func plain, threaded; };
    static const OpcodeEntry s_opcode_table[256];
    static const opcode_func s_opcode_table_be[256];
    static const opcode_func s_opcode_table_bf[256];

    std::array<uint16_t, 65536> m_program{};
    std::array<uint16_t, 65536> m_data{};
    std::array<uint16_t, 65536> m_io{};
    std::array<uint16_t, 3> m_mailbox_output{};
    // CPU-facing ASIC inputs and DSP-facing outputs are separate holding
    // registers even where they share a C51 port number.
    std::array<uint16_t, 16> m_asic_output{};
    std::array<uint64_t, 6> m_data_busy_writes{};
    std::array<uint16_t, 0x4000> m_rom{};
    const uint16_t m_rom_words, m_saram_program_first, m_saram_words;
    // 0x0c00 words. The rest is so that a mask keeps every index in it.
    std::array<uint16_t, 0x1000> m_saram{};
    bool m_separate_global_memory = false;
    bool m_rom_present = false;
    // PMST.MPMC is preserved by this firmware's reset code rather than
    // written, because on hardware it comes from a pin. Nothing in an image
    // records the pin, so it is supplied here. One is what the firmware's own
    // wait states argue for: it gives program 0x0000..0x7fff two of them, and
    // wait states only apply off-chip, so it does not expect a boot ROM under
    // the download.
    uint16_t m_mpmc_pin = 1;
    uint16_t m_host_io_base = 0;
    uint16_t host_port(uint16_t port) const {
        return m_host_io_base && port >= m_host_io_base + 0x50
            && port <= m_host_io_base + 0x7f ? uint16_t(port - m_host_io_base) : port;
    }
    uint16_t m_shared_first = C5X_SHARED_FIRST, m_shared_last = C5X_SHARED_LAST;
    mutable MemoryMap m_map{};
    IoRead m_io_read;
    IoWrite m_io_write, m_program_write;
    uint16_t m_program_write_first = 0;
    uint16_t m_io_rx_port = 0xffff;
    std::deque<uint16_t> m_io_rx;
    std::deque<IoEvent> m_io_events;
    uint64_t m_io_event_total = 0;
    std::deque<IoEvent> m_mailbox_events;
    // Long Quad traces retain 200k events. Dropping the oldest must not
    // move the entire capture on every DSP memory access.
    std::deque<DataEvent> m_data_events;
    std::size_t m_data_event_limit = 4096;
    std::array<uint64_t, 65536> m_data_write_counts{};
    std::array<PortStat, 65536> m_io_port_stats{};
    std::deque<uint64_t> m_pc_trace;
    std::shared_ptr<BoardLaneTrace> m_board_lane_trace;
    uint16_t m_capture_pc = 0;
    std::vector<uint16_t> m_capture_addresses;
    std::deque<std::vector<uint64_t>> m_pc_captures;
    uint16_t m_trace_first = 0xFFFF, m_trace_last = 0;
    bool m_step_probes = false;
    bool m_coverage = false;
    std::vector<uint64_t> m_first_exec;
    uint64_t m_delay_move_ignored = 0;
    uint16_t m_delay_move_last_pc = 0, m_delay_move_last_address = 0;
    bool m_trace_data_writes = false;
    bool m_trace_selected_reads = false;
    bool m_trace_changes_only = true;
    uint16_t m_trace_filter = 0;
    uint16_t m_trace_filter_last = 0;
    bool m_trace_filtered = false;

    uint16_t m_pc = 0, m_op = 0;
    int m_trace_register = -1;
    std::size_t m_trace_capacity = 0;
    std::vector<RegisterWrite> m_register_trace;
    int32_t m_acc = 0, m_accb = 0, m_preg = 0;
    // What XC samples: the accumulator in the low word, OV, C and TC (as
    // booleans) in bits 32..34. One register, so that taking and passing it
    // along every instruction costs no memory traffic.
    using ConditionState = uint64_t;
    ConditionState m_condition_start = 0, m_xc_condition = 0;
    bool m_delay_condition_pending = false;
    ConditionState condition_state() const
    {
        return uint64_t(uint32_t(m_acc))
            | uint64_t((m_st0.ov != 0) | (m_st1.c != 0) << 1 | (m_st1.tc != 0) << 2) << 32;
    }
    void execute_opcode();
    bool step_front_rare();
    void step_inline();
    bool step_is_rare() const;
    void step_begin();
    void step_repeat_edge();
    void step_retire();
    uint16_t m_previous_pc = 0;
    // Where a threaded run stops: see C5xCore::threaded.
    uint64_t m_run_target = 0;
    std::size_t m_run_pcm_size = 0;
    bool m_run_yield = false;
    uint8_t program_kind(uint16_t address) const;
    uint8_t data_kind(uint16_t address) const;
    uint8_t data_map_entry(uint16_t address) const;
    void rebuild_maps();
    void invalidate_maps() { m_maps_dirty = true; }
    // The mode bits the two tables depend on.
    unsigned map_modes() const
    {
        return m_st1.cnf | m_pmst.ovly << 1 | m_pmst.ram << 2 | m_pmst.mpmc << 3;
    }
    bool m_maps_dirty = true;
    uint64_t m_map_rebuilds = 0;
    // One pair of tables per combination of the inputs to the classification
    // that the run has met; firmware that flips CNF or OVLY in a tight loop
    // then costs a lookup instead of a rebuild.
    struct MapKey {
        unsigned modes; unsigned greg; uint16_t shared_first, shared_last;
        bool rom_present, separate;
        bool operator==(const MapKey &o) const
        {
            return modes == o.modes && greg == o.greg && shared_first == o.shared_first
                && shared_last == o.shared_last && rom_present == o.rom_present
                && separate == o.separate;
        }
    };
    struct MapSet {
        MapKey key;
        std::array<uint8_t, 65536> program, data;
    };
    std::vector<std::unique_ptr<MapSet>> m_map_sets;
    const uint8_t *m_pmap = nullptr, *m_dmap = nullptr;
    std::size_t m_map_victim = 0;
    void step_events();
    void sync_timer_view();
    uint64_t timer_distance() const;
    uint64_t m_tail_cycle = 0;
    bool event_due() const;
    void refresh_event_deadline();
    // Zero means unknown: step() recomputes it.
    uint64_t m_event_deadline = 0;
    // The diagnostics step() would otherwise test for every instruction.
    void update_front_aux()
    {
        m_ff.aux = m_step_probes || m_coverage || !m_capture_addresses.empty()
            || m_trace_first <= m_trace_last;
    }
    uint16_t m_treg0 = 0, m_treg1 = 0, m_treg2 = 0;
    uint16_t m_ar[8]{};
    // RPTC. The C5x holds 0 here whenever no RPT is in force: an instruction
    // in the repeatable block-transfer family executes RPTC+1 times, so 0
    // means once. This was -1, which made every TBLR, TBLW, BLDD, BLPD and
    // MACD a silent no-op until some RPT had run and left it at 0 - the
    // loops all read `while (m_rptc > -1)` and simply did not execute.
    int32_t m_rptc = 0;
    uint16_t m_last_dp_pc = 0, m_last_dp_value = 0, m_last_dp_source = 0;
    uint16_t m_stray_cala_pc = 0, m_stray_cala_target = 0, m_stray_cala_dp = 0;
    bool m_stray_cala_seen = false;
    void note_stray_cala(uint16_t target)
    {
        if (m_stray_cala_seen || target >= 0x8000) return;
        m_stray_cala_seen = true;
        m_stray_cala_pc = uint16_t(m_pc - 1);
        m_stray_cala_target = target;
        m_stray_cala_dp = uint16_t(m_st0.dp >> 7);
    }
    void note_dp(unsigned source)
    {
        m_last_dp_pc = uint16_t(m_pc - 1);
        m_last_dp_value = uint16_t(m_st0.dp >> 7);
        m_last_dp_source = uint16_t(source);
    }
    bool m_repeat_active = false;
    uint16_t m_bmar = 0;
    int32_t m_brcr = 0;
    uint16_t m_paer = 0, m_pasr = 0, m_indx = 0, m_dbmr = 0, m_arcr = 0;
    // Global memory allocation register. Values 0x80..0xff make the data
    // range GREG<<8..0xffff global and assert BR alongside DS. Keep global
    // storage separate only when the board explicitly decodes BR that way.
    uint8_t m_greg = 0;
    std::array<uint16_t, 65536> m_global_data{};
    st0_t m_st0{};
    st1_t m_st1{};
    // Translate program-space SARAM to its physical RAM offset.
    // C51: 2000..23ff; C53: 4000..4bff. Both data windows start at 0800.
    uint16_t saram_data_address(uint16_t program_address) const
    {
        return uint16_t(program_address - m_saram_program_first);
    }

    pmst_t m_pmst{};
    uint16_t m_ifr = 0, m_imr = 0;
    // External NMI is sampled at an instruction boundary.  It cannot be
    // serviced in the middle of a delayed branch or a repeated instruction,
    // and unlike a maskable interrupt it does not use the context shadow.
    std::array<uint16_t, 16> m_interrupt_vectors{};
    int m_line_frame_irq = -1;
    uint64_t m_line_frame_interrupts = 0;
    uint64_t m_serial_frame_suppressed = 0;
    uint64_t m_line_frame_next_cycle = 0;
    bool m_rom_codec = false;
    bool m_si3034_codec = false;
    bool m_si_line_connected = false, m_si_off_hook = false, m_si_ringing = false;
    bool m_host_mailbox = false;
    uint64_t m_xf_falling_edges = 0;
    uint64_t m_reset_generation = 0;
    bool m_digital_pcm = false;
    uint16_t m_g711_idle = 0x00ff;
    unsigned m_line_frame_period = TDM_FRAME_PERIOD_CYCLES;
    uint16_t m_line_frame_phase = 0;
    uint32_t m_line_sample_phase = 0;
    bool m_line_sample_due = false;
    int64_t m_line_dac_sum = 0;
    unsigned m_line_dac_count = 0;
    bool m_call_tdm_active = false;
    std::vector<uint16_t> m_v8_dispatch_pcs{0xc418};
    // The same set as a bitmap: tested on every retired instruction.
    std::vector<uint8_t> m_v8_dispatch_map = [] {
        std::vector<uint8_t> map(65536, 0); map[0xc418] = 1; return map; }();
    std::vector<uint8_t> m_pc_seen = std::vector<uint8_t>(65536, 0);
    uint16_t m_v8_dispatch_pc = 0;
    uint16_t m_v8_dispatch_dp = 0;
    uint16_t m_line_dac_slot = 0xfffd;
    std::vector<uint16_t> m_line_phase_tx[4];
    int m_line_frame_entry = -1;
    // Bytes that step() tests as one word: see front_is_rare().
    struct FrontFlags {
        bool nmi_pending = false, idle = false, idle2 = false, aux = false, entry = false;
    } m_ff;
    static_assert(sizeof(FrontFlags) == 5, "FrontFlags are byte flags");
    uint16_t m_pending_overlay_origin = 0;
    std::vector<uint16_t> m_pending_overlay;
    std::array<uint16_t, 7> m_pending_call_registers{};
    uint16_t m_pending_call_selector = 0;
    uint16_t m_pdwsr = 0xffff, m_iowsr = 0xffff, m_cwsr = 0x000e;
    uint16_t m_pcstack[8]{};
    int m_pcstack_ptr = 0;
    uint16_t m_rpt_start = 0, m_rpt_end = 0;
    uint16_t m_cbcr = 0, m_cbsr1 = 0, m_cber1 = 0, m_cbsr2 = 0, m_cber2 = 0;
    // TSS is the timer's stop bit, not a mode flag: with it set the counter
    // does not run at all, and TINT cannot be raised. Out of reset it is
    // clear, which is why the residents' `splk @26, #0020` (TRB alone) leaves
    // the timer counting.
    struct {
        int tddr = 0, psc = 0; uint16_t tim = 0, prd = 0; bool tss = false;
        // TIM is clocked by CLKOUT, so it advances by an instruction's cycle
        // count, not by one per instruction. This is the cycle the timer has
        // been serviced up to.
        uint64_t serviced_cycle = 0;
    } m_timer;
    struct {
        uint16_t drr = 0, dxr = 0, spc = 0;
        uint64_t drr_reads = 0, dxr_writes = 0, spc_writes = 0, rx_consumed = 0;
        uint16_t last_drr_pc = 0, last_dxr_pc = 0, last_spc_pc = 0;
    } m_serial;
    // Datasheet section 2.20 power-up values: A and B both 18, gain register
    // 0x05 (0 dB in and out, monitor squelched), analog configuration 0x01
    // (IN+/IN-, high-pass in the path), frame-sync number 1.
    struct Ac01 {
        uint16_t registers[32] = {0, 18, 18, 0, 0x05, 0x01, 0x00, 0x00, 0x01};
        // Nominal MCLK derived by the ASIC from the board oscillator. Runtime
        // rate rows can scale the clock presented to the codec.
        uint32_t nominal_mclk_hz = 2'880'000;
        uint32_t mclk_hz = 2'880'000;
        uint64_t sample_rate_millihz = 0;
        uint64_t secondary_frames = 0, register_writes = 0, register_reads = 0;
        uint64_t phase_shifts = 0, primary_frames = 0;
        uint64_t frames_clocked = 0;
        uint64_t rx_empty_frames = 0;
        uint64_t secondary_cycle = 0;
        uint64_t receive_cycle = 0;
        uint16_t receive_word = 0;
        bool receive_due = false;
        uint16_t last_control_word = 0, readback = 0;
        uint16_t dac_sample = 0;
        bool rate_programmed = false, secondary_pending = false;
        bool secondary_now = false, readback_armed = false;
        bool secondary_due = false, rx_ready = false;
        bool dac_pending = false;
        // DXR is empty out of reset, so the first write need not wait.
        bool tx_ready = true;
    } m_codec;
    void codec_frame(bool secondary);
    void si3034_serial_frame(bool secondary);
    void codec_transmit(uint16_t word);
    void codec_apply_register(uint16_t word);
    void codec_apply_asic_timing(uint16_t word);
    void codec_recompute_rate();
    std::deque<uint16_t> m_codec_rx;
    // Socket samples retain their 8 kHz time grid until the ADC conversion
    // edge. Pre-converting a whole frame at the old codec rate changes its
    // duration when firmware retunes the ADC while that frame is queued.
    bool m_codec_line_input = false;
    std::deque<uint16_t> m_codec_line_rx;
    uint64_t m_codec_line_queued_total = 0, m_codec_line_consumed_total = 0;
    std::array<double, 128> m_codec_line_history{};
    const std::vector<std::array<double, 128>> *m_codec_line_kernel = nullptr;
    double m_codec_line_position = 0, m_codec_line_cutoff = 0;
    double m_codec_line_rate = 8000;
    unsigned m_codec_line_cushion = 32;
    bool m_codec_line_prepared_only = false;
    bool codec_line_sample(int32_t &sample);
    // Trans-hybrid return. The codec's analog output reaches its own analog
    // input through the hybrid, attenuated by how well the hybrid is
    // terminated: near unity when the DAA is on hook and the line side is
    // isolated, low once it is off hook into a terminated line. That path is
    // what AT&T1 runs on - the firmware sends no loopback command and leaves
    // the AC01's own register 5 at its boot value, so the loop cannot be
    // keyed off anything software-visible. 256 is unity.
    std::deque<int16_t> m_hybrid_line;
    uint32_t m_hybrid_return = 0;
    uint64_t m_hybrid_frames = 0;
    uint16_t m_hybrid_peak = 0;
    uint32_t m_hybrid_delay = 0;
    std::deque<uint8_t> m_g711_rx;
    // Serial frames that found no network octet queued: each is an idle
    // codeword spliced in, and every later octet arrives one frame late.
    uint64_t m_g711_rx_underruns = 0;
    std::vector<uint8_t> m_g711_tx;
    std::deque<uint16_t> m_codec_boot;
    std::deque<int16_t> m_v8_rx_window;
    std::deque<uint16_t> m_line_rx;
    uint16_t m_v8_rx_state = 0, m_v8_rx_peak = 0, m_codec_rx_peak = 0;
    bool m_bio_low = false;
    bool m_tdm_rx_ready = false;
    bool m_v8_callback_ready = false;
    bool m_negotiation_loop_active = false;
    uint64_t m_negotiation_loop_entries = 0;
    uint16_t m_negotiation_loop_pc = 0, m_negotiation_source = 0, m_negotiation_pair = 0;
    uint16_t m_negotiation_source_value = 0, m_negotiation_pair_value = 0;
    int32_t m_negotiation_acc = 0;
    uint64_t m_v8_dispatches = 0;
    uint16_t m_v8_record = 0, m_v8_handler = 0;
    uint16_t m_v8_countdown = 0, m_v8_flags = 0;
    uint16_t m_negotiation_d76 = 0, m_negotiation_d77 = 0;
    uint16_t m_negotiation_d78 = 0, m_negotiation_d79 = 0;
    uint16_t m_negotiation_d26 = 0, m_negotiation_indx = 0;
    uint16_t m_negotiation_arp = 0, m_negotiation_pm = 0;
    std::vector<uint16_t> m_line_tx;
    // What is at the codec's analog input, for a listener. Kept only once
    // something has asked for it.
    std::deque<int16_t> m_monitor;
    bool m_monitor_on = false;
    // [first DAC sample index, clock period in DSP cycles]. Host draining
    // may straddle a firmware retune; samples retain their original spacing.
    std::vector<std::array<uint64_t, 2>> m_line_tx_clock_events;
    uint64_t m_line_rx_consumed = 0;
    uint64_t m_line_tx_nonzero = 0;
    uint64_t m_line_dac_writes = 0, m_line_dac_frames = 0;
    uint16_t m_line_tx_last_pc = 0;
    // Which side of the call this is. The role gates the receive-side V.8
    // indicator qualification below; nothing here generates a tone.
    enum class V8Mode { Off, Calling, Answering };
    V8Mode m_v8_mode = V8Mode::Off;
    struct {
        uint16_t trcv = 0, tdxr = 0, tspc = 0, tcsr = 0, trta = 0, trad = 0;
        uint64_t trcv_reads = 0, tdxr_writes = 0, tspc_writes = 0, rx_consumed = 0;
        uint16_t last_trcv_pc = 0, last_tdxr_pc = 0, last_tspc_pc = 0;
    } m_tdm;
    shadow_t m_shadow{};
    uint64_t m_instructions = 0, m_cycles = 0;
    uint64_t m_timer_expiries = 0;

    void consume_cycles(unsigned cycles);
    uint64_t advance_timer(uint64_t elapsed);
    Region program_region(uint16_t address) const;
    Region data_region(uint16_t address) const;
    unsigned mac_cycles(uint16_t pma, uint16_t dma, unsigned count,
                        bool data_move) const;
    unsigned bmar_mac_cycles(uint16_t pma, uint16_t dma, unsigned count,
                             bool data_move) const;
    uint16_t fetch(uint16_t address);
    uint16_t ROPCODE();
    void CHANGE_PC(uint16_t new_pc);
    uint16_t PM_READ16(uint16_t address);
    void PM_WRITE16(uint16_t address, uint16_t value);
    uint16_t DM_READ16(uint16_t address);
    void DM_WRITE16(uint16_t address, uint16_t value);
    uint16_t dm_read_slow(uint16_t address);
    uint16_t fetch_slow(uint16_t address);
    void dm_write_slow(uint16_t address, uint16_t value);
    uint16_t cpuregs_r(uint16_t offset);
    void cpuregs_w(uint16_t offset, uint16_t data);
    uint16_t IO_READ16(uint16_t port);
    void IO_WRITE16(uint16_t port, uint16_t value);
    void PUSH_STACK(uint16_t pc);
    uint16_t POP_STACK();
    int32_t SUB(uint32_t a, uint32_t b, bool shift16);
    int32_t ADD(uint32_t a, uint32_t b, bool shift16);
    void UPDATE_AR(int ar, int step);
    uint16_t indirect_address_rare(uint16_t ea, int arp, int nar);
    void UPDATE_ARP(int nar);
    uint16_t GET_ADDRESS();
    uint16_t &data_cell(uint8_t kind, uint16_t address);
    bool GET_ZLVC_CONDITION(int zlvc, int zlvc_mask);
    bool GET_TP_CONDITION(int tp);
    int32_t PREG_PSCALER(int32_t preg);
    bool check_nmi();
    bool check_interrupts();
    void save_interrupt_context();
    void restore_interrupt_context();
    void delay_slot(uint16_t startpc);
    uint16_t delayed_call_return_pc() const;
    // SPRU056D 4.9: a delayed branch and its delay slots complete as a
    // unit; no interrupt is serviced between them.
    bool m_in_delay_slot = false;

    void op_invalid(); void op_abs(); void op_adcb(); void op_add_mem();
    void op_add_simm(); void op_add_limm(); void op_add_s16_mem(); void op_addb();
    void op_addc(); void op_adds(); void op_addt(); void op_and_mem();
    void op_and_limm(); void op_and_s16_limm(); void op_andb(); void op_bsar();
    void op_cmpl(); void op_crgt(); void op_crlt(); void op_exar();
    void op_lacb(); void op_lacc_mem(); void op_lacc_limm(); void op_lacc_s16_mem();
    void op_lacl_simm(); void op_lacl_mem(); void op_lact(); void op_lamm();
    void op_neg(); void op_norm(); void op_or_mem(); void op_or_limm();
    void op_or_s16_limm(); void op_orb(); void op_rol(); void op_rolb();
    void op_ror(); void op_rorb(); void op_sacb(); void op_sach();
    void op_sacl(); void op_samm(); void op_sath(); void op_satl();
    void op_sbb(); void op_sbbb(); void op_sfl(); void op_sflb();
    void op_sfr(); void op_sfrb(); void op_sub_mem(); void op_sub_s16_mem();
    void op_sub_simm(); void op_sub_limm(); void op_subb(); void op_subc();
    void op_subs(); void op_subt(); void op_xor_mem(); void op_xor_limm();
    void op_xor_s16_limm(); void op_xorb(); void op_zalr(); void op_zap();
    void op_adrk(); void op_cmpr(); void op_lar_mem(); void op_lar_simm();
    void op_lar_limm(); void op_ldp_mem(); void op_ldp_imm(); void op_mar();
    void op_sar(); void op_sbrk(); void op_b(); void op_bacc();
    void op_baccd(); void op_banz(); void op_banzd(); void op_bcnd();
    void op_bcndd(); void op_bd(); void op_cala(); void op_calad();
    void op_call(); void op_calld(); void op_cc(); void op_ccd();
    void op_intr(); void op_nmi(); void op_retc(); void op_retcd();
    void op_rete(); void op_reti(); void op_trap(); void op_xc();
    void op_bldd_slimm(); void op_bldd_dlimm(); void op_bldd_sbmar(); void op_bldd_dbmar();
    void op_bldp(); void op_blpd_bmar(); void op_blpd_imm(); void op_dmov();
    void op_in(); void op_lmmr(); void op_out(); void op_smmr();
    void op_tblr(); void op_tblw(); void op_apl_dbmr(); void op_apl_imm();
    void op_cpl_dbmr(); void op_cpl_imm(); void op_opl_dbmr(); void op_opl_imm();
    void op_splk(); void op_xpl_dbmr(); void op_xpl_imm(); void op_apac();
    void op_lph(); void op_lt(); void op_lta(); void op_ltd();
    void op_ltp(); void op_lts(); void op_mac(); void op_macd();
    void op_madd(); void op_mads(); void op_mpy_mem(); void op_mpy_simm();
    void op_mpy_limm(); void op_mpya(); void op_mpys(); void op_mpyu();
    void op_pac(); void op_spac(); void op_sph(); void op_spl();
    void op_spm(); void op_sqra(); void op_sqrs(); void op_zpr();
    void op_bit(); void op_bitt(); void op_clrc_ov(); void op_clrc_ext();
    void op_clrc_hold(); void op_clrc_tc(); void op_clrc_carry(); void op_clrc_cnf();
    void op_clrc_intm(); void op_clrc_xf(); void op_idle(); void op_idle2();
    void op_lst_st0(); void op_lst_st1(); void op_pop(); void op_popd();
    void op_pshd(); void op_push(); void op_rpt_mem(); void op_rpt_limm();
    void op_rpt_simm(); void op_rptb(); void op_rptz(); void op_setc_ov();
    void op_setc_ext(); void op_setc_hold(); void op_setc_tc(); void op_setc_carry();
    void op_setc_xf(); void op_setc_cnf(); void op_setc_intm(); void op_sst_st0();
    void op_sst_st1(); void op_group_be(); void op_group_bf();
};

// A data cell other than a CPU register, in the storage bits 3-4 of its data
// map entry name: the cell in m_data, SARAM, the separate global bank, or the
// external RAM that answers both spaces.
inline __attribute__((always_inline)) uint16_t &C5xCore::data_cell(uint8_t kind, uint16_t address)
{
    switch ((kind >> 3) & 3) {
    case 0: return m_data[address];
    case 1: return m_saram[(address - C5X_SARAM_DATA_FIRST) & 0x0fff];
    case 2: return m_global_data[address];
    default: return m_program[address];
    }
}

// With nothing watching, a data access is a counter and a cell; the CPU
// registers and anything traced take the full path.
inline __attribute__((always_inline)) uint16_t C5xCore::DM_READ16(uint16_t address)
{
    if (__builtin_expect(!m_maps_dirty && !m_trace_data_writes, 1)) {
        const uint8_t kind = m_dmap[address];
        if (kind & 0x40) {
            ++(&m_map.data_registers)[kind & 7];
            return m_data[address];
        }
        if (kind == 0) {
            ++m_map.data_registers;
            return cpuregs_r(address);
        }
        ++(&m_map.data_registers)[kind & 7];
        return data_cell(kind, address);
    }
    return dm_read_slow(address);
}

inline __attribute__((always_inline)) void C5xCore::DM_WRITE16(uint16_t address, uint16_t value)
{
    if (__builtin_expect(!m_maps_dirty && !m_trace_data_writes
            && !(m_call_tdm_active && address == m_line_dac_slot), 1)) {
        const uint8_t kind = m_dmap[address];
        if (kind & 0x40) {
            ++m_data_write_counts[address];
            m_data[address] = value;
            return;
        }
        if (kind != 0) {
            ++m_data_write_counts[address];
            data_cell(kind, address) = value;
            return;
        }
    }
    if (address < 0x60 && !m_trace_data_writes) {
        ++m_data_write_counts[address];
        cpuregs_w(address, value);
        return;
    }
    dm_write_slow(address, value);
}

// Everything but the ROM-less hole, which is counted twice, is a counter and
// a cell.
inline __attribute__((always_inline)) uint16_t C5xCore::fetch(uint16_t address)
{
    if (__builtin_expect(!m_maps_dirty, 1)) {
        switch (m_pmap[address]) {
        case 3: ++m_map.program_external; return m_program[address];
        case 0: ++m_map.program_rom; return m_rom[address];
        case 2: ++m_map.program_saram; return m_saram[saram_data_address(address)];
        case 1: ++m_map.program_daram; return m_data[C5X_B0_FIRST + (address - C5X_B0_PROGRAM_FIRST)];
        default: break;
        }
    }
    return fetch_slow(address);
}

} // namespace courier
