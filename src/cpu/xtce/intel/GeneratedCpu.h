// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Andrew Jenner
// Copyright (C) 2026 Daniel Balsom
#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include "../IntelFlagsWriteback.h"
#include "PrefetchQueue.h"
#include "cpu_types.h"
#include "execution_control.h"

#if defined(_MSC_VER)
#define MARTY_CPU_FORCE_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define MARTY_CPU_FORCE_INLINE inline __attribute__((always_inline))
#else
#define MARTY_CPU_FORCE_INLINE inline
#endif

namespace marty::intel
{

using PrefetchQueue = ::cpu::PrefetchQueue<6>;

using ::QueueReadState;

// Concrete clocked EU, ALU, instruction loader, and model-selected BIU.
class GeneratedCpu final : public ::cpu::ExecutionControl
{
    friend struct AluTestAccess;

public:
    enum class Model
    {
        Intel8086,
        Intel8088
    };
    static const Model defaultModel;

    // Datapath operations selected by generated ALU setup.
    enum class AluOp : uint8_t
    {
        ADD = 0x00,
        OR = 0x01,
        ADC = 0x02,
        SBB = 0x03,
        AND = 0x04,
        SUBT = 0x05,
        XOR = 0x06,
        CMP = 0x07,
        ROL = 0x08,
        ROR = 0x09,
        LRCY = 0x0a,
        RRCY = 0x0b,
        SHL = 0x0c,
        SHR = 0x0d,
        SETMO = 0x0e,
        SAR = 0x0f,
        PASS = 0x10,
        XI = 0x11,
        DAA = 0x14,
        DAS = 0x15,
        AAA = 0x16,
        AAS = 0x17,
        INC = 0x18,
        DEC = 0x19,
        COM1 = 0x1a,
        NEG = 0x1b,
        INC2 = 0x1c,
        DEC2 = 0x1d,
    };

    // Offsets from tmpa's slot in registers_.
    enum class AluInput : uint8_t
    {
        TmpA = 0,
        TmpB = 1,
        TmpC = 2
    };
    enum class Segment : uint8_t
    {
        ES = 0,
        CS = 1,
        SS = 2,
        DS = 3
    };

    enum GroupDecodeFlags : uint32_t
    {
        groupMemory = 0x01,
        groupInitialEARead = 0x02,
        groupMicrocodePointerFromOpcode = 0x04,
        groupNonPrefix = 0x08,
        groupEffectiveAddress = 0x10,
        groupAddSubBooleanRotate = 0x20,
        groupMNotAccumulator = 0x80,
        groupNonSegregEA = 0x100,
        groupNoDirectionBit = 0x200,
        groupMicrocoded = 0x400,
        groupF1ZZFromPrefix = 0x2000,
        groupIncDec = 0x4000,

        // Direct column outputs
        groupLoadRegisterImmediate = 0x10000,
        groupWidthInOpcodeBit3 = 0x20000,
        groupREP = 0x100000,
        groupSegmentOverride = 0x200000,
        groupLOCK = 0x400000,
        groupCLI = 0x800000, // Group Decode ROM column 34.
        groupLoadSegmentRegister = 0x1000000, // Group Decode ROM columns 36 and 37.
    };

    enum MicrocodeState
    {
        stateRunning,
        stateWaitingForQueueData,
        stateSingleCycleWait
    };

    uint16_t registers_[32]{};
    uint32_t group_ = 0;
    uint8_t opcode_ = 0, mod_rm_ = 0;
    AluOp alu_ = AluOp::ADD;
    AluInput alu_input_ = AluInput::TmpA;
    bool carry_latch_ = false, nx_ = false;
    bool f1_ = false, repne_ = false, super_zero_ = false;
    bool test_pin_ = true, interrupt_pending_ = false;
    int counter_ = 0;
    bool rni_ = false, in_instruction_ = false;
    bool word_size_ = true, m_is_m_ = true, use_memory_ = false, skip_rni_ = false;

    // Selected by the instruction loader, or supplied by a low-level host.
    Segment segment_ = Segment::DS;
    std::optional<Segment> segment_override_;
    uint16_t microcode_pointer_ = 0;
    uint16_t microcode_return_ = 0;
    MicrocodeState state_ = stateRunning;
    std::size_t queue_bytes_ = 0;

    explicit GeneratedCpu(const Model model = defaultModel) :
        model_(model), microcode_methods_(imageFor(model).methods), intr_entry_(imageFor(model).intrEntry) {
        sr(1) = 0xffff;
        registers_[21] = 0xffff;
        flags() = 0xf002;
        group_ = groupNonPrefix;
    }

    void reset() {
        const auto controls = static_cast<const ::cpu::ExecutionControl&>(*this);
        *this = GeneratedCpu(model_);
        static_cast<::cpu::ExecutionControl&>(*this) = controls;
        resetExecutionControl();
    }

    // rw(): read-register-word
    // Return a reference to the register for the given register index, relative
    // to the base of the general-purpose registers.
    uint16_t& rw(const int r) { return registers_[24 + r]; }

    // rw(): read-register-word
    // Return a reference to the register for the given register index, relative
    // to the base of the general-purpose registers, using the current opcode's
    // low 3 bits.
    uint16_t& rw() { return rw(opcode_ & 7); }

    // Return a reference to the accumulator register.
    uint16_t& ax() { return rw(0); }

    // rb(): read-register-byte
    // Return a reference to the byte for the given register index, relative
    // to the base of the general-purpose registers. Handles endianness.
    uint8_t& rb(const int r) {
        // Compute the byte reference on demand so copied CPUs never retain
        // pointers into another instance's register array. Also handles BE hosts.
        constexpr uint16_t endian = 1;
        const bool little = *reinterpret_cast<const uint8_t*>(&endian) != 0;

        return reinterpret_cast<uint8_t*>(&rw(r & 3))[(r >> 2) ^ !little];
    }

    // Return a reference to the low byte of the accumulator register.
    uint8_t& al() { return rb(0); }

    // Return a reference to the stack register (SR).
    uint16_t& sr(const int r) { return registers_[r & 3]; }

    // Return a reference to the program counter (PC) register.
    uint16_t& pc() { return registers_[4]; }

    // Return a reference to the indirect register (IND).
    uint16_t& ind() { return registers_[5]; }

    // Return a reference to the operand register (OPR).
    uint16_t& opr() { return registers_[6]; }

    // Return a reference to the temporary register A (TMPA).
    uint16_t& tmpa() { return registers_[12]; }

    // Return a reference to the temporary register B (TMPB).
    uint16_t& tmpb() { return registers_[13]; }

    // Return a reference to the temporary register C (TMPC).
    uint16_t& tmpc() { return registers_[14]; }

    // Return a reference to the flags register (FLAGS).
    uint16_t& flags() { return registers_[15]; }

    // Model delayed commit to FLAGS from microcode F
    void finishEuWriteback() { flags_writeback_.clockEU(flags()); }

    void setFlags(const uint16_t value) {
        flags_writeback_.eu.reset();
        flags() = value;
    }

    // CY/NCY observe the internal ALU carry, independently of FLAGS.CF and
    // the carry write-enable latch.
    bool getAluCF() const { return carry_; }

    // Return the register index for the ModR/M 'reg' field.
    int modRMReg() const { return (mod_rm_ >> 3) & 7; }

    // Return the register index for the ModR/M 'r/m' field.
    int modRMReg2() const { return mod_rm_ & 7; }

    // A byte read actually reads both bytes, with the selected byte in the low half.
    // This can be exposed in certain undefined instructions, such as FE E4
    uint16_t readByteRegisterOperand(const int n) {
        const uint16_t word = rw(n & 3);
        return (n & 4) ? static_cast<uint16_t>((word >> 8) | (word << 8)) : word;
    }

    // Read the ModR/M operand selected by the r/m field when rm is true, or the reg field otherwise.
    uint16_t getMemOrReg(const bool rm) {
        if (rm) {
            if (use_memory_) {
                return opr();
            }

            if (!word_size_) {
                return readByteRegisterOperand(modRMReg2());
            }

            return rw(modRMReg2());
        }

        if ((group_ & groupNonSegregEA) == 0) {
            return sr(modRMReg());
        }

        if (!word_size_) {
            return readByteRegisterOperand(modRMReg());
        }

        return rw(modRMReg());
    }

    // Write the ModR/M operand selected by the r/m field when rm is true, or the reg field otherwise.
    void setMemOrReg(const bool rm, const uint16_t value) {
        if (rm) {
            if (use_memory_) {
                opr() = value;
            }
            else if (!word_size_) {
                rb(modRMReg2()) = static_cast<uint8_t>(value);
            }
            else {
                rw(modRMReg2()) = value;
            }
        }
        else {
            if ((group_ & groupNonSegregEA) == 0) {
                sr(modRMReg()) = value;
            }
            else if (!word_size_) {
                rb(modRMReg()) = static_cast<uint8_t>(value);
            }
            else {
                rw(modRMReg()) = value;
            }
        }
    }

    // Read the 'M' microcode operand, which may be a register or memory based on the ModR/M byte.
    uint16_t mc_read_m() {
        if ((group_ & groupMNotAccumulator) == 0) {
            // The 8086 drives both data lanes on byte writes, including AH.
            return (word_size_ || is8086()) ? ax() : al();
        }

        if ((group_ & groupEffectiveAddress) == 0) {
            return rw();
        }

        return getMemOrReg(m_is_m_);
    }

    // Read the 'R' microcode operand, which may be a register or memory based on the ModR/M byte.
    uint16_t mc_read_r() {
        if ((group_ & groupEffectiveAddress) == 0) {
            return sr((opcode_ >> 3) & 7);
        }

        return getMemOrReg(!m_is_m_);
    }

    // Write to the 'M' microcode operand, which may be a register or memory based on the ModR/M byte.
    void mc_write_m(const uint32_t value) {
        if (alu_ == AluOp::CMP) {
            // CMP computes flags without writing back to M.
            return;
        }

        if ((group_ & groupMNotAccumulator) == 0) {
            if (word_size_) {
                ax() = value;
            }
            else {
                al() = static_cast<uint8_t>(value);
            }

            return;
        }

        if ((group_ & groupEffectiveAddress) == 0) {
            if (((group_ & groupLoadRegisterImmediate) != 0 && (opcode_ & 8) == 0) ||
                ((group_ & groupWidthInOpcodeBit3) != 0 && (opcode_ & 8) != 0)) {
                rb(opcode_ & 7) = static_cast<uint8_t>(value);
            }
            else {
                rw() = value;
            }
        }
        else {
            setMemOrReg(m_is_m_, value);
            skip_rni_ = m_is_m_ && use_memory_;
        }
    }

    // Write to the 'R' microcode operand, which may be a register or memory based on the ModR/M byte.
    void mc_write_r(const uint32_t value) {
        if ((group_ & groupEffectiveAddress) == 0) {
            sr((opcode_ >> 3) & 7) = value;
        }
        else {
            setMemOrReg(!m_is_m_, value);
        }
    }

    // Accept architectural instruction state from the loader or low-level host.
    void configure_instruction(const uint8_t opcode, const uint8_t modrm, const uint32_t group, const bool word_size) {
        opcode_ = opcode;
        mod_rm_ = modrm;
        group_ = group;
        word_size_ = word_size;
        m_is_m_ = (group & groupNoDirectionBit) != 0 || (opcode & 2) == 0;
        use_memory_ = (group & groupEffectiveAddress) != 0 && (modrm & 0xc0) != 0xc0;
        skip_rni_ = false;
        alu_ = AluOp::ADD;
        alu_input_ = AluInput::TmpA;
        carry_latch_ = false;
        nx_ = false;
        // SC sets up the next EU word while the retiring word can still be
        // driving F. Seed that word's ALU inputs with F at its execution edge.
        readFlags(flags_writeback_.eu.value_or(flags()));
    }

    // Dense switch IDs defined in the generated tables for the selected CPU ROM.
    using MicrocodeId = uint16_t;
    static constexpr MicrocodeId invalidMethod = 0xffff;

    struct DispatchEntry
    {
        MicrocodeId method;
        uint16_t next;
        bool mapped;
    };

    struct InstructionEntry
    {
        uint32_t group;
        bool word, extensionDelay;
        uint16_t entry[8];
    };

    // Generator-resolved EA routine address and its default segment.
    struct EffectiveAddressEntry
    {
        uint16_t startAddress;
        Segment segment;
    };

    // Generator-resolved ROM column for each 11-bit PLA input; 0xff is unmapped.
    static const uint8_t mc_columns[2048];
    static const InstructionEntry mc_instruction_table[256];
    static const uint32_t interruptGroup;
    static const EffectiveAddressEntry mc_ea_table[256];
    static const MicrocodeId mc_8086_dispatch_ids[512];
    static const MicrocodeId mc_8088_dispatch_ids[512];
    static const char* const mc_8086_disassembly[512];
    static const char* const mc_8088_disassembly[512];

    // Resolve a logical microcode pointer to a preformatted physical ROM word.
    // This is only called by tracing; normal execution keeps using dispatch IDs.
    static const char* microcodeDisassembly(const uint16_t address, Model model) {
        if (address >= 8192 || static_cast<unsigned>(model) >= 2) {
            return nullptr;
        }
        const uint8_t column = mc_columns[address >> 2];
        if (column == 0xff) {
            return nullptr;
        }
        const auto* descriptions = model == Model::Intel8086 ? mc_8086_disassembly : mc_8088_disassembly;
        return descriptions[column * 4 + (address & 3)];
    }

    struct Image
    {
        const MicrocodeId* methods;
        uint16_t intrEntry;
    };

    static const Image mc_images[2];

    static const Image& imageFor(Model model) {
        const auto index = static_cast<unsigned>(model);
        assert(index < 2 && mc_images[index].methods && "CPU model absent from generated image");

        return mc_images[index];
    }

    Model model_;
    const MicrocodeId* microcode_methods_;
    uint16_t intr_entry_;

    bool is8086() const { return model_ == Model::Intel8086; }

    // Cached column selection and word offset; no runtime PLA or word decoding.
    static DispatchEntry resolveDispatch(const uint16_t address, const MicrocodeId* methods) {
        if (address >= 8192) {
            return {invalidMethod, 0, false};
        }

        const uint8_t column = mc_columns[address >> 2];
        const uint16_t next = (address & 0x1ff0) | ((address + 1) & 15);

        if (column == 0xff) {
            return {invalidMethod, next, false};
        }

        return {methods[column * 4 + (address & 3)], next, true};
    }


    // Declarations cover all ROM slots; only occupied slots are defined by
    // the generator. Synthetic ROM tests can populate any of these slots.

    static constexpr uint32_t physical(const uint16_t segmentValue, const uint16_t offset) {
        return ((static_cast<uint32_t>(segmentValue) << 4) + offset) & 0xfffff;
    }

    void setInternalCarry(const bool value) { carry_ = value; }

    uint16_t doALU() { return calculateALU(); }

    template <AluOp Op, AluInput Input>
    MARTY_CPU_FORCE_INLINE uint16_t doALUFixed() {
        assert(alu_ == Op && alu_input_ == Input && "invalid static ALU specialization");
        return calculateALU<true, Op, Input>();
    }

    bool cf() { return flags() & 1; }

    bool pf() { return flags() & 4; }

    bool af() { return flags() & 0x10; }

    bool zf() { return flags() & 0x40; }

    bool sf() { return flags() & 0x80; }

    bool of() { return flags() & 0x800; }

    bool df() { return flags() & 0x400; }

    void setAluCF(const bool value) {
        if (carry_latch_ && !(group_ & groupIncDec)) {
            carry_ = value;
        }
    }

private:
    bool carry_ = false, overflow_ = false, sign_ = false, zero_ = false, auxiliary_ = false;
    unsigned parity_ = 0;

    void readFlags(const uint16_t value) {
        carry_ = (value & 1) != 0;
        overflow_ = (value & 0x800) != 0;
        parity_ = value & 4;
        sign_ = (value & 0x80) != 0;
        zero_ = (value & 0x40) != 0;
        auxiliary_ = (value & 0x10) != 0;
    }

    void readFlags() { readFlags(flags()); }

    uint16_t doRotate(const uint16_t v, const uint16_t a, const bool carry) {
        carry_ = carry;
        overflow_ = topBit(v ^ a);

        return v;
    }

    uint16_t doShift(const uint16_t v, const uint16_t a, const bool carry, const bool auxiliary) {
        auxiliary_ = auxiliary;
        doPZS(v);

        return doRotate(v, a, carry);
    }

    uint16_t doPass(const uint16_t v) {
        auxiliary_ = false;
        doPZS(v);

        return v;
    }

    uint16_t doSetmo() {
        carry_ = false;
        overflow_ = false;
        auxiliary_ = false;
        doPZS(0xFFFF);

        return 0xFFFF;
    }

    uint16_t shiftRight(const uint16_t value, const bool incoming) const {
        if (!is8086()) {
            return ((value & wordMask()) >> 1) | topBit(incoming);
        }

        // A byte operation cuts the carry between the lanes, but still shifts
        // the upper lane. Both lane inputs receive the selected incoming bit.
        return ((value >> 1) & (word_size_ ? 0xffff : 0xff7f)) | (incoming ? (word_size_ ? 0x8000 : 0x8080) : 0);
    }

    template <bool Fixed = false, AluOp Op = AluOp::ADD, AluInput Input = AluInput::TmpA>
    uint16_t calculateALU() {
        const auto operation = Fixed ? Op : alu_;
        const auto input = Fixed ? Input : alu_input_;
        const uint32_t a = registers_[static_cast<int>(input) + 12];
        uint32_t v = 0;

        switch (operation) {
            case AluOp::ADD: // ADD
            case AluOp::ADC: // ADC
                return add(a, tmpb(), carry_ && operation != AluOp::ADD);

            case AluOp::OR: // OR
                return bitwise(a | tmpb());

            case AluOp::SBB: // SBB
            case AluOp::SUBT: // SUBT
            case AluOp::CMP: // CMP
                return sub(a, tmpb(), carry_ && operation == AluOp::SBB);

            case AluOp::AND: // AND
                return bitwise(a & tmpb());

            case AluOp::XOR: // XOR
                return bitwise(a ^ tmpb());

            case AluOp::ROL: // ROL
                return doRotate((a << 1) | (topBit(a) ? 1 : 0), a, topBit(a));

            case AluOp::ROR: // ROR
                return doRotate(shiftRight(a, lowBit(a)), a, lowBit(a));

            case AluOp::LRCY: // LRCY
                return doRotate((a << 1) | (carry_ ? 1 : 0), a, topBit(a));

            case AluOp::RRCY: // RRCY
                return doRotate(shiftRight(a, carry_), a, lowBit(a));

            case AluOp::SHL: // SHL
                return doShift(a << 1, a, topBit(a), (a & 0x08) != 0);

            case AluOp::SHR: // SHR
                return doShift(shiftRight(a, false), a, lowBit(a), false);

            case AluOp::SETMO: // SETMO
                return doSetmo();

            case AluOp::SAR: // SAR
                return doShift(shiftRight(a, topBit(a)), a, lowBit(a), false);

            case AluOp::PASS: // PASS
                return doPass(a);

            case AluOp::DAA: // DAA
                {
                    const auto al = static_cast<uint8_t>(a);
                    const bool low_gt9 = (al & 0x0f) > 9;

                    // Calculate CF before modifying AF.
                    carry_ = carry_ || (al >> 4) > 9 || ((al >> 4) == 9 && low_gt9 && !auxiliary_);
                    auxiliary_ = auxiliary_ || low_gt9;

                    v = (al + (auxiliary_ ? 0x06 : 0) + (carry_ ? 0x60 : 0)) & 0xff;
                    overflow_ = (~al & v & 0x80) != 0;
                    doPZS(v);
                    break;
                }

            case AluOp::DAS: // DAS
                {
                    const auto al = static_cast<uint8_t>(a);
                    carry_ = carry_ || al > (auxiliary_ ? 0x9fU : 0x99U);
                    auxiliary_ = auxiliary_ || (al & 0x0f) > 9;

                    v = static_cast<uint8_t>(al - (auxiliary_ ? 0x06 : 0) - (carry_ ? 0x60 : 0));
                    overflow_ = (al & ~v & 0x80) != 0;
                    doPZS(v);
                    break;
                }

            case AluOp::AAA: // AAA
                carry_ = (auxiliary_ || (a & 0xf) > 9);
                auxiliary_ = carry_;
                v = a + (carry_ ? 6 : 0);
                overflow_ = (~a & v & 0x80) != 0;
                doPZS(v);

                return v & 0x0f;

            case AluOp::AAS: // AAS
                carry_ = (auxiliary_ || (a & 0xf) > 9);
                auxiliary_ = carry_;
                v = a - (carry_ ? 6 : 0);
                overflow_ = (a & ~v & 0x80) != 0;
                doPZS(v);

                return v & 0x0f;

            case AluOp::INC: // INC
                v = a + 1;
                doPZS(v);
                overflow_ = topBit((v ^ a) & (v ^ 1));
                auxiliary_ = (((v ^ a ^ 1) & 0x10) != 0);
                break;

            case AluOp::DEC: // DEC
                v = a - 1;
                doPZS(v);
                overflow_ = topBit((a ^ 1) & (v ^ a));
                auxiliary_ = (((v ^ a ^ 1) & 0x10) != 0);
                break;

            case AluOp::COM1: // COM1
                carry_ = false;
                overflow_ = false;

                return ~a;

            case AluOp::NEG: // NEG
                return sub(0, a, false);

            case AluOp::INC2: // INC2
                return a + 2; // flags never updated

            case AluOp::DEC2: // DEC2
                return a - 2; // flags never updated

            case AluOp::XI:
                assert(false && "XI must be resolved by generated code before using the ALU");
                break;
        }

        return v;
    }

    void updateFlags() {
        // `parity_` is pre-shifted
        flags_writeback_.euInput(flags()) = (flags() & 0xf702) | (overflow_ ? 0x800 : 0) | (sign_ ? 0x80 : 0) |
            (zero_ ? 0x40 : 0) | (auxiliary_ ? 0x10 : 0) | parity_ | (carry_ ? 1 : 0);
    }

    uint16_t wordMask() const { return word_size_ ? 0xffff : 0xff; }

    void doPZS(const uint16_t v) {
        static uint8_t table[0x100] = {
            4, 0, 0, 4, 0, 4, 4, 0, 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4, 0, 4, 4, 0,
            0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 0, 4, 4, 0, 4, 0, 0, 4,
            0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 0, 4, 4, 0, 4, 0, 0, 4,
            4, 0, 0, 4, 0, 4, 4, 0, 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4, 0, 4, 4, 0,
            0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 0, 4, 4, 0, 4, 0, 0, 4,
            4, 0, 0, 4, 0, 4, 4, 0, 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4, 0, 4, 4, 0,
            4, 0, 0, 4, 0, 4, 4, 0, 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4, 0, 4, 4, 0,
            0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 0, 4, 4, 0, 4, 0, 0, 4};
        parity_ = table[v & 0xff];
        zero_ = ((v & wordMask()) == 0);
        super_zero_ = (v == 0);
        sign_ = topBit(v);
    }

    void doFlags(const uint32_t result, const bool of, const bool af) {
        doPZS(result);
        overflow_ = of;
        auxiliary_ = af;
    }

    uint16_t bitwise(const uint16_t data) {
        doFlags(data, false, false);
        carry_ = false;

        return data;
    }

    void doAddSubFlags(const uint32_t result, const uint32_t x, const bool of, const bool af) {
        doFlags(result, of, af);
        setAluCF(((result ^ x) & (word_size_ ? 0x10000 : 0x100)) != 0);
    }

    static bool lowBit(const uint32_t v) { return (v & 1) != 0; }

    bool topBit(const int w) const { return (w & (word_size_ ? 0x8000 : 0x80)) != 0; }

    bool topBit(const uint32_t w) const { return (w & (word_size_ ? 0x8000 : 0x80)) != 0; }

    uint16_t topBit(const bool v) const { return v ? (word_size_ ? 0x8000 : 0x80) : 0; }

    uint16_t add(const uint32_t a, const uint32_t b, const bool c) {
        const uint32_t r = a + b + (c ? 1 : 0);
        doAddSubFlags(r, a ^ b, topBit((r ^ a) & (r ^ b)), ((a ^ b ^ r) & 0x10) != 0);

        return r;
    }

    uint16_t sub(const uint32_t a, const uint32_t b, const bool c) {
        const uint32_t r = a - (b + (c ? 1 : 0));
        doAddSubFlags(r, a ^ b, topBit((a ^ b) & (r ^ a)), ((a ^ b ^ r) & 0x10) != 0);

        return r;
    }

public:
    struct Cycle
    {
        uint32_t address = 0;
        uint8_t segment = 0, memory = 0, io = 0;
        uint16_t data = 0;
        uint8_t status = static_cast<uint8_t>(BusStatus::Passive), queueByte = 0;
        TState t = TState::TIdle;
        bool ale = false, lock = false, qs0 = false, qs1 = false, bhe = false;
        int16_t microcodePointer = -1;
        TState nextBus = TState::TIdle;
        uint8_t nextIoType = static_cast<uint8_t>(BusStatus::Passive);
        bool ready = true, interruptFlag = false;

        uint8_t queueStatus() const { return static_cast<uint8_t>(qs0) | (static_cast<uint8_t>(qs1) << 1); }
    };

    PrefetchQueue queue;

    // Maximum-mode queue status outputs, latched once per clock.
    // QS1:QS0 is:
    // 00 . idle
    // 01 F first opcode byte
    // 10 E queue flush
    // 11 S subsequent byte
    bool qs0() const { return qs0_pin_; }
    bool qs1() const { return qs1_pin_; }

    uint8_t queueStatus() const { return static_cast<uint8_t>(qs0_pin_) | (static_cast<uint8_t>(qs1_pin_) << 1); }
    uint8_t queueByte() const { return queue_byte_pin_; }

    // Like the interpreted core, execute clocks and test stop flags directly.
    template <class Host>
    uint64_t runFor(Host& host, const uint64_t clocks) {
        beginRun();
        for (uint64_t n = 0; n < clocks; ++n) {
            clock(host);
            if (executionStopped()) {
                return n + 1;
            }
        }
        return clocks;
    }

    template <class Iterator>
    void setPrefetchQueue(Iterator first, Iterator last) {
        assert(cycle_count_ == 0 && "prefetch initialization requires a reset CPU");
        queue.assign(first, last, pc());
        assert(queue.size() <= (is8086() ? 6u : 4u) && "prefetch queue exceeds model capacity");
        queue_bytes_ = queue.size();
        pc() += static_cast<uint16_t>(queue.size());
        queue_filled_ = queue.size() >= (is8086() ? 5u : 4u);
    }

    uint64_t cycleCount() const { return cycle_count_; }
    uint64_t instructionCount() const { return instruction_count_; }
    uint16_t instructionPointer() const { return instruction_ip_; }
    uint16_t instructionSegment() const { return instruction_cs_; }
    uint16_t nextInstructionPointer() const { return next_ip_; }
    uint16_t nextInstructionSegment() const { return next_cs_; }
    bool instructionBoundary() const { return next_instruction_; }
    bool overlappingInstruction() const { return loader_ == 3; }
    bool halted() const { return eu_ == Halted; }

    // 86Box integration: coprocessor escape hook and a few read-only probes.
    using EscHook = void (*)(void* ctx, uint8_t opcode, uint8_t modrm, uint16_t ea, uint8_t segment);
    void setEscHook(EscHook hook, void* ctx) {
        esc_hook_ = hook;
        esc_ctx_ = ctx;
    }
    bool nmiPending() const { return nmi_pending_; }
    // The line is high but has not yet been sampled long enough to latch.
    bool nmiSampling() const { return nmi_line_ && !nmi_pending_ && nmi_samples_ < 2; }
    bool inInterrupt() const { return group_ == interruptGroup; }
    uint8_t currentOpcode() const { return opcode_; }
    void setNmiLine(const bool level) { nmi_line_ = level; }
    void setTestPin(const bool level) { test_pin_ = level; }
    const char* executionState() const {
        if (eu_ == Halted) {
            return "Halted";
        }
        if (eu_ >= HaltingStart) {
            return "Halting";
        }
        if (eu_ == Suspend) {
            return "Suspending";
        }
        if (eu_ == CorrectPC) {
            return "Correcting PC";
        }
        if (eu_ != Running) {
            return "Bus transfer";
        }
        if (state_ == stateWaitingForQueueData) {
            return "Waiting for queue data";
        }
        if (state_ == stateSingleCycleWait) {
            return "Single cycle wait";
        }
        return "Running";
    }

    uint8_t queueRead(const QueueReadState kind) {
        // Callers stall on an empty queue before attempting a read.
        assert(!queue.empty());

        const uint8_t value = queue.front();
        if (kind == QueueReadState::SubsequentByte && in_instruction_) {
            checkSoftwareInterruptBreakpoint(opcode_, value);
        }
        queue.pop_front();
        dequeueing_ = true;
        next_queue_status_ = kind;
        next_queue_byte_ = value;
        last_queue_byte_ = value;

        return value;
    }

    void startWriteRniDDP0() { mc_bus(true, false, true, 3, 3); }

    void mc_bus(const bool write, const bool iak, const bool rni, const uint8_t segment, const uint8_t factor) {
        // A prefetch entering address preparation can be canceled by an EU
        // request. Its T1/ALE is suppressed, but byte selection still reaches
        // BHE two clocks later. A fetch already prepared retains word width.
        aborted_prefetch_ = is8086() && bus_ == TState::TIdle && canPrefetch();
        request_ = {write, iak, rni, segment, factor};
        eu_ = IODelay1;

        if (bus_ == TState::T3 || bus_ == TState::TWait || canPrefetch()) {
            eu_ = IODelay2;
        }

        if (bus_ == TState::T4 || bus_ == TState::TIdle) {
            bus_status_ = BusStatus::Passive;
        }

        io_requested_ = true;
    }

    void flushQueue() {
        queue.clear();
        queue_bytes_ = 0;
        next_queue_status_ = QueueReadState::Flush;
        next_queue_byte_ = last_queue_byte_;
        flushing_ = true;
    }

    void correctPC() { eu_ = CorrectPC; }

    void suspendPrefetch() {
        prefetching_ = false;

        if (bus_ != TState::T4 && bus_ != TState::TIdle) {
            eu_ = Suspend;
        }
        else {
            bus_status_ = BusStatus::Passive;
        }
    }

private:
    TState bus_ = TState::TIdle;

    enum EU
    {
        Running,
        IODelay2,
        IODelay1,
        FirstStart,
        FirstDone,
        SecondDone,
        CorrectPC,
        Suspend,
        HaltingStart,
        Halted
    } eu_ = Running;

    BusStatus bus_status_ = BusStatus::Passive, last_bus_status_ = BusStatus::Passive;
    int io_segment_ = 1;
    uint32_t io_address_ = 0, address_bus_ = 0;
    uint16_t io_index_ = 0;
    uint16_t io_read_ = 0, io_write_ = 0, committed_write_ = 0;
    bool bus_word_ = false, last_bus_word_ = false, bhe_pin_ = false, aborted_prefetch_ = false;

    struct BusRequest
    {
        bool write = false, acknowledge = false, complete = false;
        uint8_t segment = 0, indexUpdate = 0;
    } request_;

    bool io_requested_ = false, prefetching_ = true, flushing_ = false;
    bool t4_ = false, t5_ = false, t6_ = false, queue_filled_ = false, dequeueing_ = false;
    bool lock_ = false, locking_ = false, read_prefix_ = false;
    bool interrupt_lock_ = false;
    bool started_ = false, next_instruction_ = false;
    EscHook esc_hook_ = nullptr;
    void* esc_ctx_ = nullptr;
    bool esc_pending_ = false;
    uint8_t esc_opcode_ = 0, esc_modrm_ = 0;
    bool ready_ = true, ready_at_t2_ = true;
    bool intr_line_ = false, nmi_line_ = false, nmi_pending_ = false;
    unsigned nmi_samples_ = 0;
    FlagsWriteback flags_writeback_;
    bool boundary_checked_ = false, trap_ = false, all_shadow_ = false;
    bool boundary_if_ = false, inhibit_all_ = false;
    bool halt_blocks_prefetch_ = false;
    uint16_t interrupt_entry_ = 0;
    uint64_t cycle_count_ = 0, instruction_count_ = 0;
    uint16_t instruction_ip_ = 0, instruction_cs_ = 0xffff, next_ip_ = 0, next_cs_ = 0xffff;
    QueueReadState next_queue_status_ = QueueReadState::NoOperation;
    bool qs0_pin_ = false, qs1_pin_ = false;
    uint8_t next_queue_byte_ = 0, last_queue_byte_ = 0, queue_byte_pin_ = 0;
    int loader_ = 0;
    uint8_t next_opcode_ = 0;
    uint32_t next_group_ = 0;
    MicrocodeId pending_ = invalidMethod;

    bool canPrefetch() const {
        return prefetching_ && !halt_blocks_prefetch_ && !io_requested_ && bus_status_ == BusStatus::Passive && !t4_ &&
            !queue_filled_;
    }

    bool acceptInterrupt(const int nextLoader, const bool irqEnabled) {
        if (!boundary_checked_) {
            // A queue stall can retry this boundary after FLAGS changes.
            boundary_if_ = irqEnabled;
            inhibit_all_ = all_shadow_;
            all_shadow_ = false;
            boundary_checked_ = true;
        }
        uint16_t entry = 0;
        if (!inhibit_all_) {
            if (nmi_pending_) {
                nmi_pending_ = false;
                entry = 0x1001;
            }
            else if (boundary_if_ && intr_line_) {
                entry = 0x1002;
            }
            else if (trap_) {
                entry = 0x1000;
            }
        }
        if (entry) {
            // An external interrupt starts a new instruction boundary.
            // Its handler entry can itself be single-stepped if TF is
            // still set here. Servicing INT1 consumes the pending trap.
            trap_ = entry != 0x1000 && (flags() & 0x100);
            interrupt_entry_ = entry;
            loader_ = nextLoader | 1;
            return true;
        }
        return false;
    }

    void readOpcode(const int nextLoader, const bool irqEnabled) {
        if (!read_prefix_ && acceptInterrupt(nextLoader, irqEnabled)) {
            return;
        }
        if (queue_bytes_) {
            next_ip_ = static_cast<uint16_t>(pc() - queue_bytes_);
            next_cs_ = sr(1);
            if (!read_prefix_) {
                next_instruction_ = true;
                // 0.5.0 Moved trap sampling earlier
                trap_ = (flags() & 0x100) != 0;
            }
            started_ = true;
            next_opcode_ = queueRead(QueueReadState::FirstByte);
            next_group_ = mc_instruction_table[next_opcode_].group;
            loader_ = nextLoader | 1;
        }
        else {
            loader_ = nextLoader & 2;
        }
    }

    // Run the 86Box coprocessor hook for an ESC whose EA and segment are now settled.
    void fireEsc() {
        if (!esc_pending_) {
            return;
        }
        esc_pending_ = false;
        if (esc_hook_) {
            const auto seg = segment_override_.value_or(segment_);
            esc_hook_(esc_ctx_, esc_opcode_, esc_modrm_, ind(), uint8_t(seg));
        }
    }

    void startInstruction() {
        fireEsc();
        if (!read_prefix_) {
            instruction_ip_ = next_ip_;
            instruction_cs_ = next_cs_;
        }
        checkOpcode(next_opcode_);
        opcode_ = next_opcode_;
        group_ = next_group_;
        if (group_ & groupNonPrefix) {
            ++instruction_count_;
            boundary_checked_ = false;
        }
    }

    void startInterrupt() {
        fireEsc();
        boundary_checked_ = false;
        segment_override_.reset();
        f1_ = repne_ = lock_ = read_prefix_ = false;
        configure_instruction(0, 0, interruptGroup, true);
        microcode_pointer_ = interrupt_entry_;
        interrupt_entry_ = 0;
        rni_ = nx_ = false;
        in_instruction_ = true;
        state_ = stateRunning;
        pending_ = invalidMethod;
        eu_ = Running;
        loader_ = 2;
    }

    void startMicrocode(uint8_t modrm) {
        loader_ = 2;
        startInstruction();
        read_prefix_ = false;
        const auto& instruction = mc_instruction_table[opcode_];
        configure_instruction(opcode_, modrm, group_, instruction.word);
        if ((opcode_ & 0xf8) == 0xd8) {
            esc_pending_ = true;
            esc_opcode_ = opcode_;
            esc_modrm_ = modrm;
        }
        // POP sreg and MOV sreg suppress trap, INTR, and NMI.
        if (group_ & groupLoadSegmentRegister) {
            all_shadow_ = true;
        }
        microcode_pointer_ = instruction.entry[modRMReg()];
        state_ = instruction.extensionDelay ? stateSingleCycleWait : stateRunning;
        rni_ = false;
        in_instruction_ = true;

        if (use_memory_) {
            const auto& ea = mc_ea_table[modrm];
            segment_ = ea.segment;
            microcode_return_ = microcode_pointer_;
            microcode_pointer_ = ea.startAddress;
            state_ = stateSingleCycleWait;
        }

        pending_ = invalidMethod;
        eu_ = Running;
    }

    void startDiscrete() {
        loader_ = 0;
        startInstruction();
        read_prefix_ = false;

        if (group_ & groupLOCK) {
            locking_ = true;
            read_prefix_ = true;

            return;
        }

        if (group_ & groupREP) {
            f1_ = true;
            repne_ = !(opcode_ & 1);
            read_prefix_ = true;

            return;
        }

        if (group_ & groupSegmentOverride) {
            segment_override_ = static_cast<Segment>((opcode_ >> 3) & 3);
            read_prefix_ = true;

            return;
        }

        if (opcode_ == 0xf4) {
            loader_ = 2;
            rni_ = nx_ = false;
            eu_ = HaltingStart;
        }
        else {
            flags_writeback_.logicOpcode = opcode_;
        }
    }

    void startBus() {
        const bool memory = group_ & groupMemory;

        if (request_.acknowledge) {
            bus_status_ = BusStatus::InterruptAcknowledge;
        }
        else if (request_.write) {
            bus_status_ = memory ? BusStatus::MemoryWrite : BusStatus::IoWrite;
        }
        else {
            bus_status_ = memory ? BusStatus::MemoryRead : BusStatus::IoRead;
        }
    }

    uint32_t busAddress(const uint16_t offset) { return io_segment_ == 9 ? offset : physical(sr(io_segment_), offset); }

    void accessDone(const uint8_t high) {
        opr() |= static_cast<uint16_t>(high) << 8;

        if (request_.complete) {
            rni_ = true;
            in_instruction_ = false;
        }

        switch (request_.indexUpdate) {
            case 0:
                ind() += 2;
                break;

            case 1:
                ind() += (word_size_ ? 2 : 1) * (df() ? -1 : 1);
                break;

            case 2:
                ind() -= 2;
                break;
        }

        eu_ = Running;
    }

    template <bool Capture>
    MARTY_CPU_FORCE_INLINE void executeEU(Cycle* snapshot) {
        switch (eu_) {
            case Suspend:
                if (bus_ == TState::T4) {
                    eu_ = Running;
                }

                return;

            case CorrectPC:
                if (bus_status_ == BusStatus::Passive && bus_ != TState::T4 && !t4_) {
                    pc() -= static_cast<uint16_t>(queue_bytes_);
                    queue_bytes_ = 0;
                    eu_ = Running;
                }

                return;

            case IODelay2:
                if (!ready_ && (bus_ == TState::T3 || bus_ == TState::TWait)) {
                    return;
                }
                eu_ = IODelay1;

                return;

            case IODelay1:
                if (bus_ != TState::T4) {
                    eu_ = FirstStart;
                }

                return;

            case FirstStart:
                if (bus_status_ != BusStatus::Passive) {
                    return;
                }

                io_write_ = is8086() ? opr() : static_cast<uint8_t>(opr());
                io_segment_ = request_.segment;

                if (io_segment_ == 3) {
                    io_segment_ = static_cast<int>(
                        segment_override_.value_or((group_ & groupEffectiveAddress) ? segment_ : Segment::DS));
                }
                else if (io_segment_ == 1) {
                    io_segment_ = 9;
                }

                io_index_ = ind();
                io_address_ = busAddress(io_index_);
                bus_word_ = is8086() && word_size_ && !(io_address_ & 1);
                eu_ = FirstDone;
                startBus();

                return;

            case FirstDone:
                if (!word_size_ || bus_word_) {
                    io_requested_ = false;
                }

                if (bus_status_ != BusStatus::Passive) {
                    return;
                }

                io_write_ =
                    is8086() ? static_cast<uint16_t>((opr() >> 8) | (opr() << 8)) : static_cast<uint8_t>(opr() >> 8);
                opr() = io_read_;

                // The 8088 BIU fills the high byte of OPR with ones on byte memory reads.
                // The undefined FE CALL/JMP forms expose all 16 bits of OPR. For example,
                // FE 20 (JMP byte [BX+SI]) jumps to FF40h if the byte at [BX+SI] is 40h.
                if (!is8086() && !word_size_ && last_bus_status_ == BusStatus::MemoryRead) {
                    opr() |= 0xff00;
                }

                if (!word_size_ || bus_word_) {
                    accessDone(0);
                }
                else {
                    opr() &= 0xff;
                    io_index_ = static_cast<uint16_t>(ind() + 1);
                    io_address_ = busAddress(io_index_);
                    eu_ = SecondDone;
                    startBus();
                }

                return;

            case SecondDone:
                io_requested_ = false;

                if (bus_status_ == BusStatus::Passive) {
                    accessDone(io_read_);
                }

                return;

            case HaltingStart:
            case Halted:
                return;
            case Running:
                break;
        }

        if (state_ == stateSingleCycleWait) {
            state_ = stateRunning;

            return;
        }

        if (state_ == stateWaitingForQueueData && !queue_bytes_) {
            return;
        }

        if (pending_ == invalidMethod) {
            assert(microcode_pointer_ < 8192 && "invalid generated entry address");

            if constexpr (Capture) {
                snapshot->microcodePointer = static_cast<int16_t>(microcode_pointer_);
            }
            const auto entry = resolveDispatch(microcode_pointer_, microcode_methods_);

            assert(entry.method != invalidMethod && "unmapped generated entry");

            pending_ = entry.method;
            microcode_pointer_ = entry.next;
        }

        state_ = stateRunning;
        // Bind the generated word's F bus terminal to its next-clock input.
        // ALU and loader helpers continue to read the clocked register.
        const auto flags = [this]() -> uint16_t& { return flags_writeback_.euInput(this->flags()); };
#include "microcode_dispatch.inc"


        if (state_ != stateWaitingForQueueData) {
            pending_ = invalidMethod;
        }
    }

public:
    template <class Host>
    void clock(Host& host) {
        clockImpl<false>(host, nullptr);
    }

    // SST and explicit trace callers supply storage; ordinary clocks have none.
    template <class Host>
    void clockWithCycles(Host& host, Cycle& snapshot) {
        snapshot = {};
        clockImpl<true>(host, &snapshot);
    }

    // A maximum-mode grant takes effect after this clock. Finish both
    // halves of a split access and keep LOCK and the INTA pair atomic.
    bool canGrantBus() const {
        return (bus_ == TState::TIdle || bus_ == TState::T4) && !lock_ && !locking_ &&
            !interrupt_lock_ && eu_ != SecondDone && !(eu_ == FirstDone && word_size_ && !bus_word_);
    }

    // The shared bus coordinator calls host.tick() after resolving all
    // masters. Keep the EU, loader and QS running while T1 is inhibited.
    template <class Host>
    void clockOnSharedBus(Host& host, Cycle& snapshot, bool inhibitBus) {
        assert(!inhibitBus || bus_ == TState::TIdle || bus_ == TState::T4);
        snapshot = {};
        clockImpl<true, true>(host, &snapshot, inhibitBus);
    }

private:
    template <bool Capture, bool SharedBus = false, class Host>
    void clockImpl(Host& host, Cycle* snapshot, bool inhibitBus = false) {
        next_instruction_ = false;
        ready_ = host.ready();
        intr_line_ = host.interruptPending();
        if (!nmi_line_) {
            nmi_samples_ = 0;
        }
        else if (nmi_samples_ < 2 && ++nmi_samples_ == 2) {
            nmi_pending_ = true;
        }
        const bool irqEnabled = flags_writeback_.clock(flags(), (group_ & groupCLI) != 0);
        interrupt_pending_ = nmi_pending_ || trap_ || (intr_line_ && (flags() & 0x200) && !all_shadow_);
        TState nextBus = bus_;
        const bool writing = bus_status_ == BusStatus::MemoryWrite || bus_status_ == BusStatus::IoWrite;
        bool prefetchComplete = false;
        const bool completingWord = last_bus_word_;

        // Queue activity during clock N drives QS0/QS1 in clock N+1. Latch
        // before executing this clock's EU/loader, and default the next clock
        // to 00 so a stall or prefetch alone cannot repeat a dequeue pulse.
        const auto queueStatus = static_cast<uint8_t>(next_queue_status_);
        qs0_pin_ = (queueStatus & 1) != 0;
        qs1_pin_ = (queueStatus & 2) != 0;
        queue_byte_pin_ = next_queue_byte_;
        if constexpr (Capture) {
            snapshot->qs0 = qs0_pin_;
            snapshot->qs1 = qs1_pin_;
            snapshot->queueByte = queue_byte_pin_;
            snapshot->t = bus_;
            snapshot->ready = ready_;
        }
        next_queue_status_ = QueueReadState::NoOperation;
        next_queue_byte_ = 0;
        t6_ = t5_;
        t5_ = t4_;
        t4_ = false;
        const auto cycleBusStatus = bus_status_;
        // The BIU begins address generation before this clock's EU writeback.
        const auto fetch_segment = sr(1);

        switch (bus_) {
            case TState::T1:
                if constexpr (Capture) {
                    snapshot->ale = true;
                }
                if (bus_status_ == BusStatus::Halt) {
                    // HALT announces one T1 without starting a memory or I/O transfer.
                    if (eu_ == HaltingStart) {
                        eu_ = Halted;
                    }
                    bhe_pin_ = is8086();
                    last_bus_status_ = BusStatus::Halt;
                    bus_status_ = BusStatus::Passive;
                    nextBus = TState::TIdle;
                    break;
                }
                host.startAccess(io_address_, bus_status_, bus_word_ ? 2 : 1);
                address_bus_ = io_address_;
                bhe_pin_ = is8086() && !bus_word_ && !(io_address_ & 1);
                nextBus = TState::T2;
                break;

            case TState::T2:
                {
                    // T2 READY determines S2:S0 and the 8288 strobes through Tw.
                    // The BIU still samples READY at T3 and each Tw to complete the transfer.
                    ready_at_t2_ = ready_;
                    const unsigned seg = io_segment_ == 0 ? 0 : io_segment_ == 2 ? 1 : io_segment_ == 3 ? 3 : 2;
                    address_bus_ = (address_bus_ & 0x0ffff) | (seg << 16) | (flags() & 0x200 ? 0x40000 : 0);

                    if (writing) {
                        // Supply the motherboard converter before sampling
                        // READY in T3; the CPU write completes in T4 as usual.
                        host.driveWriteData(io_write_);
                        const uint16_t pins = is8086() && (io_address_ & 1)
                            ? static_cast<uint16_t>((io_write_ << 8) | (io_write_ >> 8))
                            : io_write_;
                        address_bus_ = (address_bus_ & (is8086() ? 0xf0000 : 0xfff00)) | pins;
                    }

                    if (bus_status_ == BusStatus::InterruptAcknowledge) {
                        // The 8086 requests each INTA cycle separately; the
                        // 8088 splits one request. Track the pair independently
                        // of the EU's first/second byte state on either model.
                        interrupt_lock_ = !interrupt_lock_;
                        host.setLock(interrupt_lock_);
                    }
                    nextBus = TState::T3;
                    break;
                }

            case TState::T3:
            case TState::TWait:
                if (bus_status_ == BusStatus::InstructionFetch &&
                    queue_bytes_ - static_cast<unsigned>(dequeueing_) + (bus_word_ ? 2 : 1) >= (is8086() ? 5u : 4u)) {
                    queue_filled_ = true;
                }
                if (!ready_) {
                    nextBus = TState::TWait;
                    break;
                }
                last_bus_word_ = bus_word_;
                if (writing) {
                    io_read_ = io_write_;
                    committed_write_ = io_write_;
                }
                else {
                    io_read_ = host.read();
                }
                host.setPassiveOrHalt(true);

                if (is8086()) {
                    if (bus_word_) {
                        if constexpr (Capture) {
                            snapshot->data = io_read_;
                        }
                        address_bus_ = (address_bus_ & 0xf0000) | io_read_;
                    }
                    else if (io_address_ & 1) {
                        const auto data = static_cast<uint16_t>(io_read_ << 8);
                        if constexpr (Capture) {
                            snapshot->data = data;
                        }
                        address_bus_ = (address_bus_ & 0xf00ff) | data;
                    }
                    else {
                        const auto data = io_read_ & 0xff;
                        if constexpr (Capture) {
                            snapshot->data = data;
                        }
                        address_bus_ = (address_bus_ & 0xfff00) | data;
                    }

                    // A byte read also latches the undriven lane. On odd accesses
                    // the BIU exchanges the two lanes before delivering OPR.
                    io_read_ = static_cast<uint16_t>(address_bus_);

                    if (io_address_ & 1) {
                        io_read_ = static_cast<uint16_t>((io_read_ << 8) | (io_read_ >> 8));
                    }
                }
                else {
                    if constexpr (Capture) {
                        snapshot->data = io_read_;
                    }
                    address_bus_ = (address_bus_ & 0xfff00) | io_read_;
                }

                last_bus_status_ = bus_status_;
                bus_status_ = BusStatus::Passive;
                nextBus = TState::T4;
                break;

            case TState::T4:
                if (last_bus_status_ == BusStatus::MemoryWrite || last_bus_status_ == BusStatus::IoWrite) {
                    host.write(committed_write_);
                }
                if (last_bus_status_ == BusStatus::InstructionFetch) {
                    prefetchComplete = true;
                }

                nextBus = TState::TIdle;
                t4_ = true;
                break;

            case TState::TIdle:
                if (aborted_prefetch_ && eu_ == IODelay1) {
                    bhe_pin_ = !word_size_;
                    aborted_prefetch_ = false;
                }

                break;
        }

        if constexpr (Capture) {
            snapshot->address = address_bus_;
            snapshot->bhe = bhe_pin_;
            const bool data_phase = bus_ == TState::T3 || bus_ == TState::TWait;
            const bool active = bus_ == TState::T1 || bus_ == TState::T2 || (data_phase && !ready_at_t2_);
            snapshot->status = static_cast<uint8_t>(active ? cycleBusStatus : BusStatus::Passive);

            if (bus_ == TState::T2 || data_phase || bus_ == TState::T4) {
                snapshot->segment = (address_bus_ >> 16) & 3;

                if (bus_ == TState::T2 || bus_ == TState::T3 || (bus_ == TState::TWait && !ready_at_t2_)) {
                    if (cycleBusStatus == BusStatus::InstructionFetch || cycleBusStatus == BusStatus::MemoryRead) {
                        snapshot->memory = 4;
                    }

                    if (cycleBusStatus == BusStatus::MemoryWrite) {
                        snapshot->memory = bus_ == TState::T2 ? 2 : 3;
                    }

                    if (cycleBusStatus == BusStatus::IoRead) {
                        snapshot->io = 4;
                    }

                    if (cycleBusStatus == BusStatus::IoWrite) {
                        snapshot->io = bus_ == TState::T2 ? 2 : 3;
                    }
                }
            }
            else {
                snapshot->segment = 4;
            }
        }

        if (dequeueing_) {
            dequeueing_ = false;
            --queue_bytes_;
        }

        const bool refillDelay = t4_ || (t5_ && queue_bytes_ >= 3);
        if (bus_ == TState::TIdle && queue_bytes_ < (is8086() ? 5u : 4u) &&
            (last_bus_status_ != BusStatus::InstructionFetch || !refillDelay)) {
            queue_filled_ = false;
        }

        // The BIU sees the decoded instruction at the start of this clock.
        // Interrupt FC selects the entry; SC replaces HLT in the decoder.
        const bool haltDecoded = opcode_ == 0xf4;
        const bool injectHaltCycle =
            haltDecoded && eu_ == HaltingStart && bus_ == TState::TIdle && bus_status_ == BusStatus::Passive;
        // An interrupted HLT uses the normal queue refill delay. Only a HALT
        // indication on the bus extends the hold through T6.
        // This causes an extra cycle waking from HALT that eluded explanation
        // for quite some time!
        halt_blocks_prefetch_ = haltDecoded ||
            (halt_blocks_prefetch_ && (refillDelay || (t6_ && cycleBusStatus == BusStatus::Halt)));

        if ((loader_ & 2) && !haltDecoded) {
            executeEU<Capture>(snapshot);
        }

        if (locking_) {
            locking_ = false;
            lock_ = true;
            host.setLock(true);
        }

        const bool previousLock = lock_;
        switch (loader_) {
            case 0:
                readOpcode(0, irqEnabled);
                break;

            case 1:
            case 3:
                // Retire the previous instruction's prefixes on the first-byte
                // queue signal, even if the next ModR/M byte is still in flight.
                if (group_ & groupNonPrefix) {
                    segment_override_.reset();
                    f1_ = false;
                    repne_ = false;
                    lock_ = false;
                }

                if (interrupt_entry_) {
                    startInterrupt();
                }
                else if (!(next_group_ & groupMicrocoded)) {
                    startDiscrete();
                }
                else if (!(next_group_ & groupEffectiveAddress)) {
                    startMicrocode(0);
                }
                else {
                    loader_ = 1;

                    if (queue_bytes_) {
                        startMicrocode(queueRead(QueueReadState::SubsequentByte));
                    }
                }

                break;

            case 2:
                if (haltDecoded) {
                    // A segment load can defer a single-step trap until HLT.
                    acceptInterrupt(0, irqEnabled);
                }
                else if (rni_) {
                    readOpcode(0, irqEnabled);
                }
                else if (nx_) {
                    readOpcode(2, irqEnabled);
                }

                break;
        }

        if (previousLock && !lock_) {
            host.setLock(false);
        }

        if (prefetchComplete) {
            queue.push_back(static_cast<uint8_t>(io_read_), pc());
            ++queue_bytes_;
            ++pc();

            if (completingWord) {
                queue.push_back(static_cast<uint8_t>(io_read_ >> 8), pc());
                ++queue_bytes_;
                ++pc();
            }
        }

        if (injectHaltCycle) {
            bus_status_ = BusStatus::Halt;
        }

        if (!inhibitBus && nextBus == TState::TIdle && bus_status_ != BusStatus::Passive) {
            nextBus = TState::T1;
            host.setPassiveOrHalt(bus_status_ == BusStatus::Halt);

            if (bus_status_ == BusStatus::InstructionFetch) {
                io_index_ = pc();
                io_address_ = physical(fetch_segment, io_index_);
                bus_word_ = is8086() && !(io_address_ & 1);
            }
        }

        if (!inhibitBus && canPrefetch()) {
            bus_status_ = BusStatus::InstructionFetch;
            io_segment_ = 1;
        }

        if (flushing_) {
            flushing_ = false;
            prefetching_ = true;
        }

        if constexpr (Capture) {
            snapshot->lock = lock_ || interrupt_lock_;
            snapshot->nextBus = nextBus;
            snapshot->nextIoType = static_cast<uint8_t>(bus_status_);
            snapshot->interruptFlag = (flags() & 0x200) != 0;
        }

        bus_ = nextBus;
        ++cycle_count_;
        if constexpr (!SharedBus) {
            host.tick();
        }
        if (next_instruction_) {
            checkExecutionBreakpoint(next_cs_, next_ip_);
        }
    }
};

} // namespace marty::intel

#undef MARTY_CPU_FORCE_INLINE
