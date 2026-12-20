#ifndef _CODEGEN_ALLOCATOR_H_
#define _CODEGEN_ALLOCATOR_H_

#include <stdbool.h>
#include <stdint.h>

/*The allocator handles all allocation of executable memory. Since the two-pass
  recompiler design makes applying hard limits to codeblock size difficult, the
  allocator allows memory to be provided as and when required.

  The allocator provides a block size of a little under 1 kB (slightly lower to
  limit cache aliasing). Each generated codeblock is allocated one block by default,
  and will allocate additional block(s) once the existing memory is sorted. Blocks
  are chained together by jump instructions.

  Due to the chaining, the total memory size is limited by the range of a jump
  instruction. ARMv8 is limited to +/- 128 MB, x86 to
  +/- 2GB. It was 32 MB on ARMv7 before we removed it*/

#ifndef MEM_BLOCK_NR
#if defined(__amd64__) || defined(_M_X64)
/* Two for each of BLOCK_SIZE's blocks: running out of these deletes every
   block at once. */
#define MEM_BLOCK_NR 262144
#elif defined __aarch64__ || defined _M_ARM64
/* 131072 for code plus the 128 that hold veneers (MEM_BLOCK_VENEER_STRIDE),
   so the code memory runs out, and deletes every block, at the points it
   does without them. */
#define MEM_BLOCK_NR (131072 + 128)
#else
#define MEM_BLOCK_NR 131072
#endif
#endif


#define MEM_BLOCK_MASK (MEM_BLOCK_NR - 1)
#if defined __aarch64__ || defined _M_ARM64
#define MEM_BLOCK_SIZE 0x3e8
#elif defined(__amd64__) || defined(_M_X64)
/* 1984 B (31 * 64 B): 64-byte cache-line aligned, avoids 2 KB set aliasing,
   and keeps unrolled loops contiguous with far fewer chunk-chaining jumps. */
#define MEM_BLOCK_SIZE 0x7c0
#else
#define MEM_BLOCK_SIZE 0x3c0
#endif

#if defined __aarch64__ || defined _M_ARM64
/*Every 1024 blocks (under 1MB) one block of veneers to the backend's
  routines, so a conditional branch (+/- 1MB) to one of them reaches it
  directly instead of skipping over a B on its common path*/
#    define MEM_BLOCK_VENEER_STRIDE 1024
void  codegen_allocator_set_veneers(const void **targets, int nr);
void *codegen_allocator_veneer(const void *src, const void *dst);
#endif

void codegen_allocator_init(void);
/*Allocate a mem_block_t, and the associated backing memory.
  If parent is non-NULL, then the new block will be added to the list in
  parent->next*/
struct mem_block_t *codegen_allocator_allocate(struct mem_block_t *parent, int code_block);
/*Free a mem_block_t, and any subsequent blocks in the list at block->next*/
void codegen_allocator_free(struct mem_block_t *block);
void codegen_allocator_free_version(struct mem_block_t *block);
void codegen_allocator_owner(int code_block, int owns);
/*Get a pointer to the backing memory associated with block*/
uint8_t *codeblock_allocator_get_ptr(struct mem_block_t *block);
/*Cache clean memory block list*/
void codegen_allocator_clean_blocks(struct mem_block_t *block);
/*Record that the memory block at ptr is written up to ptr + len, for the clean*/
void codegen_allocator_written(const uint8_t *ptr, uint32_t len);

/* Branch classification helpers:
   - codegen_allocator_contains_host_ptr(): tells whether a host pointer targets
     the JIT allocator arena (candidate for direct local branch).
   - codegen_allocator_can_branch_imm14(): validates AArch64 TBZ/TBNZ immediate
     branch range/alignment from a source instruction address to target.
   - codegen_allocator_can_branch_imm19(): validates AArch64 CBZ/CBNZ immediate
     branch range/alignment from a source instruction address to target.
   - codegen_allocator_can_branch_imm26(): validates AArch64 B/BL immediate
     branch range/alignment from a source instruction address to target. */
bool codegen_allocator_contains_host_ptr(const void *p);
bool codegen_allocator_can_branch_imm14(const uint8_t *src_insn_addr, const void *dst);
bool codegen_allocator_can_branch_imm19(const uint8_t *src_insn_addr, const void *dst);
bool codegen_allocator_can_branch_imm26(const uint8_t *src_insn_addr, const void *dst);

extern int codegen_allocator_usage;

#endif
