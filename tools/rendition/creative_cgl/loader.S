; SPDX-License-Identifier: GPL-2.0-or-later
; Reproduce the supplied CGL 1.70 reconstruction. CGL copies this code
; to the end of local VRAM, so internal transfers are PC-relative.
; Each section uses normal FIFO words for address/count and a single
; swapped FIFO word per encrypted data dword. The first nonempty address
; is the entry point, including when that address is zero.

        .text
        .set noreorder
        .set destination, a0
        .set remaining, a1
        .set key0, a4
        .set key1, a5
        .set key2, a6
        .set key3, a7
        .set entry, a11
        .set data, a14
        .set haveEntry, a15

        .global CglLoader
        .global CglIdle
        .global CglLoaderEnd

CglLoader:
        li      haveEntry, 0

SectionHeader:
        add     destination, zero, fifo
        add     remaining, zero, fifo
        bnez    remaining, StartSection
        nop
        bez     destination, Transfer
        nop
        rjmp    SectionHeader
        nop

StartSection:
        bnez    haveEntry, SeedKey
        nop
        mov     entry, destination
        li      haveEntry, 1

SeedKey:
        lui     key0, 0x214c
        addsl8  key0, 0x54
        addi    key0, 0x43
        lui     key1, 0x90a6
        addsl8  key1, 0x2a
        addi    key1, 0x21
        lui     key2, 0xc853
        addsl8  key2, 0x15
        addi    key2, 0x10
        lui     key3, 0x6429
        addsl8  key3, 0x8a
        addi    key3, 0x88

DecodeGroup:
        bez     remaining, SectionHeader
        nop
        add     data, zero, swfifo
        xor     data, key0
        sw      (destination), data
        addi    destination, 4
        subi    remaining, 1

        bez     remaining, SectionHeader
        nop
        add     data, zero, swfifo
        xor     data, key1
        sw      (destination), data
        addi    destination, 4
        subi    remaining, 1

        bez     remaining, SectionHeader
        nop
        add     data, zero, swfifo
        xor     data, key2
        sw      (destination), data
        addi    destination, 4
        subi    remaining, 1

        bez     remaining, SectionHeader
        nop
        add     data, zero, swfifo
        xor     data, key3
        sw      (destination), data
        addi    destination, 4
        subi    remaining, 1

        rotr    key0, 4
        rotr    key1, 4
        rotr    key2, 4
        rotr    key3, 4
        rjmp    DecodeGroup
        nop

Transfer:
        bez     haveEntry, CglIdle
        nop
        jmpr    (entry)
        nop

CglIdle:
        rjmp    CglIdle
        nop

CglLoaderEnd:
