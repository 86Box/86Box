/* SPDX-License-Identifier: BSD-3-Clause
 * Standalone untimed executor for the measured CT1748/CT3990 diagnostic
 * subset.  Ported field-for-field from tools/ct1748_diagnostic_subset.py
 * (class ObservedSubset). Its arithmetic view includes measured signed
 * 16.16 A-feedback additions and sampled foreground operand replacement.
 * Complete pipeline timing, circular/external memory,
 * real-time interrupts and audio remain outside this diagnostic executor.
 * Unmeasured instructions or fields stop evaluation with a sticky error.
 */
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ct1748_exec.h"
#include "ct1748_alu.h"

#define XRAM_SIZE 192u
#define YRAM_SIZE 128u
#define FIFO_DEPTH 4u
#define ERROR_MAX 160

typedef struct {
    uint16_t value;
    uint8_t  delay;
} fifo_entry_t;

typedef struct {
    uint16_t m, n;
    int      valid;
} multiplier_sample_t;

typedef struct {
    uint32_t *code;
    size_t    code_words;
    unsigned  pc;
    int       has_a, has_b, has_d, has_t;
    uint16_t  a, b, d, t;
    int       has_a_full;
    uint32_t  a_full;
    /* Current ALU result, copied into A only by the same instruction. */
    int       has_alu_full;
    uint32_t  alu_full;
    int       has_e1;
    uint16_t  e1;
    int       has_bsc_reg;
    int       bsc_reg;
    int       has_m, has_n;
    uint16_t  m, n;
    uint8_t   mul_control, mul_control_known, mul_delay;
    int       mul_pipeline_ready;
    multiplier_sample_t mul_history[2];
    fifo_entry_t fifo[FIFO_DEPTH];
    unsigned  fifo_count;
    int       has_x0, has_y0;
    unsigned  x0, y0;
    uint16_t  xram[XRAM_SIZE];
    uint8_t   xram_valid[XRAM_SIZE];
    uint16_t  yram[YRAM_SIZE];
    uint8_t   yram_valid[YRAM_SIZE];
    int       sat;
    uint16_t  ccr, ccr_known;
    uint8_t   data, command;
    int       has_output;
    uint8_t   output;
    uint8_t   inactive_sources;
    uint8_t   irq_mask, irq_mask_known;
    int       irq_enabled;
    int       has_return_pc;
    unsigned  return_pc;
    int       has_irq_vector;
    unsigned  irq_vector;
    int       masked_command, masked_read;
    unsigned  command_tail_steps;
    int       failed;
    char      error[ERROR_MAX];
} ct1748_exec_t;

/* --- error handling ---------------------------------------------------- */

static void
exec_set_error(ct1748_exec_t *cpu, unsigned pc, const char *reason)
{
    if (cpu->failed)
        return;
    snprintf(cpu->error, sizeof(cpu->error), "PC=%03x: %s", pc, reason != NULL ? reason : "");
    cpu->failed = 1;
}

#define FAIL(reason) do { exec_set_error(cpu, cpu->pc, (reason)); return 0; } while (0)

/* --- state helpers ----------------------------------------------------- */

static int
read_ram(const uint16_t *ram, const uint8_t *valid, int has_addr, unsigned addr,
         unsigned size, uint16_t *out, const char **reason)
{
    if (!has_addr || addr >= size) {
        *reason = "uninitialized/out-of-range data RAM address";
        return 0;
    }
    if (!valid[addr]) {
        *reason = "uninitialized data RAM";
        return 0;
    }
    *out = ram[addr];
    return 1;
}

static int
write_ram(uint16_t *ram, uint8_t *valid, int has_addr, unsigned addr,
          unsigned size, uint16_t value, const char **reason)
{
    if (!has_addr || addr >= size) {
        *reason = "uninitialized/out-of-range data RAM address";
        return 0;
    }
    ram[addr] = value;
    valid[addr] = 1;
    return 1;
}

/* Left-bus source.  Returns 0 on failure with *reason set. */
static int
exec_left(const ct1748_exec_t *cpu, unsigned source, uint16_t *out, const char **reason)
{
    if (source == 0u)
        return read_ram(cpu->xram, cpu->xram_valid, cpu->has_x0, cpu->x0, XRAM_SIZE, out, reason);
    if (source == 2u)
        return read_ram(cpu->yram, cpu->yram_valid, cpu->has_y0, cpu->y0, YRAM_SIZE, out, reason);
    if (source == 4u) {
        if (!cpu->has_t) {
            *reason = "uninitialized T register";
            return 0;
        }
        *out = cpu->t;
        return 1;
    }
    if (source == 5u && cpu->has_e1 && cpu->e1 == 0x808u) {
        *out = (uint16_t)((uint16_t)cpu->data | ((uint16_t)cpu->command << 8));
        return 1;
    }
    *reason = "unimplemented L source";
    return 0;
}

/* Z-bus source.  Returns 0 on failure with *reason set. */
static int
exec_z(ct1748_exec_t *cpu, unsigned source, uint16_t *out, const char **reason)
{
    if (source == 1u) {
        unsigned i;
        if (cpu->fifo_count == 0u) {
            *reason = "FIFO underflow/stale output is not modeled";
            return 0;
        }
        for (i = 0; i < cpu->fifo_count; i++) {
            if (cpu->fifo[i].delay != 0u) {
                *reason = "FIFO pipeline separation is outside measured scope";
                return 0;
            }
        }
        *out = cpu->fifo[0].value;
        for (i = 1; i < cpu->fifo_count; i++)
            cpu->fifo[i - 1] = cpu->fifo[i];
        cpu->fifo_count--;
        return 1;
    }
    if (source == 0u) {
        if (!cpu->has_d) {
            *reason = "uninitialized Z source";
            return 0;
        }
        *out = cpu->d;
        return 1;
    }
    if (source == 2u) {
        if (!cpu->has_a) {
            *reason = "uninitialized Z source";
            return 0;
        }
        *out = cpu->a;
        return 1;
    }
    if (source == 3u) {
        if (!cpu->has_b) {
            *reason = "uninitialized Z source";
            return 0;
        }
        *out = cpu->b;
        return 1;
    }
    if (source == 4u) {
        if (!cpu->has_t) {
            *reason = "uninitialized Z source";
            return 0;
        }
        *out = cpu->t;
        return 1;
    }
    if (source == 5u) {
        if ((cpu->ccr_known & 0xff80u) != 0xff80u) {
            *reason = "uninitialized CCR fields";
            return 0;
        }
        *out = (uint16_t)(cpu->ccr | 0x7fu);
        return 1;
    }
    *reason = "unimplemented Z source";
    return 0;
}

static int
exec_push_fifo(ct1748_exec_t *cpu, uint16_t value, const char **reason)
{
    if (cpu->fifo_count >= FIFO_DEPTH) {
        *reason = "FIFO overflow is not modeled";
        return 0;
    }
    /* Conservative observation boundary, not a hardware latency. */
    cpu->fifo[cpu->fifo_count].value = value;
    cpu->fifo[cpu->fifo_count].delay = 9;
    cpu->fifo_count++;
    return 1;
}

static void
exec_out(ct1748_exec_t *cpu, uint16_t value)
{
    cpu->output = (uint8_t)(value & 0xffu);
    cpu->has_output = 1;
}

static void
exec_load_multiplier(ct1748_exec_t *cpu, int which_m, int has_value, uint16_t value, int measured_replacement)
{
    if (cpu->has_return_pc) {
        if ((cpu->mul_control_known & 1u) == 0u)
            has_value = 0;
        else if ((cpu->mul_control & 1u) == 0u)
            return;
    }
    if (!measured_replacement || !has_value || cpu->has_return_pc ||
        !cpu->has_bsc_reg || cpu->bsc_reg != 0)
        cpu->mul_pipeline_ready = 0;
    if (which_m) {
        cpu->has_m = has_value;
        cpu->m = has_value ? value : 0;
    } else {
        cpu->has_n = has_value;
        cpu->n = has_value ? value : 0;
    }
    cpu->mul_delay = 9;
}

static int
exec_product(ct1748_exec_t *cpu, uint32_t word, uint32_t *out, const char **reason)
{
    int32_t m, n;
    int64_t value;
    uint16_t m_word = cpu->m, n_word = cpu->n;

    if (!cpu->has_m || !cpu->has_n || cpu->mul_control_known != 0x3fu) {
        *reason = "uninitialized multiplier input/control fields";
        return 0;
    }
    if ((cpu->mul_control & 0x24u) != 0u) {
        *reason = "unmeasured multiplier control combination";
        return 0;
    }
    if (cpu->mul_delay != 0u) {
        if (!cpu->mul_pipeline_ready || !cpu->mul_history[1].valid || cpu->has_return_pc ||
            !cpu->has_bsc_reg || cpu->bsc_reg != 0 ||
            (word != 0x04a90000u && word != 0x74a90000u)) {
            *reason = "multiplier pipeline separation is outside measured scope";
            return 0;
        }
        m_word = cpu->mul_history[1].m;
        n_word = cpu->mul_history[1].n;
    }
    if (!cpu->has_bsc_reg) {
        *reason = "uninitialized shift control";
        return 0;
    }
    /* Measured settled product transfers preserve BSC without applying it. */
    m = (int32_t)m_word;
    n = (int32_t)n_word;
    if ((cpu->mul_control & 0x10u) && (m_word & 0x8000u))
        m -= 65536;
    if ((cpu->mul_control & 0x08u) && (n_word & 0x8000u))
        n -= 65536;
    value = (int64_t)m * (int64_t)n;
    if ((cpu->mul_control & 0x02u) != 0u)
        value += 0x4000;
    if ((cpu->mul_control & 0x18u) == 0x18u) {
        value *= 2;
        if (value > 0x7fffffff)
            value = 0x7fffffff;
    }
    *out = (uint32_t)(uint64_t)value;
    return 1;
}

static int
exec_alu(ct1748_exec_t *cpu, unsigned code, uint16_t left, uint16_t right, int feedback,
         int *has_result, uint16_t *result)
{
    ct1748_alu_state_t st;
    int ok;

    st.ccr = cpu->ccr;
    st.ccr_known = cpu->ccr_known;
    st.d = cpu->has_d ? cpu->d : 0;
    st.bsc = (cpu->has_bsc_reg && cpu->bsc_reg >= 0) ? cpu->bsc_reg : -1;
    st.sat = cpu->sat;
    *has_result = 0;
    *result = 0;
    cpu->has_alu_full = 0;
    if (code == 1u)
        cpu->has_alu_full = ct1748_alu_add_accumulator(&st, left,
            feedback ? cpu->a_full : (uint32_t)right << 16, feedback, &cpu->alu_full);
    if (cpu->has_alu_full) {
        *result = st.d;
        *has_result = 1;
        ok = 1;
    } else if (feedback) {
        return 0;
    } else {
        ok = ct1748_alu_execute(&st, code, left, right, result, has_result);
        if (ok && *has_result && (code == 19u || code == 21u)) {
            cpu->alu_full = (uint32_t)*result << 16;
            cpu->has_alu_full = 1;
        }
    }
    if (!ok) {
        /* The ALU module leaves state untouched on rejection. */
        return 0;
    }
    cpu->ccr = st.ccr;
    cpu->ccr_known = st.ccr_known;
    if (*has_result) {
        cpu->d = st.d;
        cpu->has_d = 1;
    }
    return 1;
}

static int
exec_transfer_product(ct1748_exec_t *cpu, uint32_t word, uint16_t *out, const char **reason)
{
    uint32_t value;
    uint16_t result;
    int has_result;

    if (!exec_product(cpu, word, &value, reason))
        return 0;
    if (!exec_alu(cpu, 20u, (uint16_t)(value >> 16), 0u, 0, &has_result, &result)) {
        *reason = "unimplemented ALU code";
        return 0;
    }
    /* Like measured ADDS/SUBS, Z sees intermediate low bits. */
    cpu->ccr = (uint16_t)((cpu->ccr & (uint16_t)~0x0800u) | (value == 0u ? 0x0800u : 0u));
    *out = result;
    return 1;
}

static int
exec_legacy_status(const ct1748_exec_t *cpu, uint16_t *out, const char **reason)
{
    unsigned i;
    if ((cpu->ccr_known & 0xff80u) != 0xff80u) {
        *reason = "uninitialized status flags";
        return 0;
    }
    for (i = 0; i < cpu->fifo_count; i++) {
        if (cpu->fifo[i].delay != 0u) {
            *reason = "FIFO status pipeline is outside measured scope";
            return 0;
        }
    }
    *out = (uint16_t)(cpu->ccr | (cpu->fifo_count == 0u ? 0x40u : 0u) |
                      (cpu->sat ? 0x20u : 0u) | 8u | (cpu->irq_enabled ? 1u : 0u));
    return 1;
}

/* --- instruction step -------------------------------------------------- */

static int
exec_measured_pending_return(const ct1748_exec_t *cpu, unsigned pc, unsigned vector, int allow_immediate)
{
    unsigned nops = 0;
    uint32_t masked_source = vector == 4u ? 0x688e40ffu : 0x688e80ffu;

    if (!cpu->has_irq_vector || cpu->irq_vector != vector)
        return 0;
    if (pc < cpu->code_words && cpu->code[pc] == 0xa8080000u)
        return allow_immediate;
    while (pc < cpu->code_words && cpu->code[pc] == 0u && nops < 256u) {
        pc++;
        nops++;
    }
    if (pc >= cpu->code_words ||
        (cpu->code[pc] != 0x04278000u && cpu->code[pc] != 0x04398000u))
        return 0;
    pc++;
    if (pc < cpu->code_words && cpu->code[pc] == 0x63808088u) {
        pc++;
        if (pc < cpu->code_words &&
            (cpu->code[pc] == 0xeb620000u || cpu->code[pc] == 0x688ec0ffu ||
             cpu->code[pc] == masked_source))
            pc++;
    }
    return pc < cpu->code_words && cpu->code[pc] == 0xa8080000u;
}

static int
exec_step(ct1748_exec_t *cpu)
{
    uint32_t word;
    unsigned next_pc;
    unsigned i;
    const char *reason = NULL;

    for (i = 0; i < cpu->fifo_count; i++) {
        if (cpu->fifo[i].delay > 0u)
            cpu->fifo[i].delay--;
    }
    if (cpu->mul_delay > 0u)
        cpu->mul_delay--;

    if (cpu->pc >= cpu->code_words)
        FAIL("outside uploaded code");
    word = cpu->code[cpu->pc];
    next_pc = cpu->pc + 1u;

    /* Retain the sampled operand pair from before the preceding instruction.
     * Initial/control loads still require the conservative eight separators. */
    cpu->mul_history[1] = cpu->mul_history[0];
    if (cpu->mul_delay == 0u && cpu->has_m && cpu->has_n &&
        cpu->mul_control_known == 0x3fu && (cpu->mul_control & 0x24u) == 0u)
        cpu->mul_pipeline_ready = 1;
    if (cpu->has_return_pc || (cpu->mul_delay != 0u &&
        word != 0x04000000u && word != 0x04000800u &&
        (word >> 16) != 0x742bu && word != 0x04a90000u && word != 0x74a90000u))
        cpu->mul_pipeline_ready = 0;
    cpu->mul_history[0].m = cpu->m;
    cpu->mul_history[0].n = cpu->n;
    cpu->mul_history[0].valid = cpu->mul_pipeline_ready && cpu->has_m && cpu->has_n &&
                                cpu->has_bsc_reg && cpu->bsc_reg == 0;

    if ((word >> 30) == 3u) {
        unsigned jdst = (word >> 27) & 7u;
        unsigned kdst = (word >> 24) & 7u;
        unsigned mode = (word >> 22) & 3u;
        unsigned j = (word >> 12) & 0xffu;
        unsigned k = word & 0xfffu;

        if (mode != 0u && mode != 1u)
            FAIL("complex/double-precision mode");
        if ((word & (1u << 20)) != 0u)
            FAIL("ADOF mode");
        if (jdst == 0u && j == 0x36u && kdst == 5u) {
            cpu->e1 = (uint16_t)k;
            cpu->has_e1 = 1;
        } else if (jdst == 2u && kdst == 0u && j < 128u && k < 128u) {
            cpu->y0 = j;
            cpu->has_y0 = 1;
            cpu->x0 = k;
            cpu->has_x0 = 1;
        } else if (jdst == 7u && kdst == 0u && j == 0u && k < 128u) {
            cpu->x0 = k;
            cpu->has_x0 = 1;
        } else if (jdst == 6u && kdst == 3u && j == 0u && k == 0u) {
            cpu->fifo_count = 0;
        } else if (jdst == 5u && kdst == 3u && k == 0u &&
                   (j == 0x20u || j == 0x30u)) {
            if (j == 0x30u) {
                if (cpu->masked_command || (cpu->masked_read && (cpu->irq_mask & 0x80u) != 0u))
                    FAIL("pending-event unmasking is not modeled");
            } else if (cpu->masked_command &&
                       (cpu->command_tail_steps < 2u || cpu->pc < 2u ||
                        !exec_measured_pending_return(cpu, cpu->pc - 2u, 5u, 0))) {
                FAIL("pending-command disable outside measured vector-5 return sequence");
            }
            cpu->irq_enabled = (j == 0x30u);
        } else {
            FAIL("unimplemented initialization target");
        }
        cpu->sat = (word & (1u << 21)) != 0u ? 1 : 0;
    } else if ((word >> 27) == 14u) {
        unsigned source = (word >> 24) & 7u;
        unsigned code = (word >> 17) & 31u;
        uint16_t left = 0, result = 0;
        int has_result = 0;

        if ((word & 0x00400000u) != 0u) {
            if (word != 0x74430000u)
                FAIL("accumulator ALU input selection");
            if (!cpu->has_a_full)
                FAIL("uninitialized or unmeasured accumulator precision");
        }
        if ((word & 0x00800000u) != 0u) {
            if (code != 20u)
                FAIL("unimplemented product ALU operation");
            if (cpu->has_bsc_reg && cpu->bsc_reg != 0 && word != 0x74a90000u)
                FAIL("unmeasured BSC product-transfer fields");
            if (!exec_transfer_product(cpu, word, &result, &reason))
                FAIL(reason);
            has_result = 1;
        } else {
            if (code != 19u && code != 21u && code != 28u) {
                if (!exec_left(cpu, source, &left, &reason))
                    FAIL(reason);
            }
            if (!exec_alu(cpu, code, left, (uint16_t)(word & 0xffffu),
                          (word & 0x00400000u) != 0u, &has_result, &result)) {
                if ((code == 1u || code == 29u) && !cpu->has_bsc_reg)
                    FAIL("uninitialized shift control");
                if ((word & 0x00400000u) != 0u)
                    FAIL("accumulator feedback range is outside measured scope");
                FAIL("unimplemented ALU code");
            }
        }
        if (has_result) {
            if ((word & (1u << 16)) != 0u) {
                cpu->a = result;
                cpu->has_a = 1;
                cpu->a_full = cpu->alu_full;
                cpu->has_a_full = cpu->has_alu_full;
            } else {
                if (!exec_push_fifo(cpu, result, &reason))
                    FAIL(reason);
            }
        }
        /* Measured OPIM forms clock both multiplier inputs. */
        if (source == 4u && (word & 0x00c00000u) == 0u) {
            int measured_replacement = (word >> 16) == 0x742bu;
            exec_load_multiplier(cpu, 1, cpu->has_t, cpu->t, measured_replacement);
            exec_load_multiplier(cpu, 0, 1, (uint16_t)(word & 0xffffu), measured_replacement);
        } else {
            cpu->has_m = 0;
            cpu->has_n = 0;
            cpu->mul_pipeline_ready = 0;
        }
    } else if (word == 0x04a90000u) {
        uint16_t result;
        if (!exec_transfer_product(cpu, word, &result, &reason))
            FAIL(reason);
        cpu->a = result;
        cpu->has_a = 1;
        cpu->has_a_full = 0;
    } else if ((word >> 30) == 0u) {
        unsigned code = (word >> 17) & 31u;
        unsigned source = (word >> 24) & 7u;
        unsigned rsrc = (word >> 27) & 3u;
        int ldm, ldn;
        unsigned zdst, zsource;
        int zt;
        uint16_t zvalue = 0, left = 0, right = 0, result = 0;
        int has_result = 0;
        int needs_left, read_x, read_y;
        unsigned dest;

        if ((word & 0x00c00000u) != 0u || (word & 0x00000300u) != 0u)
            FAIL("unimplemented ALU input or pointer update");
        ldm = (word & 0x800u) != 0u;
        ldn = (word & 0x400u) != 0u;
        if (rsrc != 0u && (rsrc != 2u || code != 0u || ldm || ldn))
            FAIL("unimplemented right-bus selection");
        zdst = (word >> 1) & 7u;
        zt = (word & 1u) != 0u;
        zsource = (word >> 12) & 7u;
        if (zdst != 0u || zt) {
            if (!exec_z(cpu, zsource, &zvalue, &reason))
                FAIL(reason);
        }
        needs_left = ldm || (word & (1u << 29)) != 0u ||
                     (code != 0u && code != 19u && code != 28u);
        if (needs_left) {
            if (!exec_left(cpu, source, &left, &reason))
                FAIL(reason);
        }
        read_x = (needs_left && source == 0u) || ldn;
        read_y = needs_left && source == 2u;
        if (ldn) {
            if (!read_ram(cpu->xram, cpu->xram_valid, cpu->has_x0, cpu->x0, XRAM_SIZE, &right, &reason))
                FAIL(reason);
        }
        if ((read_x && zdst == 6u) || (read_y && (zdst == 2u || zdst == 3u)))
            FAIL("simultaneous read/write of the same RAM is not modeled");
        if (code != 0u && code != 9u && code != 19u && code != 20u &&
            code != 26u && code != 28u)
            FAIL("unimplemented indirect ALU operation");
        if (!exec_alu(cpu, code, left, 0u, 0, &has_result, &result))
            FAIL("unimplemented ALU code");
        if (has_result) {
            dest = (word >> 15) & 3u;
            if (dest == 2u) {
                cpu->a = result;
                cpu->has_a = 1;
                cpu->a_full = cpu->alu_full;
                cpu->has_a_full = cpu->has_alu_full;
            } else if (dest == 3u) {
                cpu->b = result;
                cpu->has_b = 1;
            } else if (dest != 0u) {
                FAIL("FIFO destination");
            }
        }
        if ((word & (1u << 29)) != 0u) {
            cpu->t = left;
            cpu->has_t = 1;
        }
        if (ldm)
            exec_load_multiplier(cpu, 1, 1, left, word == 0x04000800u);
        if (ldn)
            exec_load_multiplier(cpu, 0, 1, right, 0);
        else if (rsrc != 0u) {
            cpu->has_m = 0;
            cpu->has_n = 0;
            cpu->mul_pipeline_ready = 0;
        }
        if (zt) {
            cpu->t = zvalue;
            cpu->has_t = 1;
        }
        if (zdst != 0u) {
            if (zdst == 6u) {
                if (!write_ram(cpu->xram, cpu->xram_valid, cpu->has_x0, cpu->x0, XRAM_SIZE, zvalue, &reason))
                    FAIL(reason);
            } else if (zdst == 2u) {
                if (!write_ram(cpu->yram, cpu->yram_valid, cpu->has_y0, cpu->y0, YRAM_SIZE, zvalue, &reason))
                    FAIL(reason);
            } else if (zdst == 5u && cpu->has_e1 && cpu->e1 == 0x808u) {
                exec_out(cpu, zvalue);
            } else {
                FAIL("unimplemented indirect store");
            }
        }
        /* Pointer post-modification (code 1: +1, code 3: -1, 0: unchanged). */
        {
            unsigned xcode = (word >> 4) & 3u;
            unsigned ycode = (word >> 6) & 3u;
            int used_x = read_x || zdst == 6u;
            int used_y = read_y || zdst == 2u;
            if (xcode != 0u) {
                int value;
                if (xcode != 1u && xcode != 3u)
                    FAIL("unimplemented pointer modification");
                if (!used_x || !cpu->has_x0)
                    FAIL("unimplemented pointer modification");
                value = (int)cpu->x0 + (xcode == 1u ? 1 : -1);
                if (value < 0 || value >= (int)XRAM_SIZE)
                    FAIL("data RAM pointer boundary behavior is not modeled");
                cpu->x0 = (unsigned)value;
            }
            if (ycode != 0u) {
                int value;
                if (ycode != 1u && ycode != 3u)
                    FAIL("unimplemented pointer modification");
                if (!used_y || !cpu->has_y0)
                    FAIL("unimplemented pointer modification");
                value = (int)cpu->y0 + (ycode == 1u ? 1 : -1);
                if (value < 0 || value >= (int)YRAM_SIZE)
                    FAIL("data RAM pointer boundary behavior is not modeled");
                cpu->y0 = (unsigned)value;
            }
        }
    } else if ((word >> 29) == 2u) {
        unsigned source = (word >> 24) & 7u;
        unsigned code = (word >> 17) & 31u;
        unsigned address = (word >> 4) & 0xfffu;
        uint16_t left = 0, result = 0;
        int has_result = 0;

        if ((word & 0x18c0000fu) != 0u || code != 20u || (word & (1u << 16)) == 0u)
            FAIL("unimplemented direct calculation fields");
        if (source != 0u && source != 2u)
            FAIL("unimplemented direct calculation source");
        if (source == 0u) {
            if (!read_ram(cpu->xram, cpu->xram_valid, 1, address, XRAM_SIZE, &left, &reason))
                FAIL(reason);
        } else {
            if (!read_ram(cpu->yram, cpu->yram_valid, 1, address, YRAM_SIZE, &left, &reason))
                FAIL(reason);
        }
        if (!exec_alu(cpu, code, left, 0u, 0, &has_result, &result))
            FAIL("unimplemented ALU code");
        cpu->a = result;
        cpu->has_a = 1;
        cpu->a_full = cpu->alu_full;
        cpu->has_a_full = cpu->has_alu_full;
        /* OPDI multiplier-input behavior has not been measured. */
        cpu->has_m = 0;
        cpu->has_n = 0;
        cpu->mul_pipeline_ready = 0;
    } else if (word == 0x63400001u) {
        uint16_t value;
        if (!exec_legacy_status(cpu, &value, &reason))
            FAIL(reason);
        cpu->t = value;
        cpu->has_t = 1;
    } else if (word == 0x62820000u || word == 0x63020000u || word == 0x63820000u) {
        uint16_t value;
        int ok;
        if (word == 0x62820000u) {
            ok = cpu->has_a;
            value = cpu->a;
        } else if (word == 0x63020000u) {
            ok = cpu->has_d;
            value = cpu->d;
        } else {
            ok = cpu->has_b;
            value = cpu->b;
        }
        if (!ok)
            FAIL("uninitialized shift-control source");
        cpu->bsc_reg = (int)(value & 31u);
        cpu->has_bsc_reg = 1;
    } else if (word == 0x64c00001u) {
        if (!cpu->has_bsc_reg)
            FAIL("uninitialized shift-control readback");
        cpu->t = (uint16_t)(0xffe0u | (uint16_t)(cpu->bsc_reg & 31));
        cpu->has_t = 1;
    } else if ((word >> 26) == 24u) {
        unsigned source = (word >> 22) & 15u;
        unsigned address = (word >> 4) & 0xfffu;
        unsigned dest = (word >> 1) & 7u;
        uint16_t value = 0;

        if ((word & 0x003f0000u) != 0u || (word & 1u) != 0u)
            FAIL("extended transfer fields");
        if (source != 0u && source != 10u && source != 12u && source != 14u)
            FAIL("unimplemented direct transfer");
        if (source == 0u) {
            if (dest != 6u || !cpu->has_x0 || cpu->x0 >= 128u)
                FAIL("unmeasured X0 readback fields/range");
            value = (uint16_t)(0xff00u | (uint16_t)cpu->x0);
        } else if (source == 10u) {
            if (!cpu->has_a)
                FAIL("uninitialized direct-transfer source");
            value = cpu->a;
        } else if (source == 12u) {
            if (!cpu->has_d)
                FAIL("uninitialized direct-transfer source");
            value = cpu->d;
        } else {
            if (!cpu->has_b)
                FAIL("uninitialized direct-transfer source");
            value = cpu->b;
        }
        if (dest == 6u) {
            if (!write_ram(cpu->xram, cpu->xram_valid, 1, address, XRAM_SIZE, value, &reason))
                FAIL(reason);
        } else if (dest == 2u) {
            if (!write_ram(cpu->yram, cpu->yram_valid, 1, address, YRAM_SIZE, value, &reason))
                FAIL(reason);
        } else if (dest == 4u && address == 0x808u) {
            exec_out(cpu, value);
        } else {
            FAIL("unimplemented direct transfer destination");
        }
    } else if ((word >> 16) == 0x6821u) {
        uint8_t mask = (uint8_t)(word & 0xffu);
        uint8_t value = (uint8_t)((word >> 8) & 0xffu);
        if ((mask & 0x3fu) != 0u) {
            uint8_t field = (uint8_t)(mask & 0x3fu);
            cpu->mul_control = (uint8_t)((cpu->mul_control & (uint8_t)~field) | (value & field));
            cpu->mul_control_known |= field;
            if ((mask & 0x1au) != 0u) {
                cpu->mul_delay = 9;
                cpu->mul_pipeline_ready = 0;
            }
        }
        if ((mask & 0x40u) != 0u)
            cpu->fifo_count = 0;
        if ((mask & 0x80u) != 0u)
            cpu->sat = (value & 0x80u) != 0u ? 1 : 0;
    } else if ((word >> 16) == 0x688eu) {
        uint8_t mask, value;
        uint8_t updated;
        if (cpu->masked_command) {
            int measured_mask = cpu->has_irq_vector && cpu->irq_vector == 5u && word == 0x688ec0ffu;
            if (word == 0x688e80ffu && cpu->pc >= 2u && cpu->command_tail_steps >= 2u)
                measured_mask = exec_measured_pending_return(cpu, cpu->pc - 2u, 5u, 0);
            if (!measured_mask)
                FAIL("pending-command mask write outside measured vector-5 sequence");
        }
        mask = (uint8_t)(word & 0xffu);
        value = (uint8_t)((word >> 8) & 0xffu);
        updated = (uint8_t)((cpu->irq_mask & (uint8_t)~mask) | (value & mask));
        cpu->irq_mask = updated;
        cpu->irq_mask_known |= mask;
        cpu->irq_enabled = 0;
    } else if (word == 0x68830000u) {
        if (cpu->masked_command && (cpu->irq_mask & 0x40u) != 0u) {
            if (!exec_measured_pending_return(cpu, next_pc, 5u, 1))
                FAIL("pending-command enable outside measured vector-5 return sequence");
        }
        if (cpu->masked_read && (cpu->irq_mask & 0x80u) != 0u) {
            if (!exec_measured_pending_return(cpu, next_pc, 4u, 1))
                FAIL("pending-read enable outside measured vector-4 return sequence");
        }
        cpu->irq_enabled = 1;
    } else if (word == 0xa8080000u) {
        if (!cpu->has_return_pc)
            FAIL("RTI without a supported mailbox exchange");
        /* Settle one measured event while retaining the foreground return address. */
        if (cpu->masked_command && cpu->irq_enabled && (cpu->irq_mask & 0x40u) != 0u) {
            cpu->masked_command = 0;
            cpu->irq_vector = 4;
            next_pc = 4;
        } else if (cpu->masked_read && cpu->irq_enabled && (cpu->irq_mask & 0x80u) != 0u) {
            cpu->masked_read = 0;
            cpu->irq_vector = 5;
            next_pc = 5;
        } else {
            next_pc = cpu->return_pc;
            cpu->has_return_pc = 0;
            cpu->has_irq_vector = 0;
        }
    } else if ((word >> 29) == 4u) {
        unsigned condition, truth;
        int test;
        if ((word & 0x1040003fu) != 0u)
            FAIL("return/stack/pointer branch fields");
        condition = (word >> 23) & 15u;
        truth = (word >> 27) & 1u;
        if (condition == 0u) {
            test = 1;
        } else if (condition == 5u) {
            if ((cpu->ccr_known & 0x8000u) == 0u)
                FAIL("uninitialized SR flag");
            test = (cpu->ccr & 0x8000u) != 0u;
        } else if (condition == 8u) {
            if ((cpu->ccr_known & 0x0800u) == 0u)
                FAIL("uninitialized Z flag");
            test = (cpu->ccr & 0x0800u) != 0u;
        } else {
            FAIL("unimplemented branch condition");
        }
        if (test == (truth != 0u)) {
            next_pc = (word >> 6) & 0xffffu;
            if (next_pc == cpu->pc)
                return 0; /* taken-in-place branch: pc unchanged */
        }
    } else {
        FAIL("unassigned/extended instruction");
    }

    /* The marker and output must have executed consecutively before a return control. */
    if (cpu->masked_command && cpu->has_irq_vector && cpu->irq_vector == 5u &&
        word != 0xa8080000u && next_pc == cpu->pc + 1u) {
        if (cpu->command_tail_steps < 2u)
            cpu->command_tail_steps++;
    } else {
        cpu->command_tail_steps = 0;
    }
    cpu->pc = next_pc;
    return 1;
}

/* --- stability hash set ------------------------------------------------- */

static uint64_t
mix64(uint64_t x)
{
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33;
    return x;
}

typedef struct {
    uint64_t hash;
    size_t   index_plus_one;
} seen_slot_t;

#define STATE_WORDS (1u + 12u + 3u + 5u + XRAM_SIZE + YRAM_SIZE + 1u + FIFO_DEPTH * 2u + 12u)

/* Serialize the same state fields that the Python evaluator uses for its
 * stability check. Unknown values have a distinct representation, and stale
 * FIFO slots are omitted. The array contains no padding bytes. */
static void
exec_state_snapshot(const ct1748_exec_t *cpu, uint32_t state[STATE_WORDS])
{
    size_t index = 0;
    unsigned i;

    state[index++] = cpu->pc;
    state[index++] = cpu->has_a ? cpu->a : UINT32_MAX;
    state[index++] = (uint32_t)cpu->has_a_full;
    state[index++] = cpu->has_a_full ? cpu->a_full : 0u;
    state[index++] = cpu->has_b ? cpu->b : UINT32_MAX;
    state[index++] = cpu->has_d ? cpu->d : UINT32_MAX;
    state[index++] = cpu->has_t ? cpu->t : UINT32_MAX;
    state[index++] = cpu->has_e1 ? cpu->e1 : UINT32_MAX;
    state[index++] = cpu->has_bsc_reg ? (uint32_t)cpu->bsc_reg : UINT32_MAX;
    state[index++] = cpu->has_x0 ? cpu->x0 : UINT32_MAX;
    state[index++] = cpu->has_y0 ? cpu->y0 : UINT32_MAX;
    state[index++] = cpu->has_m ? cpu->m : UINT32_MAX;
    state[index++] = cpu->has_n ? cpu->n : UINT32_MAX;
    state[index++] = cpu->mul_control;
    state[index++] = cpu->mul_control_known;
    state[index++] = cpu->mul_delay;
    state[index++] = (uint32_t)cpu->mul_pipeline_ready;
    for (i = 0; i < 2u; i++) {
        state[index++] = cpu->mul_history[i].valid ? cpu->mul_history[i].m : UINT32_MAX;
        state[index++] = cpu->mul_history[i].valid ? cpu->mul_history[i].n : UINT32_MAX;
    }
    for (i = 0; i < XRAM_SIZE; i++)
        state[index++] = cpu->xram_valid[i] ? cpu->xram[i] : UINT32_MAX;
    for (i = 0; i < YRAM_SIZE; i++)
        state[index++] = cpu->yram_valid[i] ? cpu->yram[i] : UINT32_MAX;
    state[index++] = cpu->fifo_count;
    for (i = 0; i < FIFO_DEPTH; i++) {
        state[index++] = i < cpu->fifo_count ? cpu->fifo[i].value : 0u;
        state[index++] = i < cpu->fifo_count ? cpu->fifo[i].delay : 0u;
    }
    state[index++] = (uint32_t)cpu->sat;
    state[index++] = cpu->ccr;
    state[index++] = cpu->ccr_known;
    state[index++] = cpu->has_output ? cpu->output : UINT32_MAX;
    state[index++] = cpu->irq_mask;
    state[index++] = cpu->irq_mask_known;
    state[index++] = (uint32_t)cpu->irq_enabled;
    state[index++] = cpu->has_return_pc ? cpu->return_pc : UINT32_MAX;
    state[index++] = cpu->has_irq_vector ? cpu->irq_vector : UINT32_MAX;
    state[index++] = (uint32_t)cpu->masked_command;
    state[index++] = (uint32_t)cpu->masked_read;
    state[index++] = cpu->command_tail_steps;
}

static uint64_t
exec_state_hash(const uint32_t state[STATE_WORDS])
{
    uint64_t hash = 0x9e3779b97f4a7c15ULL;
    size_t i;

    for (i = 0; i < STATE_WORDS; i++)
        hash = mix64(hash ^ state[i]);
    return hash;
}

static int
exec_interrupts_supported(ct1748_exec_t *cpu)
{
    if (cpu->irq_enabled && cpu->irq_mask_known != 255u) {
        exec_set_error(cpu, cpu->pc, "uninitialized interrupt-enable fields");
        return 0;
    }
    if (cpu->irq_enabled && (cpu->irq_mask & (uint8_t)~(0xc0u | cpu->inactive_sources)) != 0u) {
        exec_set_error(cpu, cpu->pc, "enabled peripheral/external interrupt source is not modeled");
        return 0;
    }
    if (cpu->irq_enabled && (cpu->mul_control & cpu->mul_control_known & 0x24u) != 0u) {
        exec_set_error(cpu, cpu->pc, "extended interrupt control fields are outside measured subset");
        return 0;
    }
    return 1;
}

/* Run loop.  Returns 0 on stability, 1 on failure with cpu->error set. */
static int
exec_run_internal(ct1748_exec_t *cpu, unsigned limit)
{
    seen_slot_t *table;
    uint32_t *states;
    uint32_t snapshot[STATE_WORDS];
    size_t mask, used = 0, state_capacity;
    size_t capacity;
    unsigned count;
    int status = 0;

    if (limit == 0u) {
        exec_set_error(cpu, cpu->pc, "instruction limit exceeded");
        return 1;
    }
    capacity = 64u;
    table = (seen_slot_t *)calloc(capacity, sizeof(*table));
    if (table == NULL) {
        exec_set_error(cpu, cpu->pc, "out of memory tracking execution state");
        return 1;
    }
    state_capacity = limit < 64u ? (size_t)limit : 64u;
    states = (uint32_t *)malloc(state_capacity * sizeof(snapshot));
    if (states == NULL) {
        free(table);
        exec_set_error(cpu, cpu->pc, "out of memory tracking execution state");
        return 1;
    }
    mask = capacity - 1u;

    for (count = 0; count < limit; count++) {
        uint64_t hash;
        size_t slot;
        int repeated = 0;

        if (!exec_interrupts_supported(cpu)) {
            status = 1;
            break;
        }
        exec_state_snapshot(cpu, snapshot);
        hash = exec_state_hash(snapshot);
        slot = (size_t)hash & mask;
        for (;;) {
            if (table[slot].index_plus_one == 0u)
                break;
            if (table[slot].hash == hash &&
                memcmp(snapshot, states + (table[slot].index_plus_one - 1u) * STATE_WORDS,
                       sizeof(snapshot)) == 0) {
                repeated = 1;
                break;
            }
            slot = (slot + 1u) & mask;
        }
        if (repeated) {
            if (cpu->has_return_pc) {
                exec_set_error(cpu, cpu->pc, "repeating state inside an interrupt handler");
                status = 1;
            }
            break;
        }
        if (used == capacity / 2u) {
            size_t new_capacity, old_slot;
            seen_slot_t *grown_table;

            if (capacity > SIZE_MAX / 2u || capacity * 2u > SIZE_MAX / sizeof(*table)) {
                exec_set_error(cpu, cpu->pc, "instruction limit exceeds addressable memory");
                status = 1;
                break;
            }
            new_capacity = capacity * 2u;
            grown_table = (seen_slot_t *)calloc(new_capacity, sizeof(*grown_table));
            if (grown_table == NULL) {
                exec_set_error(cpu, cpu->pc, "out of memory tracking execution state");
                status = 1;
                break;
            }
            for (old_slot = 0; old_slot < capacity; old_slot++) {
                size_t new_slot;
                if (table[old_slot].index_plus_one == 0u)
                    continue;
                new_slot = (size_t)table[old_slot].hash & (new_capacity - 1u);
                while (grown_table[new_slot].index_plus_one != 0u)
                    new_slot = (new_slot + 1u) & (new_capacity - 1u);
                grown_table[new_slot] = table[old_slot];
            }
            free(table);
            table = grown_table;
            capacity = new_capacity;
            mask = capacity - 1u;
            slot = (size_t)hash & mask;
            while (table[slot].index_plus_one != 0u)
                slot = (slot + 1u) & mask;
        }
        if (used == state_capacity) {
            size_t new_capacity = state_capacity > (size_t)limit / 2u ? (size_t)limit : state_capacity * 2u;
            uint32_t *grown;
            if (new_capacity > SIZE_MAX / sizeof(snapshot)) {
                exec_set_error(cpu, cpu->pc, "instruction limit exceeds addressable memory");
                status = 1;
                break;
            }
            grown = (uint32_t *)realloc(states, new_capacity * sizeof(snapshot));
            if (grown == NULL) {
                exec_set_error(cpu, cpu->pc, "out of memory tracking execution state");
                status = 1;
                break;
            }
            states = grown;
            state_capacity = new_capacity;
        }
        memcpy(states + used * STATE_WORDS, snapshot, sizeof(snapshot));
        table[slot].hash = hash;
        table[slot].index_plus_one = used + 1u;
        used++;
        if (!exec_step(cpu)) {
            if (cpu->failed) {
                status = 1;
                break;
            }
            /* Taken-in-place branch: stable without advancing. */
            if (cpu->has_return_pc) {
                exec_set_error(cpu, cpu->pc, "stable branch inside an interrupt handler");
                status = 1;
            }
            break;
        }
    }
    if (status == 0 && count == limit && cpu->failed == 0) {
        /* Exhausted the budget without observing stability. */
        exec_set_error(cpu, cpu->pc, "instruction limit exceeded");
        status = 1;
    }
    free(states);
    free(table);
    return status;
}

/* --- public API -------------------------------------------------------- */

static ct1748_exec_t *
as_cpu(void *exec)
{
    return (ct1748_exec_t *)exec;
}

void *
ct1748_exec_create(const uint32_t *words, size_t count, uint8_t data,
                   uint8_t command, uint8_t inactive_sources)
{
    ct1748_exec_t *cpu;
    size_t i;

    if (words == NULL || count == 0u || count > UINT_MAX || count > SIZE_MAX / sizeof(uint32_t))
        return NULL;
    cpu = (ct1748_exec_t *)calloc(1, sizeof(*cpu));
    if (cpu == NULL)
        return NULL;
    cpu->code = (uint32_t *)malloc(count * sizeof(uint32_t));
    if (cpu->code == NULL) {
        free(cpu);
        return NULL;
    }
    cpu->code_words = count;
    /* Accept the decoded host-order words; never byte-swap. */
    for (i = 0; i < count; i++)
        cpu->code[i] = words[i];
    cpu->data = data;
    cpu->command = command;
    cpu->inactive_sources = inactive_sources;
    return cpu;
}

static uint8_t
exec_unwire_byte(uint8_t value)
{
    static const unsigned sources[8] = {5u, 4u, 7u, 6u, 1u, 0u, 3u, 2u};
    uint8_t decoded = 0;

    for (unsigned bit = 0u; bit < 8u; bit++)
        decoded |= (uint8_t)(((value >> sources[bit]) & 1u) << bit);
    return decoded;
}

void *
ct1748_exec_create_encoded(const uint8_t *code, size_t bytes, uint8_t data,
                           uint8_t command, uint8_t inactive_sources)
{
    uint32_t words[512] = {0};

    if (code == NULL || bytes < 4u || bytes > 2048u || (bytes & 3u) != 0u)
        return NULL;
    for (size_t i = 0u; i < bytes; i++)
        words[i / 4u] |= (uint32_t)exec_unwire_byte(code[i]) << ((i % 4u) * 8u);
    return ct1748_exec_create(words, bytes / 4u, data, command, inactive_sources);
}

void
ct1748_exec_destroy(void *exec)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    if (cpu == NULL)
        return;
    free(cpu->code);
    cpu->code = NULL;
    free(cpu);
}

int
ct1748_exec_run(void *exec, unsigned limit)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    if (cpu == NULL)
        return 1;
    if (cpu->failed)
        return 1;
    return exec_run_internal(cpu, limit);
}

int
ct1748_exec_advance(void *exec, unsigned budget, unsigned *executed)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    int advanced;

    if (executed == NULL)
        return 1;
    *executed = 0u;
    if (cpu == NULL || cpu->failed)
        return 1;
    while (*executed < budget) {
        if (!exec_interrupts_supported(cpu))
            return 1;
        advanced = exec_step(cpu);
        if (cpu->failed)
            return 1;
        if (!advanced && cpu->has_return_pc) {
            exec_set_error(cpu, cpu->pc, "stable branch inside an interrupt handler");
            return 1;
        }
        (*executed)++;
        if (!advanced)
            break;
    }
    return 0;
}

int
ct1748_exec_begin_host_exchange(void *exec, uint8_t data, uint8_t command)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    if (cpu == NULL)
        return 1;
    if (cpu->failed)
        return 1;
    if (cpu->has_return_pc) {
        exec_set_error(cpu, cpu->pc, "nested host exchange");
        return 1;
    }
    cpu->data = data;
    cpu->command = command;
    if (cpu->irq_enabled && (cpu->irq_mask & 0x40u) != 0u) {
        cpu->return_pc = cpu->pc;
        cpu->has_return_pc = 1;
        cpu->irq_vector = 4;
        cpu->has_irq_vector = 1;
        cpu->pc = 4;
    } else {
        cpu->masked_command = 1;
    }
    return 0;
}

int
ct1748_exec_begin_host_read(void *exec, uint8_t *value)
{
    ct1748_exec_t *cpu = as_cpu(exec);

    if (cpu == NULL || value == NULL)
        return 1;
    if (cpu->failed)
        return 1;
    if (cpu->has_return_pc) {
        exec_set_error(cpu, cpu->pc, "nested host read");
        return 1;
    }
    if (!cpu->has_output) {
        exec_set_error(cpu, cpu->pc, "uninitialized output latch");
        return 1;
    }
    *value = cpu->output;
    if (cpu->irq_enabled && (cpu->irq_mask & 0x80u) != 0u) {
        cpu->return_pc = cpu->pc;
        cpu->has_return_pc = 1;
        cpu->irq_vector = 5;
        cpu->has_irq_vector = 1;
        cpu->pc = 5;
    } else {
        cpu->masked_read = 1;
    }
    return 0;
}

int
ct1748_exec_handler_active(void *exec, int *active)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    if (cpu == NULL || active == NULL || cpu->failed)
        return 1;
    *active = cpu->has_return_pc;
    return 0;
}

int
ct1748_exec_host_exchange(void *exec, uint8_t data, uint8_t command, unsigned limit)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    if (ct1748_exec_begin_host_exchange(exec, data, command) != 0)
        return 1;
    if (cpu->has_return_pc)
        return exec_run_internal(cpu, limit);
    return 0;
}

int
ct1748_exec_host_read(void *exec, uint8_t *value, unsigned limit)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    uint8_t old;

    if (value == NULL)
        return 1;
    if (ct1748_exec_begin_host_read(exec, &old) != 0)
        return 1;
    if (cpu->has_return_pc && exec_run_internal(cpu, limit) != 0)
        return 1;
    *value = old;
    return 0;
}

int
ct1748_exec_peek_output(void *exec, uint8_t *value)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    if (cpu == NULL || value == NULL)
        return 1;
    if (cpu->failed)
        return 1;
    if (!cpu->has_output) {
        exec_set_error(cpu, cpu->pc, "uninitialized output latch");
        return 1;
    }
    *value = cpu->output;
    return 0;
}

void
ct1748_exec_set_data(void *exec, uint8_t data)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    if (cpu == NULL)
        return;
    cpu->data = data;
}

const char *
ct1748_exec_error(void *exec)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    if (cpu == NULL)
        return "invalid executor handle";
    return cpu->error;
}

unsigned
ct1748_exec_pc(void *exec)
{
    ct1748_exec_t *cpu = as_cpu(exec);
    if (cpu == NULL)
        return 0u;
    return cpu->pc;
}
