/*Registers :

  alphaMode
  fbzMode & 0x1f3fff
  fbzColorPath
*/

#ifndef VIDEO_VOODOO_CODEGEN_X86_64_H
#define VIDEO_VOODOO_CODEGEN_X86_64_H

#include <xmmintrin.h>

#define BLOCK_NUM  8
#define BLOCK_MASK (BLOCK_NUM - 1)
#define BLOCK_SIZE 8192

#define LOD_MASK   (LOD_TMIRROR_S | LOD_TMIRROR_T)

/* Suppress a false positive warning on gcc that causes excessive build log spam */
#if __GNUC__ >= 10
#    pragma GCC diagnostic ignored "-Wstringop-overflow"
#endif

typedef struct voodoo_x86_data_t {
    uint8_t  code_block[BLOCK_SIZE];
    int      xdir;
    uint32_t alphaMode;
    uint32_t fbzMode;
    uint32_t fogMode;
    uint32_t fbzColorPath;
    uint32_t textureMode[2];
    uint32_t tLOD[2];
    uint32_t trexInit1;
    int      is_tiled;
    uint32_t tDetail[2];
} voodoo_x86_data_t;

#if 0
static voodoo_x86_data_t voodoo_x86_data[2][BLOCK_NUM];
#endif

static int next_block_to_write[4] = { 0, 0 };

#define addbyte(val)                   \
    do {                               \
        code_block[block_pos++] = val; \
    } while (0)

#define addlong(val)                                \
    do {                                            \
        *(uint32_t *) &code_block[block_pos] = val; \
        block_pos += 4;                             \
    } while (0)

#define addquad(val)                                \
    do {                                            \
        *(uint64_t *) &code_block[block_pos] = val; \
        block_pos += 8;                             \
    } while (0)

/*The generated code reaches the constants and tables from R10, which holds the address of alookup.*/
#define VOODOO_CONST(name) ((uintptr_t) (name) - (uintptr_t) alookup)

#define VOODOO_OFFSETOF_ARRAY(type, field, index) \
    (offsetof(type, field[0]) + ((index) * sizeof(((type *) 0)->field[0])))

#define VOODOO_OFFSETOF_ARRAY_MEMBER(type, field, index, member) \
    (offsetof(type, field[0].member) + ((index) * sizeof(((type *) 0)->field[0])))

#if _WIN64
/* The callee-saved XMM registers the generated code uses. */
static const int voodoo_win64_xmm_saved[] = { 6, 7, 8, 9, 10, 11, 12 };
#endif
static __m128i xmm_01_w; // = 0x0001000100010001ull;
static __m128i xmm_ff_w; // = 0x00ff00ff00ff00ffull;
static __m128i xmm_ff_b; // = 0x00000000ffffffffull;

static __m128i  alookup[257];
static __m128i  aminuslookup[256];
static __m128i  bilinear_lookup[256 * 2];
static __m128i  xmm_00_ff_w[2];

/*The tables dither_rb and dither_rb2x2 hold (2 * c - (c >> 4) + (c >> 7) + d) >> 4, dither_g and dither_g2x2 hold
  (4 * c - (c >> 4) + (c >> 6) + d) >> 4, and only d depends on the position. The high half of c * 0x101 * the multiplier is
  the first and the third term together.*/
static __m128i xmm_dither_mul;  // = 512, 1024, 512, shifts to the left by 1 and 2
static __m128i xmm_dither_pack; // = 1, 1 << 5, 1 << 11
static __m128i xmm_div_255;     // = 0x8081, x / 255 = (x * 0x8081) >> 23 for x up to 255 * 255
static __m128i xmm_stw_round;   // = 1 << 13 for S and T, half a unit of what their first shift leaves
static __m128i xmm_w_depth;     // = 0x41f000, see codegen_w_depth()
static __m128i xmm_dither_d[2][4][4]; // d by [2x2][Y][X]

static uint32_t i_00_ff_w[2] = { 0, 0xff };

/*The bilinear filter needs the texel right of the sampled one. At the edge of the texture that one is not next to it
  in memory; the code for this rare case goes behind the pixel loop. So does the code for unusual depths.*/
typedef struct voodoo_x86_edge_t {
    int jump_pos;
    int return_pos;
} voodoo_x86_edge_t;

typedef struct voodoo_x86_fetch_edges_t {
    voodoo_x86_edge_t w_wide;
    voodoo_x86_edge_t w_small;
    voodoo_x86_edge_t other_w;
    voodoo_x86_edge_t s;
    voodoo_x86_edge_t t;
} voodoo_x86_fetch_edges_t;

/*The fetch computes 4 * S * (1 / W) + tex_round and shifts it down by the low byte of tex_shifts. That gives a quarter
  of a sixteenth of a texel, half a texel to the left and rounded like the interpreter. With the factor 4 bit 31 of S,
  where the interpreter cuts it off, is the sign bit of the register. The second byte is the shift from T to its row.*/
static void
voodoo_codegen_texture_levels(const voodoo_params_t *params, voodoo_state_t *state)
{
    for (int tmu = 0; tmu < 2; tmu++) {
        for (int c = 0; c <= LOD_MAX; c++) {
            const int tex_lod = params->tex_lod[tmu][c];

            state->tex_round[tmu][c]  = 4 * ((1LL << 29) - (8LL << (30 + tex_lod)));
            state->tex_shifts[tmu][c] = (30 + tex_lod) | ((8 - tex_lod) << 8);
        }
    }
}

/*Emits an SSE instruction with one of XMM8 to XMM15 and a field of state.*/
static inline int
codegen_xmm_state(uint8_t *code_block, int block_pos, int prefix, int opcode, int xmm, int offset)
{
    addbyte(prefix);
    addbyte(0x44);
    addbyte(0x0f);
    addbyte(opcode);
    addbyte(0x87 | ((xmm & 7) << 3));
    addlong(offset);

    return block_pos;
}

/*Emits the position in a tiled buffer from X in EAX, to EAX. Tiles are 128 bytes * 32 lines, so 64 pixels and in
  words 2048 apart. Uses EDX.*/
static inline int
codegen_x_tiled(uint8_t *code_block, int block_pos)
{
    addbyte(0x89); /*MOV EDX, EAX*/
    addbyte(0xc2);
    addbyte(0x83); /*AND EAX, 63*/
    addbyte(0xe0);
    addbyte(0x3f);
    addbyte(0xc1); /*SHR EDX, 6*/
    addbyte(0xea);
    addbyte(0x06);
    addbyte(0xc1); /*SHL EDX, 11*/
    addbyte(0xe2);
    addbyte(0x0b);
    addbyte(0x01); /*ADD EAX, EDX*/
    addbyte(0xd0);

    return block_pos;
}

/*Emits a jump to the edge if the register is below 0 or above max.*/
static inline int
codegen_range_check(uint8_t *code_block, int block_pos, int reg, int max, voodoo_x86_edge_t *edge)
{
    if (reg >= 8)
        addbyte(0x41);
    addbyte(0x81); /*CMP reg, max*/
    addbyte(0xf8 | (reg & 7));
    addlong(max);
    addbyte(0x0f); /*JA edge*/
    addbyte(0x87);
    edge->jump_pos = block_pos;
    addlong(0);
    edge->return_pos = block_pos;

    return block_pos;
}

/*Emits the clamp for such an edge. max has to be one less than a power of two.*/
static inline int
codegen_range_clamp_edge(uint8_t *code_block, int block_pos, int reg, int max, const voodoo_x86_edge_t *edge)
{
    const int rex = (reg >= 8);

    if (!edge->jump_pos)
        return block_pos;

    *(uint32_t *) &code_block[edge->jump_pos] = (block_pos - edge->jump_pos) - 4;
    if (rex)
        addbyte(0x41);
    addbyte(0xc1); /*SAR reg, 31*/
    addbyte(0xf8 | (reg & 7));
    addbyte(0x1f);
    if (rex)
        addbyte(0x41);
    addbyte(0xf7); /*NOT reg*/
    addbyte(0xd0 | (reg & 7));
    if (rex)
        addbyte(0x41);
    addbyte(0x81); /*AND reg, max*/
    addbyte(0xe0 | (reg & 7));
    addlong(max);
    addbyte(0xe9); /*JMP return_pos*/
    addlong(edge->return_pos - (block_pos + 4));

    return block_pos;
}

/*Emits EAX = the W for the fog without parameter clamping: 0 for -1, 255 for 256, else the low 8 bits. Only values
  outside 0 to 255 come here.*/
static inline int
codegen_fog_w_wrap_edge(uint8_t *code_block, int block_pos, const voodoo_x86_edge_t *edge)
{
    if (!edge->jump_pos)
        return block_pos;

    *(uint32_t *) &code_block[edge->jump_pos] = (block_pos - edge->jump_pos) - 4;
    addbyte(0x83); /*CMP EAX, -1*/
    addbyte(0xf8);
    addbyte(0xff);
    addbyte(0x1c); /*SBB AL, -1 : adds 1 to -1, and 0 to all others*/
    addbyte(0xff);
    addbyte(0x3d); /*CMP EAX, 257*/
    addlong(257);
    addbyte(0x1c); /*SBB AL, 0 : takes 1 from 256*/
    addbyte(0x00);
    addbyte(0x0f); /*MOVZX EAX, AL*/
    addbyte(0xb6);
    addbyte(0xc0);
    addbyte(0xe9); /*JMP return_pos*/
    addlong(edge->return_pos - (block_pos + 4));

    return block_pos;
}

/*Emits reg = the 16-bit floating point depth of state->w: 4 bits of exponent, 12 of mantissa, larger for a smaller W.
  A double has the same two fields, so 32 << 12 less its upper bits, without the bias of its exponent, is that depth.
  For W from 1 / 65536 to 1 the conversion is exact and the result fits 16 bits. Everything else gives a larger result,
  taken as unsigned, and goes to codegen_w_depth_edge(). Expects and leaves XMM2 = 0, uses XMM1.*/
static inline int
codegen_w_depth(uint8_t *code_block, int block_pos, int reg, voodoo_x86_edge_t *edge)
{
    addbyte(0xf2); /*CVTSI2SD XMM2, qword state->w*/
    addbyte(0x48);
    addbyte(0x0f);
    addbyte(0x2a);
    addbyte(0x97);
    addlong(offsetof(voodoo_state_t, w));
    addbyte(0xf3); /*MOVQ XMM1, qword xmm_w_depth*/
    addbyte(0x41);
    addbyte(0x0f);
    addbyte(0x7e);
    addbyte(0x8a);
    addlong(VOODOO_CONST(&xmm_w_depth));
    addbyte(0x66); /*PSRLQ XMM2, 40*/
    addbyte(0x0f);
    addbyte(0x73);
    addbyte(0xd2);
    addbyte(0x28);
    addbyte(0x66); /*PSUBD XMM1, XMM2*/
    addbyte(0x0f);
    addbyte(0xfa);
    addbyte(0xca);
    addbyte(0x66); /*PXOR XMM2, XMM2*/
    addbyte(0x0f);
    addbyte(0xef);
    addbyte(0xd2);
    addbyte(0x66); /*MOVD reg, XMM1*/
    if (reg >= 8)
        addbyte(0x41);
    addbyte(0x0f);
    addbyte(0x7e);
    addbyte(0xc8 | (reg & 7));

    return codegen_range_check(code_block, block_pos, reg, 0xffff, edge);
}

/*Emits reg = the depth of any W. Uses EAX, EBX and ECX.*/
static inline int
codegen_w_depth_edge(uint8_t *code_block, int block_pos, int reg, const voodoo_x86_edge_t *edge)
{
    int zero_jump_pos;
    int small_jump_pos;

    if (!edge->jump_pos)
        return block_pos;

    *(uint32_t *) &code_block[edge->jump_pos] = (block_pos - edge->jump_pos) - 4;
    addbyte(0x31); /*XOR EBX, EBX*/
    addbyte(0xdb);
    addbyte(0x66); /*TEST word state->w + 4, 0xffff*/
    addbyte(0xf7);
    addbyte(0x87);
    addlong(offsetof(voodoo_state_t, w) + 4);
    addbyte(0xff);
    addbyte(0xff);
    addbyte(0x75); /*JNZ done*/
    zero_jump_pos = block_pos;
    addbyte(0);
    addbyte(0x8b); /*MOV EAX, state->w*/
    addbyte(0x87);
    addlong(offsetof(voodoo_state_t, w));
    addbyte(0xbb); /*MOV EBX, 0xf001*/
    addlong(0xf001);
    addbyte(0x3d); /*CMP EAX, 0x10000*/
    addlong(0x10000);
    addbyte(0x72); /*JB done*/
    small_jump_pos = block_pos;
    addbyte(0);
    addbyte(0x0f); /*BSR ECX, EAX*/
    addbyte(0xbd);
    addbyte(0xc8);
    addbyte(0xf7); /*NOT EAX*/
    addbyte(0xd0);
    addbyte(0x83); /*SUB ECX, 12*/
    addbyte(0xe9);
    addbyte(0x0c);
    addbyte(0xd3); /*SHR EAX, CL*/
    addbyte(0xe8);
    addbyte(0x25); /*AND EAX, 0xfff - EAX = mant*/
    addlong(0xfff);
    addbyte(0xf7); /*NEG ECX*/
    addbyte(0xd9);
    addbyte(0x83); /*ADD ECX, 19 - ECX = exp*/
    addbyte(0xc1);
    addbyte(0x13);
    addbyte(0xc1); /*SHL ECX, 12*/
    addbyte(0xe1);
    addbyte(0x0c);
    addbyte(0x8d); /*LEA EBX, [RCX+RAX+1]*/
    addbyte(0x5c);
    addbyte(0x01);
    addbyte(0x01);
    addbyte(0xb8); /*MOV EAX, 0xffff*/
    addlong(0xffff);
    addbyte(0x39); /*CMP EBX, EAX*/
    addbyte(0xc3);
    addbyte(0x0f); /*CMOVA EBX, EAX*/
    addbyte(0x47);
    addbyte(0xd8);

    /*done:*/
    code_block[zero_jump_pos]  = (block_pos - zero_jump_pos) - 1;
    code_block[small_jump_pos] = (block_pos - small_jump_pos) - 1;
    if (reg != 3) {
        if (reg >= 8)
            addbyte(0x41);
        addbyte(0x89); /*MOV reg, EBX*/
        addbyte(0xd8 | (reg & 7));
    }
    addbyte(0xe9); /*JMP return_pos*/
    addlong(edge->return_pos - (block_pos + 4));

    return block_pos;
}

/*Emits RAX = 4 * ((1 << 48) / W) and ESI = the log2 of the quotient in 8.8 fixed point, less W_RECIPROCAL_LOG2_OFFSET,
  for the W in RAX.*/
static inline int
codegen_texture_w_reciprocal(uint8_t *code_block, int block_pos, voodoo_x86_edge_t *wide, voodoo_x86_edge_t *small)
{
    /*A 32-bit division is much faster on many processors. It takes a W of up to 32 bits and a quotient of up to 32 bits,
      so 1 / 65536 < W < 1, as nearly everywhere in 3D scenes.*/
    addbyte(0x89); /*MOV EBP, EAX*/
    addbyte(0xc5);
    addbyte(0x48); /*CMP RBP, RAX*/
    addbyte(0x39);
    addbyte(0xc5);
    addbyte(0x0f); /*JNE wide*/
    addbyte(0x85);
    wide->jump_pos = block_pos;
    addlong(0);
    addbyte(0x81); /*CMP EBP, 0x10000*/
    addbyte(0xfd);
    addlong(0x10000);
    addbyte(0x0f); /*JBE wide*/
    addbyte(0x86);
    small->jump_pos = block_pos;
    addlong(0);
    addbyte(0x31); /*XOR EAX, EAX*/
    addbyte(0xc0);
    addbyte(0xba); /*MOV EDX, 0x10000*/
    addlong(0x10000);
    addbyte(0xf7); /*DIV EBP - EDX:EAX is 1 << 48*/
    addbyte(0xf5);
    addbyte(0x0f); /*BSR ECX, EAX*/
    addbyte(0xbd);
    addbyte(0xc8);
    addbyte(0x48); /*MOV RDX, RAX*/
    addbyte(0x89);
    addbyte(0xc2);
    addbyte(0x48); /*SHL RDX, 8*/
    addbyte(0xc1);
    addbyte(0xe2);
    addbyte(0x08);
    addbyte(0x48); /*SHR RDX, CL - the eight bits below the highest one, plus 0x100*/
    addbyte(0xd3);
    addbyte(0xea);
    addbyte(0x41); /*MOVZX EDX, byte logtable[RDX - 0x100]*/
    addbyte(0x0f);
    addbyte(0xb6);
    addbyte(0x94);
    addbyte(0x12);
    addlong(VOODOO_CONST(logtable) - 0x100);
    addbyte(0xc1); /*SHL ECX, 8*/
    addbyte(0xe1);
    addbyte(0x08);
    addbyte(0x8d); /*LEA ESI, [RDX+RCX-(W_RECIPROCAL_LOG2_OFFSET << 8)]*/
    addbyte(0xb4);
    addbyte(0x0a);
    addlong(-(W_RECIPROCAL_LOG2_OFFSET << 8));
    wide->return_pos = block_pos;
    addbyte(0x48); /*SHL RAX, 2*/
    addbyte(0xc1);
    addbyte(0xe0);
    addbyte(0x02);

    return block_pos;
}

/*Emits the same for any W.*/
static inline int
codegen_texture_w_reciprocal_edge(uint8_t *code_block, int block_pos, const voodoo_x86_edge_t *wide, const voodoo_x86_edge_t *small)
{
    if (!wide->jump_pos)
        return block_pos;

    *(uint32_t *) &code_block[wide->jump_pos]  = (block_pos - wide->jump_pos) - 4;
    *(uint32_t *) &code_block[small->jump_pos] = (block_pos - small->jump_pos) - 4;
    addbyte(0x48); /*MOV RBP, RAX*/
    addbyte(0x89);
    addbyte(0xc5);
    /*The interpreter divides unsigned, so W <= 0 gives a zero reciprocal: S = T = 0 and the largest LOD*/
    addbyte(0x31); /*XOR EAX, EAX*/
    addbyte(0xc0);
    addbyte(0xbe); /*MOV ESI, 0x400000*/
    addlong(0x400000);
    addbyte(0x48); /*TEST RBP, RBP*/
    addbyte(0x85);
    addbyte(0xed);
    addbyte(0x0f); /*JLE return_pos*/
    addbyte(0x8e);
    addlong(wide->return_pos - (block_pos + 4));
    addbyte(0x48); /*MOV RAX, (1 << 48)*/
    addbyte(0xb8);
    addquad(1ULL << 48);
    addbyte(0x31); /*XOR EDX, EDX*/
    addbyte(0xd2);
    addbyte(0x48); /*IDIV RBP*/
    addbyte(0xf7);
    addbyte(0xfd);
    addbyte(0x31); /*XOR ECX, ECX - BSR leaves it for a zero quotient*/
    addbyte(0xc9);
    addbyte(0x48); /*BSR RCX, RAX*/
    addbyte(0x0f);
    addbyte(0xbd);
    addbyte(0xc8);
    addbyte(0x48); /*MOV RDX, RAX*/
    addbyte(0x89);
    addbyte(0xc2);
    addbyte(0x48); /*SHL RDX, 8*/
    addbyte(0xc1);
    addbyte(0xe2);
    addbyte(0x08);
    addbyte(0x48); /*SHR RDX, CL*/
    addbyte(0xd3);
    addbyte(0xea);
    addbyte(0x0f); /*MOVZX EDX, DL*/
    addbyte(0xb6);
    addbyte(0xd2);
    addbyte(0x41); /*MOVZX EDX, byte logtable[RDX]*/
    addbyte(0x0f);
    addbyte(0xb6);
    addbyte(0x94);
    addbyte(0x12);
    addlong(VOODOO_CONST(logtable));
    addbyte(0xc1); /*SHL ECX, 8*/
    addbyte(0xe1);
    addbyte(0x08);
    addbyte(0x8d); /*LEA ESI, [RDX+RCX-(W_RECIPROCAL_LOG2_OFFSET << 8)]*/
    addbyte(0xb4);
    addbyte(0x0a);
    addlong(-(W_RECIPROCAL_LOG2_OFFSET << 8));
    addbyte(0xe9); /*JMP return_pos*/
    addlong(wide->return_pos - (block_pos + 4));

    return block_pos;
}

/*Emits XMM = (XMM * factor) >> 8 for the first four words, rounded down, for an XMM from -255 to 255. The factors are
  words from 0 to 256, or down to -0x4000 for a signed XMM. Destroys the register with the factors.*/
static inline int
codegen_scale(uint8_t *code_block, int block_pos, int xmm, int xmm_factor, int is_signed)
{
    if (is_signed) {
        /*(XMM << 7) * (factor << 1) >> 16*/
        addbyte(0x66); /*PSLLW XMM, 7*/
        addbyte(0x0f);
        addbyte(0x71);
        addbyte(0xf0 | xmm);
        addbyte(7);
        addbyte(0x66); /*PADDW factor, factor*/
        addbyte(0x0f);
        addbyte(0xfd);
        addbyte(0xc0 | (xmm_factor * 9));
        addbyte(0x66); /*PMULHW XMM, factor*/
        addbyte(0x0f);
        addbyte(0xe5);
        addbyte(0xc0 | (xmm << 3) | xmm_factor);
    } else {
        addbyte(0x66); /*PMULLW XMM, factor*/
        addbyte(0x0f);
        addbyte(0xd5);
        addbyte(0xc0 | (xmm << 3) | xmm_factor);
        addbyte(0x66); /*PSRLW XMM, 8*/
        addbyte(0x0f);
        addbyte(0x71);
        addbyte(0xd0 | xmm);
        addbyte(8);
    }

    return block_pos;
}

/*Emits XMM = XMM / 255 for the words of XMM, products of two bytes.*/
static inline int
codegen_div_255(uint8_t *code_block, int block_pos, int xmm)
{
    addbyte(0x66); /*PMULHUW XMM, xmm_div_255*/
    addbyte(0x41);
    addbyte(0x0f);
    addbyte(0xe4);
    addbyte(0x82 | (xmm << 3));
    addlong(VOODOO_CONST(&xmm_div_255));
    addbyte(0x66); /*PSRLW XMM, 7*/
    addbyte(0x0f);
    addbyte(0x71);
    addbyte(0xd0 | xmm);
    addbyte(7);

    return block_pos;
}

/*Emits XMM = the iterated colour, as four bytes.*/
static inline int
codegen_iterated_rgb(uint8_t *code_block, int block_pos, int xmm)
{
    addbyte(0x66); /*MOVDQA XMM, XMM8*/
    addbyte(0x41);
    addbyte(0x0f);
    addbyte(0x6f);
    addbyte(0xc0 | (xmm << 3));
    addbyte(0x66); /*PSRAD XMM, 12*/
    addbyte(0x0f);
    addbyte(0x72);
    addbyte(0xe0 | xmm);
    addbyte(12);
    addbyte(0x66); /*PACKSSDW XMM, XMM*/
    addbyte(0x0f);
    addbyte(0x6b);
    addbyte(0xc0 | (xmm * 9));
    addbyte(0x66); /*PACKUSWB XMM, XMM*/
    addbyte(0x0f);
    addbyte(0x67);
    addbyte(0xc0 | (xmm * 9));

    return block_pos;
}

/*Emits the clamp of the words of XMM to 0 and to 0xff, each only if it can be needed. Expects XMM2 = 0.*/
static inline int
codegen_clamp(uint8_t *code_block, int block_pos, int xmm, int below, int above)
{
    if (below) {
        addbyte(0x66); /*PMAXSW XMM, XMM2*/
        addbyte(0x0f);
        addbyte(0xee);
        addbyte(0xc2 | (xmm << 3));
    }
    if (above) {
        addbyte(0x66); /*PMINSW XMM, xmm_ff_w*/
        addbyte(0x41);
        addbyte(0x0f);
        addbyte(0xea);
        addbyte(0x82 | (xmm << 3));
        addlong(VOODOO_CONST(&xmm_ff_w));
    }

    return block_pos;
}

/*Emits the clamp of the coordinate in EAX, EDX or EBX to 0 and to the mask for the LOD in RSI.*/
static inline int
codegen_texture_clamp(uint8_t *code_block, int block_pos, int reg, int mask_offset)
{
    addbyte(0x85); /*TEST reg, reg*/
    addbyte(0xc0 | (reg * 9));
    addbyte(0x41); /*CMOVS reg, R10(alookup[0](zero))*/
    addbyte(0x0f);
    addbyte(0x48);
    addbyte(0x02 | (reg << 3));
    addbyte(0x41); /*CMP reg, params->mask[LOD]*/
    addbyte(0x3b);
    addbyte(0x84 | (reg << 3));
    addbyte(0xb7);
    addlong(mask_offset);
    addbyte(0x41); /*CMOVA reg, params->mask[LOD]*/
    addbyte(0x0f);
    addbyte(0x47);
    addbyte(0x84 | (reg << 3));
    addbyte(0xb7);
    addlong(mask_offset);

    return block_pos;
}

/*Emits XMM0 = the texel, as four words. other_unit is set when both units are sampled, TMU1 first.*/
static inline int
codegen_texture_fetch(uint8_t *code_block, voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int block_pos, int tmu, int other_unit, voodoo_x86_fetch_edges_t *edges)
{
    const int lod_frac_used = tmu ? (tc_mselect_1 == TC_MSELECT_LOD_FRAC || tca_mselect_1 == TCA_MSELECT_LOD_FRAC) : (tc_mselect == TC_MSELECT_LOD_FRAC || tca_mselect == TCA_MSELECT_LOD_FRAC);
    const int detail_used   = tmu ? (tc_mselect_1 == TC_MSELECT_DETAIL || tca_mselect_1 == TCA_MSELECT_DETAIL) : (tc_mselect == TC_MSELECT_DETAIL || tca_mselect == TCA_MSELECT_DETAIL);
    const int perspective   = params->textureMode[tmu] & 1;
    const int bilinear      = voodoo->bilinear_enabled && (params->textureMode[tmu] & 6);
    /*The coordinates go from the multiplication to the texel in one shift*/
    const int one_shift     = perspective && bilinear && (params->fbzColorPath & FBZCP_TEXTURE_ENABLED) && !(params->tLOD[tmu] & LOD_MASK);

    if (perspective) {
        if (!tmu && other_unit && (params->textureMode[1] & 1)) {
            /*In most games both units have the same W*/
            addbyte(0x48); /*MOV RAX, state->tmu0_w*/
            addbyte(0x8b);
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, tmu0_w));
            addbyte(0x48); /*CMP RAX, state->tmu1_w*/
            addbyte(0x3b);
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, tmu1_w));
            addbyte(0x0f); /*JNE other_w*/
            addbyte(0x85);
            edges->other_w.jump_pos = block_pos;
            addlong(0);
            addbyte(0x48); /*MOV RAX, state->w_reciprocal*/
            addbyte(0x8b);
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, w_reciprocal));
            addbyte(0x8b); /*MOV ESI, state->w_reciprocal_log2*/
            addbyte(0xb7);
            addlong(offsetof(voodoo_state_t, w_reciprocal_log2));
            edges->other_w.return_pos = block_pos;
        } else {
            addbyte(0x48); /*MOV RAX, state->tmu_w*/
            addbyte(0x8b);
            addbyte(0x87);
            addlong(tmu ? offsetof(voodoo_state_t, tmu1_w) : offsetof(voodoo_state_t, tmu0_w));
            block_pos = codegen_texture_w_reciprocal(code_block, block_pos, &edges->w_wide, &edges->w_small);
            if (tmu && other_unit && (params->textureMode[0] & 1)) {
                /*Keep the reciprocal for TMU0*/
                addbyte(0x48); /*MOV state->w_reciprocal, RAX*/
                addbyte(0x89);
                addbyte(0x87);
                addlong(offsetof(voodoo_state_t, w_reciprocal));
                addbyte(0x89); /*MOV state->w_reciprocal_log2, ESI*/
                addbyte(0xb7);
                addlong(offsetof(voodoo_state_t, w_reciprocal_log2));
            }
        }
        addbyte(0x48); /*MOV RBX, state->tmu_s*/
        addbyte(0x8b);
        addbyte(0x9f);
        addlong(tmu ? offsetof(voodoo_state_t, tmu1_s) : offsetof(voodoo_state_t, tmu0_s));
        addbyte(0x48); /*MOV RDX, state->tmu_t*/
        addbyte(0x8b);
        addbyte(0x97);
        addlong(tmu ? offsetof(voodoo_state_t, tmu1_t) : offsetof(voodoo_state_t, tmu0_t));
        /*The loop holds S and T with 1 << 13 added, see xmm_stw_round, so this rounds like the interpreter*/
        addbyte(0x48); /*SAR RBX, 14*/
        addbyte(0xc1);
        addbyte(0xfb);
        addbyte(0x0e);
        addbyte(0x48); /*SAR RDX, 14*/
        addbyte(0xc1);
        addbyte(0xfa);
        addbyte(0x0e);
        addbyte(0x48); /*IMUL RBX, RAX*/
        addbyte(0x0f);
        addbyte(0xaf);
        addbyte(0xd8);
        addbyte(0x48); /*IMUL RDX, RAX*/
        addbyte(0x0f);
        addbyte(0xaf);
        addbyte(0xd0);
        if (!one_shift) {
            addbyte(0x48); /*SAR RBX, 2*/
            addbyte(0xc1);
            addbyte(0xfb);
            addbyte(0x02);
            addbyte(0x48); /*SAR RDX, 2*/
            addbyte(0xc1);
            addbyte(0xfa);
            addbyte(0x02);
            addbyte(0x48); /*ADD RBX, 0x20000000*/
            addbyte(0x81);
            addbyte(0xc3);
            addlong(0x20000000);
            addbyte(0x48); /*ADD RDX, 0x20000000*/
            addbyte(0x81);
            addbyte(0xc2);
            addlong(0x20000000);
            addbyte(0x48); /*SAR RBX, 30*/
            addbyte(0xc1);
            addbyte(0xfb);
            addbyte(0x1e);
            addbyte(0x48); /*SAR RDX, 30*/
            addbyte(0xc1);
            addbyte(0xfa);
            addbyte(0x1e);
        }
        addbyte(0x03); /*ADD ESI, state->tmu[tmu].lod*/
        addbyte(0xb7);
        addlong(VOODOO_OFFSETOF_ARRAY_MEMBER(voodoo_state_t, tmu, tmu, lod));
    } else {
        addbyte(0x48); /*MOV RBX, state->tmu_s*/
        addbyte(0x8b);
        addbyte(0x9f);
        addlong(tmu ? offsetof(voodoo_state_t, tmu1_s) : offsetof(voodoo_state_t, tmu0_s));
        addbyte(0x48); /*MOV RDX, state->tmu_t*/
        addbyte(0x8b);
        addbyte(0x97);
        addlong(tmu ? offsetof(voodoo_state_t, tmu1_t) : offsetof(voodoo_state_t, tmu0_t));
        addbyte(0x48); /*SHR RBX, 28*/
        addbyte(0xc1);
        addbyte(0xeb);
        addbyte(0x1c);
        addbyte(0x48); /*SHR RDX, 28*/
        addbyte(0xc1);
        addbyte(0xea);
        addbyte(0x1c);
        /*Without perspective correction the LOD is the per-triangle one, clamped like the perspective-corrected LOD above*/
        addbyte(0x8b); /*MOV ESI, state->tmu[tmu].lod*/
        addbyte(0xb7);
        addlong(VOODOO_OFFSETOF_ARRAY_MEMBER(voodoo_state_t, tmu, tmu, lod));
    }
    addbyte(0x3b); /*CMP ESI, state->lod_min[tmu]*/
    addbyte(0xb7);
    addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, lod_min, tmu));
    addbyte(0x0f); /*CMOVL ESI, state->lod_min[tmu]*/
    addbyte(0x4c);
    addbyte(0xb7);
    addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, lod_min, tmu));
    addbyte(0x3b); /*CMP ESI, state->lod_max[tmu]*/
    addbyte(0xb7);
    addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, lod_max, tmu));
    addbyte(0x0f); /*CMOVGE ESI, state->lod_max[tmu]*/
    addbyte(0x4d);
    addbyte(0xb7);
    addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, lod_max, tmu));
    if (lod_frac_used) {
        addbyte(0x89); /*MOV EAX, ESI*/
        addbyte(0xf0);
        addbyte(0x0f); /*MOVZX EAX, AL*/
        addbyte(0xb6);
        addbyte(0xc0);
        addbyte(0x89); /*MOV state->lod_frac[tmu], EAX*/
        addbyte(0x87);
        addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, lod_frac, tmu));
    }
    addbyte(0xc1); /*SHR ESI, 8*/
    addbyte(0xee);
    addbyte(0x08);
    if (detail_used || (params->textureMode[tmu] & TEXTUREMODE_TRILINEAR)) {
        addbyte(0x89); /*MOV state->lod, ESI*/
        addbyte(0xb7);
        addlong(offsetof(voodoo_state_t, lod));
    }

    /*RBX = S, RDX = T, RSI = LOD*/
    if (!(params->fbzColorPath & FBZCP_TEXTURE_ENABLED)) {
        /*Nothing samples the texture, but the combine units can still select it*/
        if (perspective) {
            addbyte(0x66); /*MOVD XMM0, ESI*/
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0xc6);
        } else {
            addbyte(0x66); /*MOVD XMM0, EBX*/
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0xc3);
        }
        addbyte(0x66); /*PUNPCKLBW XMM0, XMM2*/
        addbyte(0x0f);
        addbyte(0x60);
        addbyte(0xc2);
        return block_pos;
    }

    if (params->tLOD[tmu] & LOD_TMIRROR_S) {
        addbyte(0xf7); /*TEST EBX, 0x1000*/
        addbyte(0xc3);
        addlong(0x1000);
        addbyte(0x74); /*JZ +*/
        addbyte(2);
        addbyte(0xf7); /*NOT EBX*/
        addbyte(0xd3);
    }
    if (params->tLOD[tmu] & LOD_TMIRROR_T) {
        addbyte(0xf7); /*TEST EDX, 0x1000*/
        addbyte(0xc2);
        addlong(0x1000);
        addbyte(0x74); /*JZ +*/
        addbyte(2);
        addbyte(0xf7); /*NOT EDX*/
        addbyte(0xd2);
    }

    if (bilinear) {
        if (!one_shift) {
            /*The shifts need the stored mip level, which differs from the LOD index for split (trilinear) textures*/
            addbyte(0x41); /*MOV ECX, params->tex_lod[tmu][RSI]*/
            addbyte(0x8b);
            addbyte(0x8c);
            addbyte(0xb7);
            addlong(VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_lod, tmu));
            addbyte(0xb8); /*MOV EAX, 8*/
            addlong(8);
            addbyte(0xd3); /*SHL EAX, CL*/
            addbyte(0xe0);
            addbyte(0x29); /*SUB EBX, EAX*/
            addbyte(0xc3);
            addbyte(0x29); /*SUB EDX, EAX*/
            addbyte(0xc2);
            addbyte(0xd3); /*SAR EBX, CL*/
            addbyte(0xfb);
            addbyte(0xd3); /*SAR EDX, CL*/
            addbyte(0xfa);
            addbyte(0x48); /*MOVSXD RBX, EBX*/
            addbyte(0x63);
            addbyte(0xdb);
            addbyte(0x48); /*MOVSXD RDX, EDX*/
            addbyte(0x63);
            addbyte(0xd2);
            addbyte(0x48); /*SHL RBX, 2*/
            addbyte(0xc1);
            addbyte(0xe3);
            addbyte(0x02);
            addbyte(0x48); /*SHL RDX, 2*/
            addbyte(0xc1);
            addbyte(0xe2);
            addbyte(0x02);
        }
        addbyte(0x8b); /*MOV ECX, state->tex_shifts[tmu][RSI]*/
        addbyte(0x8c);
        addbyte(0xb7);
        addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, tex_shifts, tmu));
        if (one_shift) {
            addbyte(0x48); /*ADD RBX, state->tex_round[tmu][RSI]*/
            addbyte(0x03);
            addbyte(0x9c);
            addbyte(0xf7);
            addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, tex_round, tmu));
            addbyte(0x48); /*ADD RDX, state->tex_round[tmu][RSI]*/
            addbyte(0x03);
            addbyte(0x94);
            addbyte(0xf7);
            addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, tex_round, tmu));
            addbyte(0x48); /*SAR RBX, CL*/
            addbyte(0xd3);
            addbyte(0xfb);
            addbyte(0x48); /*SAR RDX, CL*/
            addbyte(0xd3);
            addbyte(0xfa);
        }
        /*R8 = (fraction of S | fraction of T << 4) * 4, an eighth of the offset into bilinear_lookup*/
        addbyte(0x8d); /*LEA EAX, [RDX+RDX]*/
        addbyte(0x04);
        addbyte(0x12);
        addbyte(0x41); /*MOV R8D, EBX*/
        addbyte(0x89);
        addbyte(0xd8);
        addbyte(0x83); /*AND EAX, 0x78*/
        addbyte(0xe0);
        addbyte(0x78);
        addbyte(0x41); /*AND R8D, 0x3c*/
        addbyte(0x83);
        addbyte(0xe0);
        addbyte(0x3c);
        addbyte(0x48); /*SAR RBX, 6*/
        addbyte(0xc1);
        addbyte(0xfb);
        addbyte(0x06);
        addbyte(0x45); /*LEA R8D, [R8+RAX*8]*/
        addbyte(0x8d);
        addbyte(0x04);
        addbyte(0xc0);
        addbyte(0x48); /*SAR RDX, 6*/
        addbyte(0xc1);
        addbyte(0xfa);
        addbyte(0x06);
        if (!state->clamp_s[tmu]) {
            addbyte(0x41); /*AND EBX, params->tex_w_mask[tmu][RSI]*/
            addbyte(0x23);
            addbyte(0x9c);
            addbyte(0xb7);
            addlong(VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_w_mask, tmu));
        }
        addbyte(0x8d); /*LEA EAX, [RDX+1]*/
        addbyte(0x42);
        addbyte(0x01);
        if (state->clamp_t[tmu]) {
            addbyte(0x41); /*CMP EDX, params->tex_h_mask[tmu][RSI]*/
            addbyte(0x3b);
            addbyte(0x94);
            addbyte(0xb7);
            addlong(VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_h_mask, tmu));
            addbyte(0x0f); /*JAE edge, also for T < 0*/
            addbyte(0x83);
            edges->t.jump_pos = block_pos;
            addlong(0);
            edges->t.return_pos = block_pos;
        } else {
            addbyte(0x41); /*AND EAX, params->tex_h_mask[tmu][RSI]*/
            addbyte(0x23);
            addbyte(0x84);
            addbyte(0xb7);
            addlong(VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_h_mask, tmu));
            addbyte(0x41); /*AND EDX, params->tex_h_mask[tmu][RSI]*/
            addbyte(0x23);
            addbyte(0x94);
            addbyte(0xb7);
            addlong(VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_h_mask, tmu));
        }
        /*EBX = S, EDX = T0, EAX = T1*/
        addbyte(0xc1); /*SHR ECX, 8*/
        addbyte(0xe9);
        addbyte(0x08);
        addbyte(0x48); /*MOV RBP, state->tex[tmu][RSI]*/
        addbyte(0x8b);
        addbyte(0xac);
        addbyte(0xf7);
        addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, tex, tmu));
        addbyte(0xd3); /*SHL EDX, CL*/
        addbyte(0xe2);
        addbyte(0xd3); /*SHL EAX, CL*/
        addbyte(0xe0);
        addbyte(0x41); /*CMP EBX, params->tex_w_mask[tmu][RSI]*/
        addbyte(0x3b);
        addbyte(0x9c);
        addbyte(0xb7);
        addlong(VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_w_mask, tmu));
        addbyte(0x0f); /*JAE edge when clamping, also for S < 0; JE edge when wrapping*/
        addbyte(state->clamp_s[tmu] ? 0x83 : 0x84);
        edges->s.jump_pos = block_pos;
        addlong(0);
        addbyte(0x48); /*LEA RBP, [RBP+RBX*4]*/
        addbyte(0x8d);
        addbyte(0x6c);
        addbyte(0x9d);
        addbyte(0x00);
        addbyte(0xf3); /*MOVQ XMM0, qword [RBP+RDX*4]*/
        addbyte(0x0f);
        addbyte(0x7e);
        addbyte(0x44);
        addbyte(0x95);
        addbyte(0x00);
        addbyte(0xf3); /*MOVQ XMM1, qword [RBP+RAX*4]*/
        addbyte(0x0f);
        addbyte(0x7e);
        addbyte(0x4c);
        addbyte(0x85);
        addbyte(0x00);
        edges->s.return_pos = block_pos;

        addbyte(0x66); /*PUNPCKLBW XMM0, XMM2*/
        addbyte(0x0f);
        addbyte(0x60);
        addbyte(0xc2);
        addbyte(0x66); /*PUNPCKLBW XMM1, XMM2*/
        addbyte(0x0f);
        addbyte(0x60);
        addbyte(0xca);
        addbyte(0x66); /*PMULLW XMM0, bilinear_lookup[R8*8]*/
        addbyte(0x43);
        addbyte(0x0f);
        addbyte(0xd5);
        addbyte(0x84);
        addbyte(0xc2);
        addlong(VOODOO_CONST(bilinear_lookup));
        addbyte(0x66); /*PMULLW XMM1, bilinear_lookup[R8*8 + 0x10]*/
        addbyte(0x43);
        addbyte(0x0f);
        addbyte(0xd5);
        addbyte(0x8c);
        addbyte(0xc2);
        addlong(VOODOO_CONST(bilinear_lookup) + 0x10);
        addbyte(0x66); /*PADDW XMM0, XMM1*/
        addbyte(0x0f);
        addbyte(0xfd);
        addbyte(0xc1);
        addbyte(0x66); /*PSHUFD XMM1, XMM0, 0xee*/
        addbyte(0x0f);
        addbyte(0x70);
        addbyte(0xc8);
        addbyte(0xee);
        addbyte(0x66); /*PADDW XMM0, XMM1*/
        addbyte(0x0f);
        addbyte(0xfd);
        addbyte(0xc1);
        addbyte(0x66); /*PSRLW XMM0, 8*/
        addbyte(0x0f);
        addbyte(0x71);
        addbyte(0xd0);
        addbyte(0x08);
    } else {
        /*Arithmetic shifts, so the clamps below see negative coordinates*/
        addbyte(0x41); /*MOV ECX, params->tex_lod[tmu][RSI]*/
        addbyte(0x8b);
        addbyte(0x8c);
        addbyte(0xb7);
        addlong(VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_lod, tmu));
        addbyte(0x83); /*ADD ECX, 4*/
        addbyte(0xc1);
        addbyte(0x04);
        addbyte(0xd3); /*SAR EBX, CL*/
        addbyte(0xfb);
        addbyte(0xd3); /*SAR EDX, CL*/
        addbyte(0xfa);
        if (state->clamp_s[tmu]) {
            block_pos = codegen_texture_clamp(code_block, block_pos, 3, VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_w_mask, tmu));
        } else {
            addbyte(0x41); /*AND EBX, params->tex_w_mask[tmu][RSI]*/
            addbyte(0x23);
            addbyte(0x9c);
            addbyte(0xb7);
            addlong(VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_w_mask, tmu));
        }
        if (state->clamp_t[tmu]) {
            block_pos = codegen_texture_clamp(code_block, block_pos, 2, VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_h_mask, tmu));
        } else {
            addbyte(0x41); /*AND EDX, params->tex_h_mask[tmu][RSI]*/
            addbyte(0x23);
            addbyte(0x94);
            addbyte(0xb7);
            addlong(VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_h_mask, tmu));
        }
        addbyte(0xf7); /*NEG ECX*/
        addbyte(0xd9);
        addbyte(0x83); /*ADD ECX, 12*/
        addbyte(0xc1);
        addbyte(0x0c);
        addbyte(0xd3); /*SHL EDX, CL*/
        addbyte(0xe2);
        addbyte(0x48); /*MOV RBP, state->tex[tmu][RSI]*/
        addbyte(0x8b);
        addbyte(0xac);
        addbyte(0xf7);
        addlong(VOODOO_OFFSETOF_ARRAY(voodoo_state_t, tex, tmu));
        addbyte(0x01); /*ADD EDX, EBX*/
        addbyte(0xda);
        addbyte(0x66); /*MOVD XMM0, dword [RBP+RDX*4]*/
        addbyte(0x0f);
        addbyte(0x6e);
        addbyte(0x44);
        addbyte(0x95);
        addbyte(0x00);
        addbyte(0x66); /*PUNPCKLBW XMM0, XMM2*/
        addbyte(0x0f);
        addbyte(0x60);
        addbyte(0xc2);
    }

    return block_pos;
}

/*Emits the rare cases of a fetch, see voodoo_x86_edge_t.*/
static inline int
codegen_texture_edges(uint8_t *code_block, voodoo_state_t *state, int block_pos, int tmu, voodoo_x86_fetch_edges_t *edges)
{
    if (edges->other_w.jump_pos) {
        *(uint32_t *) &code_block[edges->other_w.jump_pos] = (block_pos - edges->other_w.jump_pos) - 4;
        block_pos = codegen_texture_w_reciprocal(code_block, block_pos, &edges->w_wide, &edges->w_small);
        addbyte(0xe9); /*JMP return_pos*/
        addlong(edges->other_w.return_pos - (block_pos + 4));
    }

    block_pos = codegen_texture_w_reciprocal_edge(code_block, block_pos, &edges->w_wide, &edges->w_small);

    if (edges->t.jump_pos) {
        *(uint32_t *) &code_block[edges->t.jump_pos] = (block_pos - edges->t.jump_pos) - 4;
        block_pos = codegen_texture_clamp(code_block, block_pos, 0, VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_h_mask, tmu));
        block_pos = codegen_texture_clamp(code_block, block_pos, 2, VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_h_mask, tmu));
        addbyte(0xe9); /*JMP return_pos*/
        addlong(edges->t.return_pos - (block_pos + 4));
    }

    if (edges->s.jump_pos) {
        *(uint32_t *) &code_block[edges->s.jump_pos] = (block_pos - edges->s.jump_pos) - 4;
        addbyte(0x48); /*LEA RDX, [RBP+RDX*4]*/
        addbyte(0x8d);
        addbyte(0x54);
        addbyte(0x95);
        addbyte(0x00);
        addbyte(0x48); /*LEA RAX, [RBP+RAX*4]*/
        addbyte(0x8d);
        addbyte(0x44);
        addbyte(0x85);
        addbyte(0x00);
        if (state->clamp_s[tmu]) {
            /*S clamped - the two S coordinates are the same*/
            block_pos = codegen_texture_clamp(code_block, block_pos, 3, VOODOO_OFFSETOF_ARRAY(voodoo_params_t, tex_w_mask, tmu));
            addbyte(0x66); /*MOVD XMM0, dword [RDX+RBX*4]*/
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0x04);
            addbyte(0x9a);
            addbyte(0x66); /*MOVD XMM1, dword [RAX+RBX*4]*/
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0x0c);
            addbyte(0x98);
            addbyte(0x66); /*PUNPCKLDQ XMM0, XMM0*/
            addbyte(0x0f);
            addbyte(0x62);
            addbyte(0xc0);
            addbyte(0x66); /*PUNPCKLDQ XMM1, XMM1*/
            addbyte(0x0f);
            addbyte(0x62);
            addbyte(0xc9);
        } else {
            /*S wrapped - the two S coordinates are not contiguous*/
            addbyte(0x66); /*MOVD XMM0, dword [RDX+RBX*4]*/
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0x04);
            addbyte(0x9a);
            addbyte(0x66); /*MOVD XMM1, dword [RAX+RBX*4]*/
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0x0c);
            addbyte(0x98);
            addbyte(0x66); /*MOVD XMM4, dword [RDX]*/
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0x22);
            addbyte(0x66); /*MOVD XMM5, dword [RAX]*/
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0x28);
            addbyte(0x66); /*PUNPCKLDQ XMM0, XMM4*/
            addbyte(0x0f);
            addbyte(0x62);
            addbyte(0xc4);
            addbyte(0x66); /*PUNPCKLDQ XMM1, XMM5*/
            addbyte(0x0f);
            addbyte(0x62);
            addbyte(0xcd);
        }
        addbyte(0xe9); /*JMP return_pos*/
        addlong(edges->s.return_pos - (block_pos + 4));
    }

    return block_pos;
}

/*The registers in the generated loop:
    RDI            state
    R15            params
    R10            the address of alookup, see VOODOO_CONST
    R13            the row of the dither matrix
    R12            aux_mem
    R9             X, if a buffer is linear
    R11            the position in tiles, if a buffer is tiled
                   fb_mem is in the one of R9 and R11 that is left, or in RSI behind the texture fetch
    R14            the depth
    EBX, ECX, EDX  a_other, a_local and the alpha from the alpha combine on, a_other is the destination alpha when blending
    RSI            the LOD in the texture fetch
    R8             the offset into bilinear_lookup, the texel alpha of TMU1
    XMM0           the colour, before that the texel of TMU0, as words blue, green, red, alpha
    XMM1           clocal
    XMM2           0
    XMM3           the texel of TMU1, then the factor
    XMM4           the texture colour, then the destination colour
    XMM6           the destination colour for a source factor of it
    XMM7           the colour before fog
    XMM8           ib, ig, ir, ia
    XMM9           tmu0_s, tmu0_t
    XMM10          tmu1_s, tmu1_t
    XMM11          tmu0_w, tmu1_w
    XMM12          w, pixel_count, texel_count
                   XMM8 to XMM12 are also written to state for every pixel
  RAX, RBP, XMM5 and what a step does not need of the others are free.*/
static inline void
voodoo_generate(uint8_t *code_block, voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int depthop)
{
    int block_pos        = 0;
    int z_skip_pos       = 0;
    int a_skip_pos       = 0;
    int amask_skip_pos   = 0;
    int stipple_skip_pos = 0;
    int chroma_skip_pos  = 0;
    int loop_jump_pos    = 0;
    int alpha_used       = voodoo_codegen_alpha_used(params);
    int tex_alpha_used   = voodoo_codegen_tex_alpha_used(params);
    /*TMU0 can take TMU1's alpha for its own or as the factor for the colour*/
    int tex_alpha_used_1 = tex_alpha_used || tc_mselect == TC_MSELECT_AOTHER;

    /*Which iterators the loop reads, only those are stepped*/
    int       rgba_used   = 0;
    int       z_used      = 0;
    const int only_tmu0   = (params->textureMode[0] & TEXTUREMODE_LOCAL_MASK) == TEXTUREMODE_LOCAL || !voodoo->dual_tmus;
    const int only_tmu1   = !only_tmu0 && (params->textureMode[0] & TEXTUREMODE_MASK) == TEXTUREMODE_PASSTHROUGH;
    const int tmu_used[2] = { !only_tmu1, !only_tmu0 };

    /*R9 holds X if a buffer is linear, R11 the position in tiles if one is tiled: which one to use for each*/
    const int any_tiled  = params->col_tiled || params->aux_tiled;
    const int any_linear = !params->col_tiled || !params->aux_tiled;
    const int col_x      = params->col_tiled ? 11 : 9;
    const int aux_x      = params->aux_tiled ? 11 : 9;
    const int any_x      = any_tiled ? 11 : 9;
    /*fb_mem is in the one of R9 and R11 that holds no position. If both do, RSI gets it when the texture fetch is done.*/
    const int fb_mem_reg = (any_linear && any_tiled) ? 6 : (any_tiled ? 9 : 11);

    /*Whether the colour in XMM0 can be below 0 or above 0xff*/
    int rgb_below;
    int rgb_above;

    voodoo_x86_fetch_edges_t fetch_edges[2] = { 0 };
    voodoo_x86_edge_t w_depth_edge[2] = { 0 };
    voodoo_x86_edge_t z_edge = { 0 };
    voodoo_x86_edge_t bias_edge = { 0 };
    voodoo_x86_edge_t fog_edge = { 0 };

    const int depth_tested  = (params->fbzMode & FBZ_DEPTH_ENABLE) && (depthop != DEPTHOP_ALWAYS) && (depthop != DEPTHOP_NEVER);
    const int depth_written = (params->fbzMode & (FBZ_DEPTH_WMASK | FBZ_DEPTH_ENABLE | FBZ_ALPHA_ENABLE)) == (FBZ_DEPTH_WMASK | FBZ_DEPTH_ENABLE);
    const int depth_used    = depth_written || (depth_tested && !(params->fbzMode & FBZ_DEPTH_SOURCE));
    /*Whether R14 is what the fog table needs*/
    const int depth_is_w    = depth_used && (params->fbzMode & (FBZ_W_BUFFER | FBZ_DEPTH_BIAS)) == FBZ_W_BUFFER;
#if 0
    xmm_01_w = (__m128i)0x0001000100010001ull;
    xmm_ff_w = (__m128i)0x00ff00ff00ff00ffull;
    xmm_ff_b = (__m128i)0x00000000ffffffffull;
#endif
    xmm_01_w  = _mm_set_epi32(0, 0, 0x00010001, 0x00010001);
    xmm_ff_w  = _mm_set_epi32(0, 0, 0x00ff00ff, 0x00ff00ff);
    xmm_ff_b  = _mm_set_epi32(0, 0, 0, 0x00ffffff);
#if 0
    if ((params->fbzMode & FBZ_DEPTH_ENABLE) && (depth_op == DEPTHOP_NEVER)) {
            addbyte(0xC3); /*RET*/
            return;
    }
#endif
    addbyte(0x55); /*PUSH RBP*/
    addbyte(0x57); /*PUSH RDI*/
    addbyte(0x56); /*PUSH RSI*/
    addbyte(0x53); /*PUSH RBX*/
    addbyte(0x41); /*PUSH R12*/
    addbyte(0x54);
    addbyte(0x41); /*PUSH R13*/
    addbyte(0x55);
    addbyte(0x41); /*PUSH R14*/
    addbyte(0x56);
    addbyte(0x41); /*PUSH R15*/
    addbyte(0x57);
#if _WIN64
    /* This code uses XMM6 to XMM12, which the Windows x64 ABI makes
       the caller's: keep them for it. 0x78 bytes have room for the seven
       and keep RSP 16-byte aligned after the eight pushes. */
    addbyte(0x48); /*SUB RSP, 0x78*/
    addbyte(0x83);
    addbyte(0xec);
    addbyte(0x78);
    for (int i = 0; i < (int) (sizeof(voodoo_win64_xmm_saved) / sizeof(voodoo_win64_xmm_saved[0])); i++) {
        int xmm = voodoo_win64_xmm_saved[i];

        addbyte(0xf3); /*MOVDQU [RSP+i*16], XMMn*/
        if (xmm >= 8)
            addbyte(0x44);
        addbyte(0x0f);
        addbyte(0x7f);
        addbyte(0x44 | ((xmm & 7) << 3));
        addbyte(0x24);
        addbyte(i * 16);
    }
#endif

#if _WIN64
    addbyte(0x48); /*MOV RDI, RCX (voodoo_state)*/
    addbyte(0x89);
    addbyte(0xcf);
    addbyte(0x49); /*MOV R15, RDX (voodoo_params)*/
    addbyte(0x89);
    addbyte(0xd7);
    addbyte(0x4d); /*MOV R14, R9 (real_y)*/
    addbyte(0x89);
    addbyte(0xce);
#else
    addbyte(0x49); /*MOV R14, RCX (real_y)*/
    addbyte(0x89);
    addbyte(0xce);
    addbyte(0x49); /*MOV R15, RSI (voodoo_params)*/
    addbyte(0x89);
    addbyte(0xf7);
#endif

    addbyte(0x49); /*MOV R10, alookup*/
    addbyte(0xb8 | (10 & 7));
    addquad((uint64_t) (uintptr_t) &alookup);

    if ((params->fbzMode & FBZ_RGB_WMASK) && dither) {
        /*R13 = the row of the dither matrix*/
        addbyte(0x45); /*MOV R13D, R14D*/
        addbyte(0x89);
        addbyte(0xf5);
        addbyte(0x41); /*AND R13D, 3*/
        addbyte(0x83);
        addbyte(0xe5);
        addbyte(0x03);
        addbyte(0x41); /*SHL R13D, 6*/
        addbyte(0xc1);
        addbyte(0xe5);
        addbyte(0x06);
        addbyte(0x4f); /*LEA R13, xmm_dither_d[dither2x2][R13]*/
        addbyte(0x8d);
        addbyte(0xac);
        addbyte(0x2a);
        addlong(VOODOO_CONST(xmm_dither_d[dither2x2 ? 1 : 0]));
    }
    if ((params->fbzMode & (FBZ_STIPPLE | FBZ_STIPPLE_PATT)) == (FBZ_STIPPLE | FBZ_STIPPLE_PATT)) {
        addbyte(0x44); /*MOV state->real_y, R14D*/
        addbyte(0x89);
        addbyte(0xb7);
        addlong(offsetof(voodoo_state_t, real_y));
    }
    /*state->x_end = the position behind the last pixel, for the end of the loop*/
    addbyte(0x8b); /*MOV EAX, state->x2*/
    addbyte(0x87);
    addlong(offsetof(voodoo_state_t, x2));
    addbyte(0x05); /*ADD EAX, state->xdir*/
    addlong(state->xdir);
    if (any_tiled)
        block_pos = codegen_x_tiled(code_block, block_pos);
    addbyte(0x89); /*MOV state->x_end, EAX*/
    addbyte(0x87);
    addlong(offsetof(voodoo_state_t, x_end));
    addbyte(0x8b); /*MOV EAX, state->x*/
    addbyte(0x87);
    addlong(offsetof(voodoo_state_t, x));
    if (any_linear) {
        addbyte(0x41); /*MOV R9D, EAX*/
        addbyte(0x89);
        addbyte(0xc1);
    }
    if (any_tiled) {
        block_pos = codegen_x_tiled(code_block, block_pos);
        addbyte(0x41); /*MOV R11D, EAX*/
        addbyte(0x89);
        addbyte(0xc3);
    }
    if (fb_mem_reg != 6) {
        addbyte(0x48 | ((fb_mem_reg >> 3) << 2)); /*MOV fb_mem_reg, state->fb_mem*/
        addbyte(0x8b);
        addbyte(0x87 | ((fb_mem_reg & 7) << 3));
        addlong(offsetof(voodoo_state_t, fb_mem));
    }
    addbyte(0x4c); /*MOV R12, state->aux_mem - R12 = aux_mem*/
    addbyte(0x8b);
    addbyte(0xa7);
    addlong(offsetof(voodoo_state_t, aux_mem));
    addbyte(0x66); /*PXOR XMM2, XMM2 - zero for unpacking*/
    addbyte(0x0f);
    addbyte(0xef);
    addbyte(0xd2);
    block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x6f, 8, offsetof(voodoo_state_t, ib)); /*MOVDQU XMM8, state->ib*/
    block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x6f, 9, offsetof(voodoo_state_t, tmu0_s)); /*MOVDQU XMM9, state->tmu0_s*/
    block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x6f, 10, offsetof(voodoo_state_t, tmu1_s)); /*MOVDQU XMM10, state->tmu1_s*/
    block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x6f, 11, offsetof(voodoo_state_t, tmu0_w)); /*MOVDQU XMM11, state->tmu0_w*/
    block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x6f, 12, offsetof(voodoo_state_t, w)); /*MOVDQU XMM12, state->w*/
    /*S and T of the units with perspective correction have the rounding of their shift added while the loop runs*/
    for (int tmu = 0; tmu < 2; tmu++) {
        if (!tmu_used[tmu] || !(params->textureMode[tmu] & 1))
            continue;
        addbyte(0x66); /*PADDQ XMM9 or XMM10, xmm_stw_round*/
        addbyte(0x45);
        addbyte(0x0f);
        addbyte(0xd4);
        addbyte(0x8a + (tmu << 3));
        addlong(VOODOO_CONST(&xmm_stw_round));
        /*MOVDQU state->tmu_s, XMM9 or XMM10*/
        block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x7f, 9 + tmu, tmu ? offsetof(voodoo_state_t, tmu1_s) : offsetof(voodoo_state_t, tmu0_s));
    }
    loop_jump_pos = block_pos;
    if (params->fbzMode & FBZ_STIPPLE) {
        /* Stipple enabled. */
        if (params->fbzMode & FBZ_STIPPLE_PATT) {
            /* x64's BT instruction is too slow. So use TEST instead. */
            addbyte(0x44); /*MOV ECX, any_x*/
            addbyte(0x89);
            addbyte(0xc1 | ((any_x & 7) << 3));
            addbyte(0xf7); /*NOT ECX*/
            addbyte(0xd1);
            addbyte(0x83); /*AND ECX, 7*/
            addbyte(0xe1);
            addbyte(0x07);
            addbyte(0x8b); /*MOV EAX, state->real_y*/
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, real_y));
            addbyte(0x8d); /*LEA ECX, [RCX+RAX*8] - the shift takes the lowest 5 bits*/
            addbyte(0x0c);
            addbyte(0xc1);
            addbyte(0xb8); /*MOV EAX, 1*/
            addlong(1);
            addbyte(0xd3); /*SHL EAX, CL*/
            addbyte(0xe0);
            addbyte(0x85); /*TEST state->stipple, EAX*/
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, stipple));

            addbyte(0x0f); /* JZ stipple_skip_pos */
            addbyte(0x84);
            stipple_skip_pos = block_pos;
            addlong(0);
        } else {
            addbyte(0xd1); /* ROL state->stipple[EDI], 1*/
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, stipple));

            addbyte(0xf7); /* TEST state->stipple[EDI], 0x80000000 */
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, stipple));
            addlong(0x80000000);

            addbyte(0x0f); /* JZ stipple_skip_pos */
            addbyte(0x84);
            stipple_skip_pos = block_pos;
            addlong(0);
        }
    }
    if (depth_used) {
        /*R14 = the depth*/
        if (params->fbzMode & FBZ_W_BUFFER) {
            block_pos = codegen_w_depth(code_block, block_pos, 14, &w_depth_edge[0]);
        } else {
            z_used = 1;
            addbyte(0x44); /*MOV R14D, state->z*/
            addbyte(0x8b);
            addbyte(0xb7);
            addlong(offsetof(voodoo_state_t, z));
            addbyte(0x41); /*SAR R14D, 12*/
            addbyte(0xc1);
            addbyte(0xfe);
            addbyte(0x0c);
            block_pos = codegen_range_check(code_block, block_pos, 14, 0xffff, &z_edge);
        }
        if (params->fbzMode & FBZ_DEPTH_BIAS) {
            /*The bias is the signed low half of zaColor, the sum clamps to 0-0xffff like the depth itself*/
            addbyte(0x41); /*MOVSX EBX, word params->zaColor*/
            addbyte(0x0f);
            addbyte(0xbf);
            addbyte(0x9f);
            addlong(offsetof(voodoo_params_t, zaColor));
            addbyte(0x41); /*ADD R14D, EBX*/
            addbyte(0x01);
            addbyte(0xde);
            block_pos = codegen_range_check(code_block, block_pos, 14, 0xffff, &bias_edge);
        }
    }
    if (depth_tested) {
        if (params->fbzMode & FBZ_DEPTH_SOURCE) {
            addbyte(0x41); /*MOVZX EAX, word params->zaColor*/
            addbyte(0x0f);
            addbyte(0xb7);
            addbyte(0x87);
            addlong(offsetof(voodoo_params_t, zaColor));
            addbyte(0x66); /*CMP AX, word [R12+aux_x*2]*/
            addbyte(0x43);
            addbyte(0x3b);
            addbyte(0x04);
            addbyte(0x44 | ((aux_x & 7) << 3));
        } else {
            addbyte(0x66); /*CMP R14W, word [R12+aux_x*2]*/
            addbyte(0x47);
            addbyte(0x3b);
            addbyte(0x34);
            addbyte(0x44 | ((aux_x & 7) << 3));
        }
        if (depthop == DEPTHOP_LESSTHAN) {
            addbyte(0x0f); /*JAE skip*/
            addbyte(0x83);
            z_skip_pos = block_pos;
            addlong(0);
        } else if (depthop == DEPTHOP_EQUAL) {
            addbyte(0x0f); /*JNE skip*/
            addbyte(0x85);
            z_skip_pos = block_pos;
            addlong(0);
        } else if (depthop == DEPTHOP_LESSTHANEQUAL) {
            addbyte(0x0f); /*JA skip*/
            addbyte(0x87);
            z_skip_pos = block_pos;
            addlong(0);
        } else if (depthop == DEPTHOP_GREATERTHAN) {
            addbyte(0x0f); /*JBE skip*/
            addbyte(0x86);
            z_skip_pos = block_pos;
            addlong(0);
        } else if (depthop == DEPTHOP_NOTEQUAL) {
            addbyte(0x0f); /*JE skip*/
            addbyte(0x84);
            z_skip_pos = block_pos;
            addlong(0);
        } else if (depthop == DEPTHOP_GREATERTHANEQUAL) {
            addbyte(0x0f); /*JB skip*/
            addbyte(0x82);
            z_skip_pos = block_pos;
            addlong(0);
        } else
            fatal("Bad depth_op\n");
    } else if ((params->fbzMode & FBZ_DEPTH_ENABLE) && (depthop == DEPTHOP_NEVER)) {
        /*Every pixel fails. A bare RET here would skip the epilogue and
          return with the saved registers still on the stack.*/
        addbyte(0xe9); /*JMP skip*/
        z_skip_pos = block_pos;
        addlong(0);
    }

    /*XMM0 = colour*/
    /*XMM2 = 0 (for unpacking)*/

    /*RDI = state, R15 = params*/

    if (only_tmu0) {
        /*TMU0 only sampling local colour or only one TMU, only sample TMU0*/
        block_pos = codegen_texture_fetch(code_block, voodoo, params, state, block_pos, 0, 0, &fetch_edges[0]);

        if (tex_alpha_used) {
            addbyte(0x66); /*PEXTRW EAX, XMM0, 3*/
            addbyte(0x0f);
            addbyte(0xc5);
            addbyte(0xc0);
            addbyte(0x03);
            addbyte(0x89); /*MOV state->tex_a[RDI], EAX*/
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, tex_a));
        }
    } else if (only_tmu1) {
        /*TMU0 in pass-through mode, only sample TMU1*/
        block_pos = codegen_texture_fetch(code_block, voodoo, params, state, block_pos, 1, 0, &fetch_edges[1]);

        if (tex_alpha_used) {
            addbyte(0x66); /*PEXTRW EAX, XMM0, 3*/
            addbyte(0x0f);
            addbyte(0xc5);
            addbyte(0xc0);
            addbyte(0x03);
            addbyte(0x89); /*MOV state->tex_a[RDI], EAX*/
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, tex_a));
        }
    } else {
        block_pos = codegen_texture_fetch(code_block, voodoo, params, state, block_pos, 1, 1, &fetch_edges[1]);

        addbyte(0x66); /*MOVDQA XMM3, XMM0*/
        addbyte(0x0f);
        addbyte(0x6f);
        addbyte(0xd8);
        if ((tc_sub_clocal_1 || tca_sub_clocal_1) && tex_alpha_used_1) {
            /*The colour combine also changes the alpha lane of XMM3, keep the texel for the alpha combine or to restore the alpha*/
            addbyte(0x66); /*PEXTRW R8D, XMM0, 3*/
            addbyte(0x44);
            addbyte(0x0f);
            addbyte(0xc5);
            addbyte(0xc0);
            addbyte(0x03);
        }
        if ((params->textureMode[1] & TEXTUREMODE_TRILINEAR) && (tc_sub_clocal_1 || tca_sub_clocal_1)) {
            addbyte(0x8b); /*MOV EAX, state->lod*/
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, lod));
            if (!tc_reverse_blend_1) {
                addbyte(0xbb); /*MOV EBX, 1*/
                addlong(1);
            } else {
                addbyte(0x31); /*XOR EBX, EBX*/
                addbyte(0xdb);
            }
            addbyte(0x83); /*AND EAX, 1*/
            addbyte(0xe0);
            addbyte(1);
            if (!tca_reverse_blend_1) {
                addbyte(0xb9); /*MOV ECX, 1*/
                addlong(1);
            } else {
                addbyte(0x31); /*XOR ECX, ECX*/
                addbyte(0xc9);
            }
            addbyte(0x31); /*XOR EBX, EAX*/
            addbyte(0xc3);
            addbyte(0x31); /*XOR ECX, EAX*/
            addbyte(0xc1);
            addbyte(0xc1); /*SHL EBX, 4*/
            addbyte(0xe3);
            addbyte(4);
            /*EBX = tc_reverse_blend, ECX=tca_reverse_blend*/
        }
        if (tc_sub_clocal_1) {
            switch (tc_mselect_1) {
                case TC_MSELECT_ZERO:
                    addbyte(0x66); /*PXOR XMM0, XMM0*/
                    addbyte(0x0f);
                    addbyte(0xef);
                    addbyte(0xc0);
                    break;
                case TC_MSELECT_CLOCAL:
                    addbyte(0xf3); /*MOVQ XMM0, XMM3*/
                    addbyte(0x0f);
                    addbyte(0x7e);
                    addbyte(0xc3);
                    break;
                case TC_MSELECT_AOTHER:
                    addbyte(0x66); /*PXOR XMM0, XMM0*/
                    addbyte(0x0f);
                    addbyte(0xef);
                    addbyte(0xc0);
                    break;
                case TC_MSELECT_ALOCAL:
                    addbyte(0xf2); /*PSHUFLW XMM0, XMM3, 0xff*/
                    addbyte(0x0f);
                    addbyte(0x70);
                    addbyte(0xc3);
                    addbyte(0xff);
                    break;
                case TC_MSELECT_DETAIL:
                    addbyte(0xb8); /*MOV EAX, params->detail_bias[1]*/
                    addlong(params->detail_bias[1]);
                    addbyte(0x2b); /*SUB EAX, state->lod*/
                    addbyte(0x87);
                    addlong(offsetof(voodoo_state_t, lod));
                    addbyte(0xba); /*MOV EDX, params->detail_max[1]*/
                    addlong(params->detail_max[1]);
                    addbyte(0xc1); /*SHL EAX, params->detail_scale[1]*/
                    addbyte(0xe0);
                    addbyte(params->detail_scale[1]);
                    addbyte(0x39); /*CMP EAX, EDX*/
                    addbyte(0xd0);
                    addbyte(0x0f); /*CMOVNL EAX, EDX*/
                    addbyte(0x4d);
                    addbyte(0xc2);
                    addbyte(0x66); /*MOVD XMM0, EAX*/
                    addbyte(0x0f);
                    addbyte(0x6e);
                    addbyte(0xc0);
                    addbyte(0xf2); /*PSHUFLW XMM0, XMM0, 0*/
                    addbyte(0x0f);
                    addbyte(0x70);
                    addbyte(0xc0);
                    addbyte(0);
                    break;
                case TC_MSELECT_LOD_FRAC:
                    addbyte(0x66); /*MOVD XMM0, state->lod_frac[1]*/
                    addbyte(0x0f);
                    addbyte(0x6e);
                    addbyte(0x87);
                    addlong(offsetof(voodoo_state_t, lod_frac[1]));
                    addbyte(0xf2); /*PSHUFLW XMM0, XMM0, 0*/
                    addbyte(0x0f);
                    addbyte(0x70);
                    addbyte(0xc0);
                    addbyte(0);
                    break;
            }
            if (params->textureMode[1] & TEXTUREMODE_TRILINEAR) {
                addbyte(0x66); /*PXOR XMM0, xmm_00_ff_w[RBX]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xef);
                addbyte(0x84);
                addbyte(0x1a);
                addlong(VOODOO_CONST(xmm_00_ff_w));
            } else if (!tc_reverse_blend_1) {
                addbyte(0x66); /*PXOR XMM0, xmm_ff_w*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xef);
                addbyte(0x82);
                addlong(VOODOO_CONST(&xmm_ff_w));
            }
            addbyte(0x66); /*PADDW XMM0, xmm_01_w*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0xfd);
            addbyte(0x82);
            addlong(VOODOO_CONST(&xmm_01_w));
            /*Negate before the multiply, so the shift rounds like (-clocal * factor) >> 8*/
            addbyte(0x66); /*MOVDQA XMM1, XMM2*/
            addbyte(0x0f);
            addbyte(0x6f);
            addbyte(0xca);
            addbyte(0x66); /*PSUBW XMM1, XMM3*/
            addbyte(0x0f);
            addbyte(0xf9);
            addbyte(0xcb);
            block_pos = codegen_scale(code_block, block_pos, 1, 0, 1);
            if (tc_add_clocal_1) {
                addbyte(0x66); /*PADDW XMM1, XMM3*/
                addbyte(0x0f);
                addbyte(0xfd);
                addbyte(0xcb);
            } else if (tc_add_alocal_1) {
                addbyte(0xf2); /*PSHUFLW XMM0, XMM3, 0xff*/
                addbyte(0x0f);
                addbyte(0x70);
                addbyte(0xc3);
                addbyte(0xff);
                addbyte(0x66); /*PADDW XMM1, XMM0*/
                addbyte(0x0f);
                addbyte(0xfd);
                addbyte(0xc8);
            }
            addbyte(0x66); /*MOVDQA XMM3, XMM1*/
            addbyte(0x0f);
            addbyte(0x6f);
            addbyte(0xd9);
            /*clocal - (clocal * factor >> 8) needs no clamp, unless the factor is not one, for detail textures*/
            block_pos = codegen_clamp(code_block, block_pos, 3, !tc_add_clocal_1 || tc_mselect_1 >= TC_MSELECT_DETAIL, tc_mselect_1 >= TC_MSELECT_DETAIL);
            if (!tca_sub_clocal_1 && tex_alpha_used_1) {
                /*Without an alpha combine TMU1 passes its texel alpha on unchanged*/
                addbyte(0x66); /*PINSRW XMM3, R8D, 3*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xc4);
                addbyte(0xd8);
                addbyte(0x03);
            }
        }

        if (tca_sub_clocal_1 && tex_alpha_used_1) {
            addbyte(0x44); /*MOV EBX, R8D*/
            addbyte(0x89);
            addbyte(0xc3);
            switch (tca_mselect_1) {
                case TCA_MSELECT_ZERO:
                    addbyte(0x31); /*XOR EAX, EAX*/
                    addbyte(0xc0);
                    break;
                case TCA_MSELECT_CLOCAL:
                    addbyte(0x89); /*MOV EAX, EBX*/
                    addbyte(0xd8);
                    break;
                case TCA_MSELECT_AOTHER:
                    addbyte(0x31); /*XOR EAX, EAX*/
                    addbyte(0xc0);
                    break;
                case TCA_MSELECT_ALOCAL:
                    addbyte(0x89); /*MOV EAX, EBX*/
                    addbyte(0xd8);
                    break;
                case TCA_MSELECT_DETAIL:
                    addbyte(0xb8); /*MOV EAX, params->detail_bias[1]*/
                    addlong(params->detail_bias[1]);
                    addbyte(0x2b); /*SUB EAX, state->lod*/
                    addbyte(0x87);
                    addlong(offsetof(voodoo_state_t, lod));
                    addbyte(0xba); /*MOV EDX, params->detail_max[1]*/
                    addlong(params->detail_max[1]);
                    addbyte(0xc1); /*SHL EAX, params->detail_scale[1]*/
                    addbyte(0xe0);
                    addbyte(params->detail_scale[1]);
                    addbyte(0x39); /*CMP EAX, EDX*/
                    addbyte(0xd0);
                    addbyte(0x0f); /*CMOVNL EAX, EDX*/
                    addbyte(0x4d);
                    addbyte(0xc2);
                    break;
                case TCA_MSELECT_LOD_FRAC:
                    addbyte(0x8b); /*MOV EAX, state->lod_frac[1]*/
                    addbyte(0x87);
                    addlong(offsetof(voodoo_state_t, lod_frac[1]));
                    break;
            }
            if (params->textureMode[1] & TEXTUREMODE_TRILINEAR) {
                addbyte(0x41); /*XOR EAX, i_00_ff_w[RCX*4]*/
                addbyte(0x33);
                addbyte(0x84);
                addbyte(0x8a);
                addlong(VOODOO_CONST(i_00_ff_w));
            } else if (!tca_reverse_blend_1) {
                addbyte(0x35); /*XOR EAX, 0xff*/
                addlong(0xff);
            }
            addbyte(0x83); /*ADD EAX, 1*/
            addbyte(0xc0);
            addbyte(1);
            addbyte(0x0f); /*IMUL EAX, EBX*/
            addbyte(0xaf);
            addbyte(0xc3);
            addbyte(0xb9); /*MOV ECX, 0xff*/
            addlong(0xff);
            addbyte(0xf7); /*NEG EAX*/
            addbyte(0xd8);
            addbyte(0xc1); /*SAR EAX, 8*/
            addbyte(0xf8);
            addbyte(8);
            if (tca_add_clocal_1 || tca_add_alocal_1) {
                addbyte(0x01); /*ADD EAX, EBX*/
                addbyte(0xd8);
            }
            addbyte(0x31); /*XOR EDX, EDX*/
            addbyte(0xd2);
            addbyte(0x85); /*TEST EAX, EAX*/
            addbyte(0xc0);
            addbyte(0x0f); /*CMOVS EAX, EDX*/
            addbyte(0x48);
            addbyte(0xc2);
            addbyte(0x39); /*CMP ECX, EAX*/
            addbyte(0xc1);
            addbyte(0x0f); /*CMOVA ECX, EAX*/
            addbyte(0x47);
            addbyte(0xc8);
            addbyte(0x66); /*PINSRW XMM3, ECX, 3*/
            addbyte(0x0f);
            addbyte(0xc4);
            addbyte(0xd9);
            addbyte(3);
        }

        block_pos = codegen_texture_fetch(code_block, voodoo, params, state, block_pos, 0, 1, &fetch_edges[0]);

        if (params->textureMode[0] & TEXTUREMODE_TRILINEAR) {
            addbyte(0x8b); /*MOV EAX, state->lod*/
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, lod));
            if (!tc_reverse_blend) {
                addbyte(0xbb); /*MOV EBX, 1*/
                addlong(1);
            } else {
                addbyte(0x31); /*XOR EBX, EBX*/
                addbyte(0xdb);
            }
            addbyte(0x83); /*AND EAX, 1*/
            addbyte(0xe0);
            addbyte(1);
            if (!tca_reverse_blend) {
                addbyte(0xb9); /*MOV ECX, 1*/
                addlong(1);
            } else {
                addbyte(0x31); /*XOR ECX, ECX*/
                addbyte(0xc9);
            }
            addbyte(0x31); /*XOR EBX, EAX*/
            addbyte(0xc3);
            addbyte(0x31); /*XOR ECX, EAX*/
            addbyte(0xc1);
            addbyte(0xc1); /*SHL EBX, 4*/
            addbyte(0xe3);
            addbyte(4);
            /*EBX = tc_reverse_blend, ECX=tca_reverse_blend*/
        }

        /*A factor of 256, the multiplication and the shift leave the value as it is*/
        const int tc_factor_one  = tc_mselect == TC_MSELECT_ZERO && !tc_reverse_blend && !(params->textureMode[0] & TEXTUREMODE_TRILINEAR);
        const int tca_factor_one = tca_mselect == TCA_MSELECT_ZERO && !tca_reverse_blend && !(params->textureMode[0] & TEXTUREMODE_TRILINEAR);

        /*XMM0 = TMU0 output, XMM3 = TMU1 output*/

        if (tc_zero_other) {
            addbyte(0x66); /*PXOR XMM1, XMM1*/
            addbyte(0x0f);
            addbyte(0xef);
            addbyte(0xc9);
        } else {
            addbyte(0x66); /*MOVDQA XMM1, XMM3*/
            addbyte(0x0f);
            addbyte(0x6f);
            addbyte(0xcb);
        }
        if (tc_sub_clocal) {
            addbyte(0x66); /*PSUBW XMM1, XMM0*/
            addbyte(0x0f);
            addbyte(0xf9);
            addbyte(0xc8);
        }

        if (!tc_factor_one) {
            switch (tc_mselect) {
                case TC_MSELECT_ZERO:
                    addbyte(0x66); /*PXOR XMM4, XMM4*/
                    addbyte(0x0f);
                    addbyte(0xef);
                    addbyte(0xe4);
                    break;
                case TC_MSELECT_CLOCAL:
                    addbyte(0x66); /*MOVDQA XMM4, XMM0*/
                    addbyte(0x0f);
                    addbyte(0x6f);
                    addbyte(0xe0);
                    break;
                case TC_MSELECT_AOTHER:
                    addbyte(0xf2); /*PSHUFLW XMM4, XMM3, 3, 3, 3, 3*/
                    addbyte(0x0f);
                    addbyte(0x70);
                    addbyte(0xe3);
                    addbyte(0xff);
                    break;
                case TC_MSELECT_ALOCAL:
                    addbyte(0xf2); /*PSHUFLW XMM4, XMM0, 3, 3, 3, 3*/
                    addbyte(0x0f);
                    addbyte(0x70);
                    addbyte(0xe0);
                    addbyte(0xff);
                    break;
                case TC_MSELECT_DETAIL:
                    addbyte(0xb8); /*MOV EAX, params->detail_bias[0]*/
                    addlong(params->detail_bias[0]);
                    addbyte(0x2b); /*SUB EAX, state->lod*/
                    addbyte(0x87);
                    addlong(offsetof(voodoo_state_t, lod));
                    addbyte(0xba); /*MOV EDX, params->detail_max[0]*/
                    addlong(params->detail_max[0]);
                    addbyte(0xc1); /*SHL EAX, params->detail_scale[0]*/
                    addbyte(0xe0);
                    addbyte(params->detail_scale[0]);
                    addbyte(0x39); /*CMP EAX, EDX*/
                    addbyte(0xd0);
                    addbyte(0x0f); /*CMOVNL EAX, EDX*/
                    addbyte(0x4d);
                    addbyte(0xc2);
                    addbyte(0x66); /*MOVD XMM4, EAX*/
                    addbyte(0x0f);
                    addbyte(0x6e);
                    addbyte(0xe0);
                    addbyte(0xf2); /*PSHUFLW XMM4, XMM4, 0*/
                    addbyte(0x0f);
                    addbyte(0x70);
                    addbyte(0xe4);
                    addbyte(0);
                    break;
                case TC_MSELECT_LOD_FRAC:
                    addbyte(0x66); /*MOVD XMM4, state->lod_frac[0]*/
                    addbyte(0x0f);
                    addbyte(0x6e);
                    addbyte(0xa7);
                    addlong(offsetof(voodoo_state_t, lod_frac[0]));
                    addbyte(0xf2); /*PSHUFLW XMM4, XMM4, 0*/
                    addbyte(0x0f);
                    addbyte(0x70);
                    addbyte(0xe4);
                    addbyte(0);
                    break;
            }
            if (params->textureMode[0] & TEXTUREMODE_TRILINEAR) {
                addbyte(0x66); /*PXOR XMM4, xmm_00_ff_w[RBX]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xef);
                addbyte(0xa4);
                addbyte(0x1a);
                addlong(VOODOO_CONST(xmm_00_ff_w));
            } else if (!tc_reverse_blend) {
                addbyte(0x66); /*PXOR XMM4, xmm_ff_w*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xef);
                addbyte(0xa2);
                addlong(VOODOO_CONST(&xmm_ff_w));
            }
            addbyte(0x66); /*PADDW XMM4, xmm_01_w*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0xfd);
            addbyte(0xa2);
            addlong(VOODOO_CONST(&xmm_01_w));
            block_pos = codegen_scale(code_block, block_pos, 1, 4, tc_sub_clocal || tc_mselect >= TC_MSELECT_DETAIL);
        }
        if (tc_add_clocal) {
            addbyte(0x66); /*PADDW XMM1, XMM0*/
            addbyte(0x0f);
            addbyte(0xfd);
            addbyte(0xc8);
        } else if (tc_add_alocal) {
            addbyte(0xf2); /*PSHUFLW XMM4, XMM0, 3, 3, 3, 3*/
            addbyte(0x0f);
            addbyte(0x70);
            addbyte(0xe0);
            addbyte(0xff);
            addbyte(0x66); /*PADDW XMM1, XMM4*/
            addbyte(0x0f);
            addbyte(0xfd);
            addbyte(0xcc);
        }

        /*(other - clocal) * factor + clocal needs no clamp either*/
        if (tc_invert_output) {
            addbyte(0x66); /*PACKUSWB XMM1, XMM1*/
            addbyte(0x0f);
            addbyte(0x67);
            addbyte(0xc9);
            addbyte(0x66); /*PXOR XMM1, xmm_ff_b*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0xef);
            addbyte(0x8a);
            addlong(VOODOO_CONST(&xmm_ff_b));
            addbyte(0x66); /*PUNPCKLBW XMM1, XMM2*/
            addbyte(0x0f);
            addbyte(0x60);
            addbyte(0xca);
        } else if (tc_mselect >= TC_MSELECT_DETAIL || (tc_sub_clocal && !tc_add_clocal && tc_add_alocal)) {
            block_pos = codegen_clamp(code_block, block_pos, 1, 1, 1);
        } else {
            block_pos = codegen_clamp(code_block, block_pos, 1, tc_sub_clocal && !tc_add_clocal, !tc_sub_clocal && (tc_add_clocal || tc_add_alocal));
        }

        if (tex_alpha_used) {
            if (tca_zero_other) {
                addbyte(0x31); /*XOR EAX, EAX*/
                addbyte(0xc0);
            } else {
                addbyte(0x66); /*PEXTRW EAX, XMM3, 3*/
                addbyte(0x0f);
                addbyte(0xc5);
                addbyte(0xc3);
                addbyte(0x03);
            }
            if (tca_sub_clocal) {
                addbyte(0x66); /*PEXTRW EBX, XMM0, 3*/
                addbyte(0x0f);
                addbyte(0xc5);
                addbyte(0xd8);
                addbyte(0x03);
                addbyte(0x29); /*SUB EAX, EBX*/
                addbyte(0xd8);
            }
            if (!tca_factor_one) {
                switch (tca_mselect) {
                    case TCA_MSELECT_ZERO:
                        addbyte(0x31); /*XOR EBX, EBX*/
                        addbyte(0xdb);
                        break;
                    case TCA_MSELECT_CLOCAL:
                        addbyte(0x66); /*PEXTRW EBX, XMM0, 3*/
                        addbyte(0x0f);
                        addbyte(0xc5);
                        addbyte(0xd8);
                        addbyte(0x03);
                        break;
                    case TCA_MSELECT_AOTHER:
                        addbyte(0x66); /*PEXTRW EBX, XMM3, 3*/
                        addbyte(0x0f);
                        addbyte(0xc5);
                        addbyte(0xdb);
                        addbyte(0x03);
                        break;
                    case TCA_MSELECT_ALOCAL:
                        addbyte(0x66); /*PEXTRW EBX, XMM0, 3*/
                        addbyte(0x0f);
                        addbyte(0xc5);
                        addbyte(0xd8);
                        addbyte(0x03);
                        break;
                    case TCA_MSELECT_DETAIL:
                        addbyte(0xbb); /*MOV EBX, params->detail_bias[0]*/
                        addlong(params->detail_bias[0]);
                        addbyte(0x2b); /*SUB EBX, state->lod*/
                        addbyte(0x9f);
                        addlong(offsetof(voodoo_state_t, lod));
                        addbyte(0xba); /*MOV EDX, params->detail_max[0]*/
                        addlong(params->detail_max[0]);
                        addbyte(0xc1); /*SHL EBX, params->detail_scale[0]*/
                        addbyte(0xe3);
                        addbyte(params->detail_scale[0]);
                        addbyte(0x39); /*CMP EBX, EDX*/
                        addbyte(0xd3);
                        addbyte(0x0f); /*CMOVNL EBX, EDX*/
                        addbyte(0x4d);
                        addbyte(0xda);
                        break;
                    case TCA_MSELECT_LOD_FRAC:
                        addbyte(0x8b); /*MOV EBX, state->lod_frac[0]*/
                        addbyte(0x9f);
                        addlong(offsetof(voodoo_state_t, lod_frac[0]));
                        break;
                }
                if (params->textureMode[0] & TEXTUREMODE_TRILINEAR) {
                    addbyte(0x41); /*XOR EBX, i_00_ff_w[RCX*4]*/
                    addbyte(0x33);
                    addbyte(0x9c);
                    addbyte(0x8a);
                    addlong(VOODOO_CONST(i_00_ff_w));
                } else if (!tca_reverse_blend) {
                    addbyte(0x81); /*XOR EBX, 0xFF*/
                    addbyte(0xf3);
                    addlong(0xff);
                }

                addbyte(0x83); /*ADD EBX, 1*/
                addbyte(0xc3);
                addbyte(1);
                addbyte(0x0f); /*IMUL EAX, EBX*/
                addbyte(0xaf);
                addbyte(0xc3);
                addbyte(0x31); /*XOR EDX, EDX*/
                addbyte(0xd2);
                addbyte(0xc1); /*SAR EAX, 8*/
                addbyte(0xf8);
                addbyte(8);
            } else {
                addbyte(0x31); /*XOR EDX, EDX*/
                addbyte(0xd2);
                addbyte(0x85); /*TEST EAX, EAX*/
                addbyte(0xc0);
            }
            if (tca_add_clocal || tca_add_alocal) {
                addbyte(0x66); /*PEXTRW EBX, XMM0, 3*/
                addbyte(0x0f);
                addbyte(0xc5);
                addbyte(0xd8);
                addbyte(0x03);
                addbyte(0x01); /*ADD EAX, EBX*/
                addbyte(0xd8);
            }
            addbyte(0x0f); /*CMOVS EAX, EDX*/
            addbyte(0x48);
            addbyte(0xc2);
            addbyte(0xba); /*MOV EDX, 0xff*/
            addlong(0xff);
            addbyte(0x3d); /*CMP EAX, 0xff*/
            addlong(0xff);
            addbyte(0x0f); /*CMOVA EAX, EDX*/
            addbyte(0x47);
            addbyte(0xc2);
            if (tca_invert_output) {
                addbyte(0x35); /*XOR EAX, 0xff*/
                addlong(0xff);
            }

            addbyte(0x89); /*MOV state->tex_a[EDI], EAX*/
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, tex_a));
        }

        addbyte(0x66); /*MOVDQA XMM0, XMM1*/
        addbyte(0x0f);
        addbyte(0x6f);
        addbyte(0xc1);
    }
    if (cc_mselect == CC_MSELECT_TEXRGB) {
        addbyte(0x66); /*MOVDQA XMM4, XMM0*/
        addbyte(0x0f);
        addbyte(0x6f);
        addbyte(0xe0);
    }

    if ((params->fbzMode & FBZ_CHROMAKEY)) {
        switch (_rgb_sel) {
            case CC_LOCALSELECT_ITER_RGB:
                rgba_used = 1;
                block_pos = codegen_iterated_rgb(code_block, block_pos, 0);
                addbyte(0x66); /*MOVD EAX, XMM0*/
                addbyte(0x0f);
                addbyte(0x7e);
                addbyte(0xc0);
                break;
            case CC_LOCALSELECT_COLOR1:
                addbyte(0x41); /*MOV EAX, params->color1*/
                addbyte(0x8b);
                addbyte(0x87);
                addlong(offsetof(voodoo_params_t, color1));
                break;
            case CC_LOCALSELECT_TEX:
                addbyte(0x66); /*MOVDQA XMM3, XMM0*/
                addbyte(0x0f);
                addbyte(0x6f);
                addbyte(0xd8);
                addbyte(0x66); /*PACKUSWB XMM3, XMM3*/
                addbyte(0x0f);
                addbyte(0x67);
                addbyte(0xdb);
                addbyte(0x66); /*MOVD EAX, XMM3*/
                addbyte(0x0f);
                addbyte(0x7e);
                addbyte(0xd8);
                break;
        }
        addbyte(0x41); /*MOV EBX, params->chromaKey*/
        addbyte(0x8b);
        addbyte(0x9f);
        addlong(offsetof(voodoo_params_t, chromaKey));
        addbyte(0x31); /*XOR EBX, EAX*/
        addbyte(0xc3);
        addbyte(0x81); /*AND EBX, 0xffffff*/
        addbyte(0xe3);
        addlong(0xffffff);
        addbyte(0x0f); /*JE skip*/
        addbyte(0x84);
        chroma_skip_pos = block_pos;
        addlong(0);
    }

    if (voodoo->trexInit1[0] & (1 << 18)) {
        addbyte(0xb8); /*MOV EAX, tmuConfig*/
        addlong(voodoo->tmuConfig);
        addbyte(0x66); /*MOVD XMM0, EAX*/
        addbyte(0x0f);
        addbyte(0x6e);
        addbyte(0xc0);
        addbyte(0x66); /*PUNPCKLBW XMM0, XMM2*/
        addbyte(0x0f);
        addbyte(0x60);
        addbyte(0xc2);
    }

    if (alpha_used) {
        const int cca_scaled   = !(cca_mselect == CCA_MSELECT_ZERO && !cca_reverse_blend);
        const int a_local_used = cca_sub_clocal || cca_add || (cca_scaled && (cca_mselect == CCA_MSELECT_ALOCAL || cca_mselect == CCA_MSELECT_ALOCAL2))
            || cc_mselect == CC_MSELECT_ALOCAL || cc_add == CC_ADD_ALOCAL;

        /*EBX = a_other*/
        switch (a_sel) {
            case A_SEL_ITER_A:
                rgba_used = 1;
                addbyte(0x8b); /*MOV EBX, state->ia*/
                addbyte(0x9f);
                addlong(offsetof(voodoo_state_t, ia));
                addbyte(0x31); /*XOR EAX, EAX*/
                addbyte(0xc0);
                addbyte(0xba); /*MOV EDX, 0xff*/
                addlong(0xff);
                addbyte(0xc1); /*SAR EBX, 12*/
                addbyte(0xfb);
                addbyte(12);
                addbyte(0x0f); /*CMOVS EBX, EAX*/
                addbyte(0x48);
                addbyte(0xd8);
                addbyte(0x39); /*CMP EBX, EDX*/
                addbyte(0xd3);
                addbyte(0x0f); /*CMOVA EBX, EDX*/
                addbyte(0x47);
                addbyte(0xda);
                break;
            case A_SEL_TEX:
                addbyte(0x8b); /*MOV EBX, state->tex_a*/
                addbyte(0x9f);
                addlong(offsetof(voodoo_state_t, tex_a));
                break;
            case A_SEL_COLOR1:
                addbyte(0x41); /*MOVZX EBX, byte params->color1 >> 24*/
                addbyte(0x0f);
                addbyte(0xb6);
                addbyte(0x9f);
                addlong(offsetof(voodoo_params_t, color1) + 3);
                break;
            default:
                addbyte(0x31); /*XOR EBX, EBX*/
                addbyte(0xdb);
                break;
        }
        if (params->fbzMode & FBZ_ALPHA_MASK) {
            addbyte(0xf7); /*TEST EBX, 1*/
            addbyte(0xc3);
            addlong(1);
            addbyte(0x0f); /* JZ amask_skip_pos */
            addbyte(0x84);
            amask_skip_pos = block_pos;
            addlong(0);
        }
        if (a_local_used) {
            /*ECX = a_local*/
            switch (cca_localselect) {
                case CCA_LOCALSELECT_ITER_A:
                    if (a_sel == A_SEL_ITER_A) {
                        addbyte(0x89); /*MOV ECX, EBX*/
                        addbyte(0xd9);
                    } else {
                        rgba_used = 1;
                        addbyte(0x8b); /*MOV ECX, state->ia*/
                        addbyte(0x8f);
                        addlong(offsetof(voodoo_state_t, ia));
                        addbyte(0x31); /*XOR EAX, EAX*/
                        addbyte(0xc0);
                        addbyte(0xba); /*MOV EDX, 0xff*/
                        addlong(0xff);
                        addbyte(0xc1); /*SAR ECX, 12*/
                        addbyte(0xf9);
                        addbyte(12);
                        addbyte(0x0f); /*CMOVS ECX, EAX*/
                        addbyte(0x48);
                        addbyte(0xc8);
                        addbyte(0x39); /*CMP ECX, EDX*/
                        addbyte(0xd1);
                        addbyte(0x0f); /*CMOVA ECX, EDX*/
                        addbyte(0x47);
                        addbyte(0xca);
                    }
                    break;
                case CCA_LOCALSELECT_COLOR0:
                    addbyte(0x41); /*MOVZX ECX, byte params->color0 >> 24*/
                    addbyte(0x0f);
                    addbyte(0xb6);
                    addbyte(0x8f);
                    addlong(offsetof(voodoo_params_t, color0) + 3);
                    break;
                case CCA_LOCALSELECT_ITER_Z:
                    z_used = 1;
                    addbyte(0x8b); /*MOV ECX, state->z*/
                    addbyte(0x8f);
                    addlong(offsetof(voodoo_state_t, z));
                    if (a_sel != A_SEL_ITER_A) {
                        addbyte(0x31); /*XOR EAX, EAX*/
                        addbyte(0xc0);
                        addbyte(0xba); /*MOV EDX, 0xff*/
                        addlong(0xff);
                    }
                    addbyte(0xc1); /*SAR ECX, 20*/
                    addbyte(0xf9);
                    addbyte(20);
                    addbyte(0x0f); /*CMOVS ECX, EAX*/
                    addbyte(0x48);
                    addbyte(0xc8);
                    addbyte(0x39); /*CMP ECX, EDX*/
                    addbyte(0xd1);
                    addbyte(0x0f); /*CMOVA ECX, EDX*/
                    addbyte(0x47);
                    addbyte(0xca);
                    break;

                default:
                    addbyte(0xb9); /*MOV ECX, 0xff*/
                    addlong(0xff);
                    break;
            }
        }

        if (cca_zero_other) {
            addbyte(0x31); /*XOR EDX, EDX*/
            addbyte(0xd2);
        } else {
            addbyte(0x89); /*MOV EDX, EBX*/
            addbyte(0xda);
        }

        if (cca_sub_clocal) {
            addbyte(0x29); /*SUB EDX, ECX*/
            addbyte(0xca);
        }
    }

    if (cc_sub_clocal || cc_mselect == 1 || cc_add == 1) {
        /*XMM1 = local*/
        if (!cc_localselect_override) {
            if (cc_localselect) {
                addbyte(0x66); /*MOVD XMM1, dword params->color0*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0x6e);
                addbyte(0x8f);
                addlong(offsetof(voodoo_params_t, color0));
            } else {
                rgba_used = 1;
                block_pos = codegen_iterated_rgb(code_block, block_pos, 1);
            }
        } else {
            int iterated_jump_pos;

            addbyte(0xf6); /*TEST state->tex_a, 0x80*/
            addbyte(0x87);
            addlong(offsetof(voodoo_state_t, tex_a));
            addbyte(0x80);
            addbyte(0x74); /*JZ !cc_localselect*/
            addbyte(9 + 2);
            addbyte(0x66); /*MOVD XMM1, dword params->color0*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0x8f);
            addlong(offsetof(voodoo_params_t, color0));
            addbyte(0xeb); /*JMP +*/
            iterated_jump_pos = block_pos;
            addbyte(0);
            /*!cc_localselect:*/
            rgba_used = 1;
            block_pos = codegen_iterated_rgb(code_block, block_pos, 1);
            code_block[iterated_jump_pos] = (block_pos - iterated_jump_pos) - 1;
        }
        addbyte(0x66); /*PUNPCKLBW XMM1, XMM2*/
        addbyte(0x0f);
        addbyte(0x60);
        addbyte(0xca);
    }
    if (!cc_zero_other) {
        if (_rgb_sel == CC_LOCALSELECT_ITER_RGB) {
            rgba_used = 1;
            block_pos = codegen_iterated_rgb(code_block, block_pos, 0);
            addbyte(0x66); /*PUNPCKLBW XMM0, XMM2*/
            addbyte(0x0f);
            addbyte(0x60);
            addbyte(0xc2);
        } else if (_rgb_sel == CC_LOCALSELECT_TEX) {
#if 0
                        addbyte(0xf3); /*MOVDQU XMM0, state->tex_b*/
                        addbyte(0x0f);
                        addbyte(0x6f);
                        addbyte(0x87);
                        addlong(offsetof(voodoo_state_t, tex_b));
                        addbyte(0x66); /*PACKSSDW XMM0, XMM0*/
                        addbyte(0x0f);
                        addbyte(0x6b);
                        addbyte(0xc0);
                        addbyte(0x66); /*PACKUSWB XMM0, XMM0*/
                        addbyte(0x0f);
                        addbyte(0x67);
                        addbyte(0xc0);
#endif
        } else if (_rgb_sel == CC_LOCALSELECT_COLOR1) {
            addbyte(0x66); /*MOVD XMM0, dword params->color1*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0x87);
            addlong(offsetof(voodoo_params_t, color1));
            addbyte(0x66); /*PUNPCKLBW XMM0, XMM2*/
            addbyte(0x0f);
            addbyte(0x60);
            addbyte(0xc2);
        } else {
            /*MOVD XMM0, src_r*/
        }
        if (cc_sub_clocal) {
            addbyte(0x66); /*PSUBW XMM0, XMM1*/
            addbyte(0x0f);
            addbyte(0xf9);
            addbyte(0xc1);
        }
    } else {
        addbyte(0x66); /*PXOR XMM0, XMM0*/
        addbyte(0x0f);
        addbyte(0xef);
        addbyte(0xc0);
        if (cc_sub_clocal) {
            addbyte(0x66); /*PSUBW XMM0, XMM1*/
            addbyte(0x0f);
            addbyte(0xf9);
            addbyte(0xc1);
        }
    }

    if (alpha_used) {
        if (!(cca_mselect == 0 && cca_reverse_blend == 0)) {
            switch (cca_mselect) {
                case CCA_MSELECT_ALOCAL:
                    addbyte(0x89); /*MOV EAX, ECX*/
                    addbyte(0xc8);
                    break;
                case CCA_MSELECT_AOTHER:
                    addbyte(0x89); /*MOV EAX, EBX*/
                    addbyte(0xd8);
                    break;
                case CCA_MSELECT_ALOCAL2:
                    addbyte(0x89); /*MOV EAX, ECX*/
                    addbyte(0xc8);
                    break;
                case CCA_MSELECT_TEX:
                    addbyte(0x0f); /*MOVZX EAX, state->tex_a*/
                    addbyte(0xb6);
                    addbyte(0x87);
                    addlong(offsetof(voodoo_state_t, tex_a));
                    break;

                case CCA_MSELECT_ZERO:
                default:
                    addbyte(0x31); /*XOR EAX, EAX*/
                    addbyte(0xc0);
                    break;
            }
            if (!cca_reverse_blend) {
                addbyte(0x35); /*XOR EAX, 0xff*/
                addlong(0xff);
            }
            addbyte(0x83); /*ADD EAX, 1*/
            addbyte(0xc0);
            addbyte(1);
            addbyte(0x0f); /*IMUL EDX, EAX*/
            addbyte(0xaf);
            addbyte(0xd0);
            /*Arithmetic shift, a_other - a_local can be negative*/
            addbyte(0xc1); /*SAR EDX, 8*/
            addbyte(0xfa);
            addbyte(8);
        }
    }

    if (alpha_used) {
        addbyte(0x31); /*XOR EAX, EAX*/
        addbyte(0xc0);
    }

    if (!(cc_mselect == 0 && cc_reverse_blend == 0) && cc_mselect == CC_MSELECT_AOTHER) {
        /*XMM3 = a_other*/
        addbyte(0x66); /*MOVD XMM3, EBX*/
        addbyte(0x0f);
        addbyte(0x6e);
        addbyte(0xdb);
        addbyte(0xf2); /*PSHUFLW XMM3, XMM3, 0*/
        addbyte(0x0f);
        addbyte(0x70);
        addbyte(0xdb);
        addbyte(0x00);
    }

    if (cca_add && alpha_used) {
        addbyte(0x01); /*ADD EDX, ECX*/
        addbyte(0xca);
    }

    if (alpha_used) {
        /*a_other alone and (a_other - a_local) * factor + a_local stay between 0 and 0xff*/
        if (!cca_sub_clocal != !cca_add) {
            addbyte(0x85); /*TEST EDX, EDX*/
            addbyte(0xd2);
            addbyte(0x0f); /*CMOVS EDX, EAX*/
            addbyte(0x48);
            addbyte(0xd0);
            addbyte(0xb8); /*MOV EAX, 0xff*/
            addlong(0xff);
            addbyte(0x81); /*CMP EDX, 0xff*/
            addbyte(0xfa);
            addlong(0xff);
            addbyte(0x0f); /*CMOVA EDX, EAX*/
            addbyte(0x47);
            addbyte(0xd0);
        }
        if (cca_invert_output) {
            addbyte(0x81); /*XOR EDX, 0xff*/
            addbyte(0xf2);
            addlong(0xff);
        }
    }

    if (!(cc_mselect == 0 && cc_reverse_blend == 0)) {
        switch (cc_mselect) {
            case CC_MSELECT_ZERO:
                addbyte(0x66); /*PXOR XMM3, XMM3*/
                addbyte(0x0f);
                addbyte(0xef);
                addbyte(0xdb);
                break;
            case CC_MSELECT_CLOCAL:
                addbyte(0xf3); /*MOV XMM3, XMM1*/
                addbyte(0x0f);
                addbyte(0x7e);
                addbyte(0xd9);
                break;
            case CC_MSELECT_ALOCAL:
                addbyte(0x66); /*MOVD XMM3, ECX*/
                addbyte(0x0f);
                addbyte(0x6e);
                addbyte(0xd9);
                addbyte(0xf2); /*PSHUFLW XMM3, XMM3, 0*/
                addbyte(0x0f);
                addbyte(0x70);
                addbyte(0xdb);
                addbyte(0x00);
                break;
            case CC_MSELECT_AOTHER:
                /*Handled above*/
                break;
            case CC_MSELECT_TEX:
                addbyte(0x66); /*MOVD XMM3, dword state->tex_a*/
                addbyte(0x0f);
                addbyte(0x6e);
                addbyte(0x9f);
                addlong(offsetof(voodoo_state_t, tex_a));
                addbyte(0xf2); /*PSHUFLW XMM3, XMM3, 0*/
                addbyte(0x0f);
                addbyte(0x70);
                addbyte(0xdb);
                addbyte(0x00);
                break;
            case CC_MSELECT_TEXRGB:
                addbyte(0x66); /*MOVDQA XMM3, XMM4*/
                addbyte(0x0f);
                addbyte(0x6f);
                addbyte(0xdc);
                break;
            default:
                addbyte(0x66); /*PXOR XMM3, XMM3*/
                addbyte(0x0f);
                addbyte(0xef);
                addbyte(0xdb);
                break;
        }
        if (!cc_reverse_blend) {
            addbyte(0x66); /*PXOR XMM3, xmm_ff_w*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0xef);
            addbyte(0x9a);
            addlong(VOODOO_CONST(&xmm_ff_w));
        }
        addbyte(0x66); /*PADDW XMM3, xmm_01_w*/
        addbyte(0x41);
        addbyte(0x0f);
        addbyte(0xfd);
        addbyte(0x9a);
        addlong(VOODOO_CONST(&xmm_01_w));
        block_pos = codegen_scale(code_block, block_pos, 0, 3, cc_sub_clocal);
    }

    if (cc_add == CC_ADD_CLOCAL) {
        addbyte(0x66); /*PADDW XMM0, XMM1*/
        addbyte(0x0f);
        addbyte(0xfd);
        addbyte(0xc1);
    } else if (cc_add == CC_ADD_ALOCAL) {
        addbyte(0x66); /*MOVD XMM3, ECX*/
        addbyte(0x0f);
        addbyte(0x6e);
        addbyte(0xd9);
        addbyte(0xf2); /*PSHUFLW XMM3, XMM3, 0*/
        addbyte(0x0f);
        addbyte(0x70);
        addbyte(0xdb);
        addbyte(0x00);
        addbyte(0x66); /*PADDW XMM0, XMM3*/
        addbyte(0x0f);
        addbyte(0xfd);
        addbyte(0xc3);
    }

    /*(other - clocal) * factor + clocal stays between 0 and 0xff, other sums have to be clamped, here or by the final pack*/
    rgb_below = cc_sub_clocal && cc_add != CC_ADD_CLOCAL;
    rgb_above = cc_add == CC_ADD_ALOCAL || (cc_add == CC_ADD_CLOCAL && !cc_sub_clocal);

    if (cc_invert_output) {
        addbyte(0x66); /*PACKUSWB XMM0, XMM0*/
        addbyte(0x0f);
        addbyte(0x67);
        addbyte(0xc0);
        addbyte(0x66); /*PXOR XMM0, xmm_ff_b*/
        addbyte(0x41);
        addbyte(0x0f);
        addbyte(0xef);
        addbyte(0x82);
        addlong(VOODOO_CONST(&xmm_ff_b));
        addbyte(0x66); /*PUNPCKLBW XMM0, XMM2*/
        addbyte(0x0f);
        addbyte(0x60);
        addbyte(0xc2);
        rgb_below = rgb_above = 0;
    }

    if (voodoo_codegen_blend_used(params) && dest_afunc == AFUNC_ACOLORBEFOREFOG) {
        block_pos = codegen_clamp(code_block, block_pos, 0, rgb_below, rgb_above);
        rgb_below = rgb_above = 0;
        addbyte(0x66); /*MOVDQA XMM7, XMM0 - colbfog*/
        addbyte(0x0f);
        addbyte(0x6f);
        addbyte(0xf8);
    }

    if (params->fogMode & FOG_ENABLE) {
        block_pos = codegen_clamp(code_block, block_pos, 0, rgb_below, rgb_above);
        if (params->fogMode & FOG_CONSTANT) {
            addbyte(0x66); /*MOVD XMM3, dword params->fogColor*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0x6e);
            addbyte(0x9f);
            addlong(offsetof(voodoo_params_t, fogColor));
            addbyte(0x66); /*PUNPCKLBW XMM3, XMM2*/
            addbyte(0x0f);
            addbyte(0x60);
            addbyte(0xda);
            addbyte(0x66); /*PADDW XMM0, XMM3*/
            addbyte(0x0f);
            addbyte(0xfd);
            addbyte(0xc3);
            rgb_below = 0;
            rgb_above = 1;
        } else {
            if (!(params->fogMode & FOG_ADD)) {
                addbyte(0x66); /*MOVD XMM3, dword params->fogColor*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0x6e);
                addbyte(0x9f);
                addlong(offsetof(voodoo_params_t, fogColor));
                addbyte(0x66); /*PUNPCKLBW XMM3, XMM2*/
                addbyte(0x0f);
                addbyte(0x60);
                addbyte(0xda);
            } else {
                addbyte(0x66); /*PXOR XMM3, XMM3*/
                addbyte(0x0f);
                addbyte(0xef);
                addbyte(0xdb);
            }

            if (!(params->fogMode & FOG_MULT)) {
                addbyte(0x66); /*PSUBW XMM3, XMM0*/
                addbyte(0x0f);
                addbyte(0xf9);
                addbyte(0xd8);
            }

            /*Divide by 2 to prevent overflow on multiply*/
            addbyte(0x66); /*PSRAW XMM3, 1*/
            addbyte(0x0f);
            addbyte(0x71);
            addbyte(0xe3);
            addbyte(1);

            switch (params->fogMode & (FOG_Z | FOG_ALPHA)) {
                case 0:
                    if (depth_is_w) {
                        addbyte(0x44); /*MOV EBX, R14D*/
                        addbyte(0x89);
                        addbyte(0xf3);
                    } else
                        block_pos = codegen_w_depth(code_block, block_pos, 3, &w_depth_edge[1]);
                    addbyte(0x89); /*MOV EAX, EBX*/
                    addbyte(0xd8);
                    addbyte(0xc1); /*SHR EBX, 10*/
                    addbyte(0xeb);
                    addbyte(0x0a);
                    addbyte(0xc1); /*SHR EAX, 2*/
                    addbyte(0xe8);
                    addbyte(0x02);
                    addbyte(0x0f); /*MOVZX EAX, AL*/
                    addbyte(0xb6);
                    addbyte(0xc0);
                    addbyte(0x41); /*MUL byte params->fogTable[RBX].dfog*/
                    addbyte(0xf6);
                    addbyte(0xa4);
                    addbyte(0x5f);
                    addlong(offsetof(voodoo_params_t, fogTable) + 1);
                    addbyte(0x41); /*MOVZX EBX, byte params->fogTable[RBX].fog*/
                    addbyte(0x0f);
                    addbyte(0xb6);
                    addbyte(0x9c);
                    addbyte(0x5f);
                    addlong(offsetof(voodoo_params_t, fogTable));
                    addbyte(0xc1); /*SHR EAX, 10*/
                    addbyte(0xe8);
                    addbyte(0x0a);
                    addbyte(0x01); /*ADD EAX, EBX*/
                    addbyte(0xd8);
#if 0
                    int fog_idx = (w_depth >> 10) & 0x3f;

                    fog_a = params->fogTable[fog_idx].fog;
                    fog_a += (params->fogTable[fog_idx].dfog * ((w_depth >> 2) & 0xff)) >> 10;
#endif
                    break;

                case FOG_Z:
                    z_used = 1;
                    addbyte(0x8b); /*MOV EAX, state->z[EDI]*/
                    addbyte(0x87);
                    addlong(offsetof(voodoo_state_t, z));
                    addbyte(0xc1); /*SHR EAX, 20*/
                    addbyte(0xe8);
                    addbyte(20);
                    addbyte(0x25); /*AND EAX, 0xff*/
                    addlong(0xff);
#if 0
                    fog_a = (z >> 20) & 0xff;
#endif
                    break;

                case FOG_ALPHA:
                    rgba_used = 1;
                    addbyte(0x8b); /*MOV EAX, state->ia[EDI]*/
                    addbyte(0x87);
                    addlong(offsetof(voodoo_state_t, ia));
                    addbyte(0xc1); /*SAR EAX, 12*/
                    addbyte(0xf8);
                    addbyte(0x0c);
                    block_pos = codegen_range_check(code_block, block_pos, 0, 0xff, &fog_edge);
#if 0
                    fog_a = CLAMP(ia >> 12);
#endif
                    break;

                case FOG_W:
                    addbyte(0x8b); /*MOV EAX, state->w[EDI]+4*/
                    addbyte(0x87);
                    addlong(offsetof(voodoo_state_t, w) + 4);
                    block_pos = codegen_range_check(code_block, block_pos, 0, 0xff, &fog_edge);
#if 0
                    fog_a = w >> 32; /*clamped or wrapped as in APPLY_FOG*/
#endif
                    break;
            }
            addbyte(0x01); /*ADD EAX, EAX*/
            addbyte(0xc0);

            addbyte(0x66); /*PMULLW XMM3, alookup+4[EAX*8]*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0xd5);
            addbyte(0x5c);
            addbyte(0xc2);
            addbyte(16);
            addbyte(0x66); /*PSRAW XMM3, 7*/
            addbyte(0x0f);
            addbyte(0x71);
            addbyte(0xe3);
            addbyte(7);

            if (params->fogMode & FOG_MULT) {
                addbyte(0xf3); /*MOV XMM0, XMM3*/
                addbyte(0x0f);
                addbyte(0x7e);
                addbyte(0xc3);
            } else {
                addbyte(0x66); /*PADDW XMM0, XMM3*/
                addbyte(0x0f);
                addbyte(0xfd);
                addbyte(0xc3);
            }
            rgb_below = rgb_above = 1;
        }
    }

    if ((params->alphaMode & 1) && (alpha_func != AFUNC_NEVER) && (alpha_func != AFUNC_ALWAYS)) {
        addbyte(0x41); /*MOVZX ECX, byte params->alphaMode >> 24*/
        addbyte(0x0f);
        addbyte(0xb6);
        addbyte(0x8f);
        addlong(offsetof(voodoo_params_t, alphaMode) + 3);
        addbyte(0x39); /*CMP EDX, ECX*/
        addbyte(0xca);

        switch (alpha_func) {
            case AFUNC_LESSTHAN:
                addbyte(0x0f); /*JAE skip*/
                addbyte(0x83);
                a_skip_pos = block_pos;
                addlong(0);
                break;
            case AFUNC_EQUAL:
                addbyte(0x0f); /*JNE skip*/
                addbyte(0x85);
                a_skip_pos = block_pos;
                addlong(0);
                break;
            case AFUNC_LESSTHANEQUAL:
                addbyte(0x0f); /*JA skip*/
                addbyte(0x87);
                a_skip_pos = block_pos;
                addlong(0);
                break;
            case AFUNC_GREATERTHAN:
                addbyte(0x0f); /*JBE skip*/
                addbyte(0x86);
                a_skip_pos = block_pos;
                addlong(0);
                break;
            case AFUNC_NOTEQUAL:
                addbyte(0x0f); /*JE skip*/
                addbyte(0x84);
                a_skip_pos = block_pos;
                addlong(0);
                break;
            case AFUNC_GREATERTHANEQUAL:
                addbyte(0x0f); /*JB skip*/
                addbyte(0x82);
                a_skip_pos = block_pos;
                addlong(0);
                break;
        }
    } else if ((params->alphaMode & 1) && (alpha_func == AFUNC_NEVER)) {
        /*Every pixel fails; see DEPTHOP_NEVER above.*/
        addbyte(0xe9); /*JMP skip*/
        a_skip_pos = block_pos;
        addlong(0);
    }

    if (voodoo_codegen_blend_used(params)) {
        const int dest_alpha_used = src_afunc == AFUNC_ADST_ALPHA || src_afunc == AFUNC_AOMDST_ALPHA || src_afunc == AFUNC_ASATURATE
            || dest_afunc == AFUNC_ADST_ALPHA || dest_afunc == AFUNC_AOMDST_ALPHA || voodoo_codegen_alpha_written(params);

        block_pos = codegen_clamp(code_block, block_pos, 0, rgb_below, rgb_above);
        if (!dest_alpha_used) {
            /*EBX is not needed*/
        } else if (params->fbzMode & FBZ_ALPHA_ENABLE) {
            addbyte(0x43); /*MOVZX EBX, word [R12+aux_x*2]*/
            addbyte(0x0f);
            addbyte(0xb7);
            addbyte(0x1c);
            addbyte(0x44 | ((aux_x & 7) << 3));
        } else {
            addbyte(0x48); /*MOV RBX, 0xff*/
            addbyte(0xc7);
            addbyte(0xc3);
            addlong(0xff);
        }
        if (fb_mem_reg == 6) {
            addbyte(0x48 | ((fb_mem_reg >> 3) << 2)); /*MOV fb_mem_reg, state->fb_mem*/
            addbyte(0x8b);
            addbyte(0x87 | ((fb_mem_reg & 7) << 3));
            addlong(offsetof(voodoo_state_t, fb_mem));
        }
        if (alpha_used) {
            addbyte(0x01); /*ADD EDX, EDX*/
            addbyte(0xd2);
        }
        if (dest_alpha_used) {
            addbyte(0x01); /*ADD EBX, EBX*/
            addbyte(0xdb);
        }
        addbyte(0x42 | (fb_mem_reg >> 3)); /*MOVZX EAX, word [fb_mem_reg+col_x*2]*/
        addbyte(0x0f);
        addbyte(0xb7);
        addbyte(0x04);
        addbyte(0x40 | ((col_x & 7) << 3) | (fb_mem_reg & 7));
        addbyte(0x66); /*MOVD XMM4, rgb565[RAX*4]*/
        addbyte(0x41);
        addbyte(0x0f);
        addbyte(0x6e);
        addbyte(0xa4);
        addbyte(0x82);
        addlong(VOODOO_CONST(rgb565));
        addbyte(0x66); /*PUNPCKLBW XMM4, XMM2*/
        addbyte(0x0f);
        addbyte(0x60);
        addbyte(0xe2);
        if (src_afunc == AFUNC_A_COLOR || src_afunc == AFUNC_AOM_COLOR) {
            addbyte(0x66); /*MOVDQA XMM6, XMM4*/
            addbyte(0x0f);
            addbyte(0x6f);
            addbyte(0xf4);
        }

        switch (dest_afunc) {
            case AFUNC_AZERO:
                addbyte(0x66); /*PXOR XMM4, XMM4*/
                addbyte(0x0f);
                addbyte(0xef);
                addbyte(0xe4);
                break;
            case AFUNC_ASRC_ALPHA:
                addbyte(0x66); /*PMULLW XMM4, R10(alookup)[EDX*8]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0x24);
                addbyte(0xd2);
                block_pos = codegen_div_255(code_block, block_pos, 4);
                break;
            case AFUNC_A_COLOR:
                addbyte(0x66); /*PMULLW XMM4, XMM0*/
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0xe0);
                block_pos = codegen_div_255(code_block, block_pos, 4);
                break;
            case AFUNC_ADST_ALPHA:
                addbyte(0x66); /*PMULLW XMM4, R10(alookup)[EBX*8]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0x24);
                addbyte(0xda);
                block_pos = codegen_div_255(code_block, block_pos, 4);
                break;
            case AFUNC_AONE:
                break;
            case AFUNC_AOMSRC_ALPHA:
                addbyte(0x66); /*PMULLW XMM4, aminuslookup[RDX*8]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0xa4);
                addbyte(0xd2);
                addlong(VOODOO_CONST(aminuslookup));
                block_pos = codegen_div_255(code_block, block_pos, 4);
                break;
            case AFUNC_AOM_COLOR:
                addbyte(0xf3); /*MOVQ XMM5, qword xmm_ff_w*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0x7e);
                addbyte(0xaa);
                addlong(VOODOO_CONST(&xmm_ff_w));
                addbyte(0x66); /*PSUBW XMM5, XMM0*/
                addbyte(0x0f);
                addbyte(0xf9);
                addbyte(0xe8);
                addbyte(0x66); /*PMULLW XMM4, XMM5*/
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0xe5);
                block_pos = codegen_div_255(code_block, block_pos, 4);
                break;
            case AFUNC_AOMDST_ALPHA:
                addbyte(0x66); /*PMULLW XMM4, aminuslookup[RBX*8]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0xa4);
                addbyte(0xda);
                addlong(VOODOO_CONST(aminuslookup));
                block_pos = codegen_div_255(code_block, block_pos, 4);
                break;
            case AFUNC_ACOLORBEFOREFOG:
                addbyte(0x66); /*PMULLW XMM4, XMM7*/
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0xe7);
                block_pos = codegen_div_255(code_block, block_pos, 4);
                break;
        }

        switch (src_afunc) {
            case AFUNC_AZERO:
                addbyte(0x66); /*PXOR XMM0, XMM0*/
                addbyte(0x0f);
                addbyte(0xef);
                addbyte(0xc0);
                break;
            case AFUNC_ASRC_ALPHA:
                addbyte(0x66); /*PMULLW XMM0, R10(alookup)[EDX*8]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0x04);
                addbyte(0xd2);
                block_pos = codegen_div_255(code_block, block_pos, 0);
                break;
            case AFUNC_A_COLOR:
                addbyte(0x66); /*PMULLW XMM0, XMM6*/
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0xc6);
                block_pos = codegen_div_255(code_block, block_pos, 0);
                break;
            case AFUNC_ADST_ALPHA:
                addbyte(0x66); /*PMULLW XMM0, R10(alookup)[EBX*8]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0x04);
                addbyte(0xda);
                block_pos = codegen_div_255(code_block, block_pos, 0);
                break;
            case AFUNC_AONE:
                break;
            case AFUNC_AOMSRC_ALPHA:
                addbyte(0x66); /*PMULLW XMM0, aminuslookup[RDX*8]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0x84);
                addbyte(0xd2);
                addlong(VOODOO_CONST(aminuslookup));
                block_pos = codegen_div_255(code_block, block_pos, 0);
                break;
            case AFUNC_AOM_COLOR:
                addbyte(0xf3); /*MOVQ XMM5, qword xmm_ff_w*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0x7e);
                addbyte(0xaa);
                addlong(VOODOO_CONST(&xmm_ff_w));
                addbyte(0x66); /*PSUBW XMM5, XMM6*/
                addbyte(0x0f);
                addbyte(0xf9);
                addbyte(0xee);
                addbyte(0x66); /*PMULLW XMM0, XMM5*/
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0xc5);
                block_pos = codegen_div_255(code_block, block_pos, 0);
                break;
            case AFUNC_AOMDST_ALPHA:
                addbyte(0x66); /*PMULLW XMM0, aminuslookup[RBX*8]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0x84);
                addbyte(0xda);
                addlong(VOODOO_CONST(aminuslookup));
                block_pos = codegen_div_255(code_block, block_pos, 0);
                break;
            case AFUNC_ASATURATE:
                addbyte(0x89); /* MOV EAX, EBX */
                addbyte(0xd8);
                addbyte(0xd1); /* SHR EAX, 1 */
                addbyte(0xe8);
                addbyte(0x34); /* XOR AL, 0xFF */
                addbyte(0xFF);
                addbyte(0xd1); /* SHL EAX, 1 */
                addbyte(0xe0);
                addbyte(0x39); /* CMP EDX, EAX */
                addbyte(0xc2);
                addbyte(0x0f); /* CMOVB EAX, EDX */
                addbyte(0x42);
                addbyte(0xc2);
                addbyte(0x66); /*PMULLW XMM0, R10(alookup)[EAX*8]*/
                addbyte(0x41);
                addbyte(0x0f);
                addbyte(0xd5);
                addbyte(0x04);
                addbyte(0xc2);
                block_pos = codegen_div_255(code_block, block_pos, 0);
                break;
        }

        addbyte(0x66); /*PADDW XMM0, XMM4*/
        addbyte(0x0f);
        addbyte(0xfd);
        addbyte(0xc4);

        if (voodoo_codegen_alpha_written(params)) {
            addbyte(0x31); /*XOR EAX, EAX */
            addbyte(0xc0);

            if (dest_aafunc == 4) {
                addbyte(0xc1); /*SHL EBX, 0x7*/
                addbyte(0xe3);
                addbyte(0x07);
                addbyte(0x01); /*ADD EAX, EBX*/
                addbyte(0xd8);
            }

            if (src_aafunc == 4) {
                addbyte(0xc1); /*SHL EDX, 0x7*/
                addbyte(0xe2);
                addbyte(0x07);
                addbyte(0x01); /*ADD EAX, EDX*/
                addbyte(0xd0);
            }

            addbyte(0xc1); /* SHR EAX, 8 */
            addbyte(0xc8);
            addbyte(0x08);
            addbyte(0x89); /* MOV EDX, EAX */
            addbyte(0xC2);

            if (dest_aafunc == 4 && src_aafunc == 4) {
                /*AONE + AONE can pass 255; the alpha plane saturates*/
                addbyte(0x81); /*CMP EDX, 0xff*/
                addbyte(0xfa);
                addlong(0xff);
                addbyte(0xb8); /*MOV EAX, 0xff*/
                addlong(0xff);
                addbyte(0x0f); /*CMOVA EDX, EAX*/
                addbyte(0x47);
                addbyte(0xd0);
            }
        }
    }

    if ((params->fbzMode & (FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE)) == (FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE)) {
        addbyte(0x66); /*MOV word [R12+aux_x*2], DX*/
        addbyte(0x43);
        addbyte(0x89);
        addbyte(0x14);
        addbyte(0x44 | ((aux_x & 7) << 3));
    }

    if (params->fbzMode & FBZ_RGB_WMASK) {
        addbyte(0x66); /*PACKUSWB XMM0, XMM0*/
        addbyte(0x0f);
        addbyte(0x67);
        addbyte(0xc0);
        if (dither) {
            /*XMM0 = the three components as bytes*/

            addbyte(0x66); /*PUNPCKLBW XMM0, XMM0*/
            addbyte(0x0f);
            addbyte(0x60);
            addbyte(0xc0);
            addbyte(0x43); /*LEA EAX, [any_x+any_x]*/
            addbyte(0x8d);
            addbyte(0x04);
            addbyte(0x00 | ((any_x & 7) * 9));
            addbyte(0x66); /*MOVDQA XMM1, XMM0*/
            addbyte(0x0f);
            addbyte(0x6f);
            addbyte(0xc8);
            addbyte(0x66); /*PMULHUW XMM0, xmm_dither_mul*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0xe4);
            addbyte(0x82);
            addlong(VOODOO_CONST(&xmm_dither_mul));
            addbyte(0x66); /*PSRLW XMM1, 12*/
            addbyte(0x0f);
            addbyte(0x71);
            addbyte(0xd1);
            addbyte(0x0c);
            addbyte(0x83); /*AND EAX, 6*/
            addbyte(0xe0);
            addbyte(0x06);
            addbyte(0x66); /*PSUBW XMM0, XMM1*/
            addbyte(0x0f);
            addbyte(0xf9);
            addbyte(0xc1);
            addbyte(0x66); /*PADDW XMM0, [R13+RAX*8]*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0xfd);
            addbyte(0x44);
            addbyte(0xc5);
            addbyte(0x00);
            addbyte(0x66); /*PSRLW XMM0, 4*/
            addbyte(0x0f);
            addbyte(0x71);
            addbyte(0xd0);
            addbyte(0x04);
            addbyte(0x66); /*PMADDWD XMM0, xmm_dither_pack*/
            addbyte(0x41);
            addbyte(0x0f);
            addbyte(0xf5);
            addbyte(0x82);
            addlong(VOODOO_CONST(&xmm_dither_pack));
            addbyte(0x66); /*PSHUFD XMM1, XMM0, 0x55*/
            addbyte(0x0f);
            addbyte(0x70);
            addbyte(0xc8);
            addbyte(0x55);
            addbyte(0x66); /*PADDD XMM0, XMM1*/
            addbyte(0x0f);
            addbyte(0xfe);
            addbyte(0xc1);
            addbyte(0x66); /*MOVD EAX, XMM0*/
            addbyte(0x0f);
            addbyte(0x7e);
            addbyte(0xc0);
        } else {
            addbyte(0x66); /*MOVD EAX, XMM0*/
            addbyte(0x0f);
            addbyte(0x7e);
            addbyte(0xc0);
            addbyte(0x89); /*MOV EBX, EAX*/
            addbyte(0xc3);
            addbyte(0x0f); /*MOVZX ECX, AH*/
            addbyte(0xb6);
            addbyte(0xcc);
            addbyte(0xc1); /*SHR EAX, 3*/
            addbyte(0xe8);
            addbyte(3);
            addbyte(0xc1); /*SHR EBX, 8*/
            addbyte(0xeb);
            addbyte(8);
            addbyte(0xc1); /*SHL ECX, 3*/
            addbyte(0xe1);
            addbyte(3);
            addbyte(0x81); /*AND EAX, 0x001f*/
            addbyte(0xe0);
            addlong(0x001f);
            addbyte(0x81); /*AND EBX, 0xf800*/
            addbyte(0xe3);
            addlong(0xf800);
            addbyte(0x81); /*AND ECX, 0x07e0*/
            addbyte(0xe1);
            addlong(0x07e0);
            addbyte(0x09); /*OR EAX, EBX*/
            addbyte(0xd8);
            addbyte(0x09); /*OR EAX, ECX*/
            addbyte(0xc8);
        }
        if (fb_mem_reg == 6 && !voodoo_codegen_blend_used(params)) {
            addbyte(0x48 | ((fb_mem_reg >> 3) << 2)); /*MOV fb_mem_reg, state->fb_mem*/
            addbyte(0x8b);
            addbyte(0x87 | ((fb_mem_reg & 7) << 3));
            addlong(offsetof(voodoo_state_t, fb_mem));
        }
        addbyte(0x66); /*MOV word [fb_mem_reg+col_x*2], AX*/
        addbyte(0x42 | (fb_mem_reg >> 3));
        addbyte(0x89);
        addbyte(0x04);
        addbyte(0x40 | ((col_x & 7) << 3) | (fb_mem_reg & 7));
    }

    if (depth_written) {
        addbyte(0x66); /*MOV word [R12+aux_x*2], R14W*/
        addbyte(0x47);
        addbyte(0x89);
        addbyte(0x34);
        addbyte(0x44 | ((aux_x & 7) << 3));
    }

    if (z_skip_pos)
        *(uint32_t *) &code_block[z_skip_pos] = (block_pos - z_skip_pos) - 4;
    if (a_skip_pos)
        *(uint32_t *) &code_block[a_skip_pos] = (block_pos - a_skip_pos) - 4;
    if (chroma_skip_pos)
        *(uint32_t *) &code_block[chroma_skip_pos] = (block_pos - chroma_skip_pos) - 4;
    if (amask_skip_pos)
        *(uint32_t *) &code_block[amask_skip_pos] = (block_pos - amask_skip_pos) - 4;
    if (stipple_skip_pos)
        *(uint32_t *) &code_block[stipple_skip_pos] = (block_pos - stipple_skip_pos) - 4;

    /*Step to the next pixel. The order of the iterators and the two counters is that of pixel_step_stw.*/
    if (rgba_used) {
        block_pos = codegen_xmm_state(code_block, block_pos, 0x66, 0xfe, 8, offsetof(voodoo_state_t, pixel_step_rgba)); /*PADDD XMM8, state->pixel_step_rgba*/
        block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x7f, 8, offsetof(voodoo_state_t, ib)); /*MOVDQU state->ib, XMM8*/
    }
    if (tmu_used[0]) {
        block_pos = codegen_xmm_state(code_block, block_pos, 0x66, 0xd4, 9, offsetof(voodoo_state_t, pixel_step_stw[0])); /*PADDQ XMM9, state->pixel_step_stw[0]*/
        block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x7f, 9, offsetof(voodoo_state_t, tmu0_s)); /*MOVDQU state->tmu0_s, XMM9*/
    }
    if (tmu_used[1]) {
        block_pos = codegen_xmm_state(code_block, block_pos, 0x66, 0xd4, 10, offsetof(voodoo_state_t, pixel_step_stw[2])); /*PADDQ XMM10, state->pixel_step_stw[2]*/
        block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x7f, 10, offsetof(voodoo_state_t, tmu1_s)); /*MOVDQU state->tmu1_s, XMM10*/
    }
    block_pos = codegen_xmm_state(code_block, block_pos, 0x66, 0xd4, 11, offsetof(voodoo_state_t, pixel_step_stw[4])); /*PADDQ XMM11, state->pixel_step_stw[4]*/
    block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x7f, 11, offsetof(voodoo_state_t, tmu0_w)); /*MOVDQU state->tmu0_w, XMM11*/
    block_pos = codegen_xmm_state(code_block, block_pos, 0x66, 0xd4, 12, offsetof(voodoo_state_t, pixel_step_stw[6])); /*PADDQ XMM12, state->pixel_step_stw[6]*/
    block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x7f, 12, offsetof(voodoo_state_t, w)); /*MOVDQU state->w, XMM12*/
    if (z_used) {
        addbyte(0x8b); /*MOV EAX, state->pixel_step_z*/
        addbyte(0x87);
        addlong(offsetof(voodoo_state_t, pixel_step_z));
        addbyte(0x01); /*ADD state->z, EAX*/
        addbyte(0x87);
        addlong(offsetof(voodoo_state_t, z));
    }

    if (any_linear) {
        addbyte(0x41); /*ADD R9D, state->xdir*/
        addbyte(0x81);
        addbyte(0xc1);
        addlong(state->xdir);
    }
    if (any_tiled) {
        /*Bits 6-10 are always clear, the carry or borrow has to pass them*/
        if (state->xdir > 0) {
            addbyte(0x41); /*ADD R11D, 0x7c1*/
            addbyte(0x81);
            addbyte(0xc3);
            addlong(0x7c1);
        } else {
            addbyte(0x41); /*SUB R11D, 1*/
            addbyte(0x83);
            addbyte(0xeb);
            addbyte(0x01);
        }
        addbyte(0x41); /*AND R11D, 0xfffff83f*/
        addbyte(0x81);
        addbyte(0xe3);
        addlong(0xfffff83f);
    }

    addbyte(0x44); /*CMP any_x, state->x_end*/
    addbyte(0x3b);
    addbyte(0x87 | ((any_x & 7) << 3));
    addlong(offsetof(voodoo_state_t, x_end));
    addbyte(0x0f); /*JNZ loop_jump_pos*/
    addbyte(0x85);
    addlong(loop_jump_pos - (block_pos + 4));
    for (int tmu = 0; tmu < 2; tmu++) {
        if (!tmu_used[tmu] || !(params->textureMode[tmu] & 1))
            continue;
        addbyte(0x66); /*PSUBQ XMM9 or XMM10, xmm_stw_round*/
        addbyte(0x45);
        addbyte(0x0f);
        addbyte(0xfb);
        addbyte(0x8a + (tmu << 3));
        addlong(VOODOO_CONST(&xmm_stw_round));
        /*MOVDQU state->tmu_s, XMM9 or XMM10*/
        block_pos = codegen_xmm_state(code_block, block_pos, 0xf3, 0x7f, 9 + tmu, tmu ? offsetof(voodoo_state_t, tmu1_s) : offsetof(voodoo_state_t, tmu0_s));
    }

#if _WIN64
    for (int i = 0; i < (int) (sizeof(voodoo_win64_xmm_saved) / sizeof(voodoo_win64_xmm_saved[0])); i++) {
        int xmm = voodoo_win64_xmm_saved[i];

        addbyte(0xf3); /*MOVDQU XMMn, [RSP+i*16]*/
        if (xmm >= 8)
            addbyte(0x44);
        addbyte(0x0f);
        addbyte(0x6f);
        addbyte(0x44 | ((xmm & 7) << 3));
        addbyte(0x24);
        addbyte(i * 16);
    }
    addbyte(0x48); /*ADD RSP, 0x78*/
    addbyte(0x83);
    addbyte(0xc4);
    addbyte(0x78);
#endif

    addbyte(0x41); /*POP R15*/
    addbyte(0x5f);
    addbyte(0x41); /*POP R14*/
    addbyte(0x5e);
    addbyte(0x41); /*POP R13*/
    addbyte(0x5d);
    addbyte(0x41); /*POP R12*/
    addbyte(0x5c);
    addbyte(0x5b); /*POP RBX*/
    addbyte(0x5e); /*POP RSI*/
    addbyte(0x5f); /*POP RDI*/
    addbyte(0x5d); /*POP RBP*/

    addbyte(0xC3); /*RET*/

    for (int tmu = 0; tmu < 2; tmu++)
        block_pos = codegen_texture_edges(code_block, state, block_pos, tmu, &fetch_edges[tmu]);
    block_pos = codegen_w_depth_edge(code_block, block_pos, 14, &w_depth_edge[0]);
    block_pos = codegen_w_depth_edge(code_block, block_pos, 3, &w_depth_edge[1]);
    block_pos = codegen_range_clamp_edge(code_block, block_pos, 14, 0xffff, &z_edge);
    block_pos = codegen_range_clamp_edge(code_block, block_pos, 14, 0xffff, &bias_edge);
    if (((params->fogMode & (FOG_Z | FOG_ALPHA)) == FOG_W) && !(params->fbzColorPath & FBZCP_PARAM_CLAMP))
        block_pos = codegen_fog_w_wrap_edge(code_block, block_pos, &fog_edge);
    else
        block_pos = codegen_range_clamp_edge(code_block, block_pos, 0, 0xff, &fog_edge);
}

int voodoo_recomp = 0;
static inline void *
voodoo_get_block(voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int odd_even)
{
    voodoo_x86_data_t *voodoo_x86_data = voodoo->codegen_data;
    voodoo_x86_data_t *data;

    for (uint8_t c = 0; c < 8; c++) {
        data = &voodoo_x86_data[odd_even + c * 4]; //&voodoo_x86_data[odd_even][b];

        if (state->xdir == data->xdir && params->alphaMode == data->alphaMode && params->fbzMode == data->fbzMode && params->fogMode == data->fogMode && params->fbzColorPath == data->fbzColorPath && (voodoo->trexInit1[0] & (1 << 18)) == data->trexInit1 && params->textureMode[0] == data->textureMode[0] && params->textureMode[1] == data->textureMode[1] && (params->tLOD[0] & LOD_MASK) == data->tLOD[0] && (params->tLOD[1] & LOD_MASK) == data->tLOD[1] && voodoo_codegen_tiled_key(params) == data->is_tiled && voodoo_codegen_detail_key(params, 0) == data->tDetail[0] && voodoo_codegen_detail_key(params, 1) == data->tDetail[1]) {
            return data->code_block;
        }
    }
    voodoo_recomp++;
    data = &voodoo_x86_data[odd_even + next_block_to_write[odd_even] * 4];
#if 0
    code_block = data->code_block;
#endif

    voodoo_generate(data->code_block, voodoo, params, state, depth_op);

    data->xdir           = state->xdir;
    data->alphaMode      = params->alphaMode;
    data->fbzMode        = params->fbzMode;
    data->fogMode        = params->fogMode;
    data->fbzColorPath   = params->fbzColorPath;
    data->trexInit1      = voodoo->trexInit1[0] & (1 << 18);
    data->textureMode[0] = params->textureMode[0];
    data->textureMode[1] = params->textureMode[1];
    data->tLOD[0]        = params->tLOD[0] & LOD_MASK;
    data->tLOD[1]        = params->tLOD[1] & LOD_MASK;
    data->is_tiled       = voodoo_codegen_tiled_key(params);
    data->tDetail[0]     = voodoo_codegen_detail_key(params, 0);
    data->tDetail[1]     = voodoo_codegen_detail_key(params, 1);

    next_block_to_write[odd_even] = (next_block_to_write[odd_even] + 1) & 7;

    return data->code_block;
}

void
voodoo_codegen_init(voodoo_t *voodoo)
{
    voodoo->codegen_data = plat_mmap(sizeof(voodoo_x86_data_t) * BLOCK_NUM * 4, 1, NULL);

    for (uint16_t c = 0; c < 256; c++) {
        int d[4];
        int _ds = c & 0xf;
        int dt  = c >> 4;

        alookup[c]      = _mm_set_epi32(0, 0, c | (c << 16), c | (c << 16));
        aminuslookup[c] = _mm_set_epi32(0, 0, (255 - c) | ((255 - c) << 16), (255 - c) | ((255 - c) << 16));

        d[0] = (16 - _ds) * (16 - dt);
        d[1] = _ds * (16 - dt);
        d[2] = (16 - _ds) * dt;
        d[3] = _ds * dt;

        bilinear_lookup[c * 2]     = _mm_set_epi32(d[1] | (d[1] << 16), d[1] | (d[1] << 16), d[0] | (d[0] << 16), d[0] | (d[0] << 16));
        bilinear_lookup[c * 2 + 1] = _mm_set_epi32(d[3] | (d[3] << 16), d[3] | (d[3] << 16), d[2] | (d[2] << 16), d[2] | (d[2] << 16));
    }
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            static const uint8_t dither_d[4][4]    = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
            static const uint8_t dither_d2x2[2][2] = { { 2, 10 }, { 14, 6 } };

            xmm_dither_d[0][y][x] = _mm_set1_epi16(dither_d[y][x]);
            xmm_dither_d[1][y][x] = _mm_set1_epi16(dither_d2x2[y & 1][x & 1]);
        }
    }
    xmm_dither_mul  = _mm_set_epi16(0, 0, 0, 0, 0, 512, 1024, 512);
    xmm_dither_pack = _mm_set_epi16(0, 0, 0, 0, 0, 1 << 11, 1 << 5, 1);
    xmm_div_255     = _mm_set1_epi16((short) 0x8081);
    xmm_stw_round   = _mm_set_epi32(0, 1 << 13, 0, 1 << 13);
    xmm_w_depth     = _mm_set_epi32(0, 0, 0, (1023 + 32) << 12);
    alookup[256]   = _mm_set_epi32(0, 0, 256 | (256 << 16), 256 | (256 << 16));
    xmm_00_ff_w[0] = _mm_set_epi32(0, 0, 0, 0);
    xmm_00_ff_w[1] = _mm_set_epi32(0, 0, 0xff | (0xff << 16), 0xff | (0xff << 16));
}

void
voodoo_codegen_close(voodoo_t *voodoo)
{
    plat_munmap(voodoo->codegen_data, sizeof(voodoo_x86_data_t) * BLOCK_NUM * 4);
}

#endif /*VIDEO_VOODOO_CODEGEN_X86_64_H*/
