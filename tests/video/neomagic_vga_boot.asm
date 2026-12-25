;
; 86Box    A hypervisor and IBM PC system emulator that specializes in
;          running old operating systems and software designed for IBM
;          PC systems and compatibles from 1981 through fairly recent
;          system designs based on the PCI bus.
;
;          This file is part of the 86Box distribution.
;
;          Guest-driven VGA checks for neomagic_smoke.py, loaded by the
;          Zappa BIOS.
;
; Authors: Dizzy O'Malley-Morrison <dizzy@domad.science>
;
;          Copyright 2026 Dizzy O'Malley-Morrison.
;
bits 16
org 0x7c00

    cli
    xor ax, ax
    mov ds, ax
    mov ss, ax
    mov sp, 0x7c00
    sti
    cld

    mov ax, 3
    int 0x10
    mov ax, 0xb800
    mov es, ax
    mov word [es:0], 0x1e41
    mov byte [0x500], 1
.wait_text:
    cmp byte [0x501], 1
    jne .wait_text

    mov ax, 0x12
    int 0x10
    mov byte [0x500], 5
.wait_gray:
    cmp byte [0x501], 5
    jne .wait_gray

    mov ax, 0x12
    int 0x10
    mov byte [0x500], 6
.wait_color:
    cmp byte [0x501], 6
    jne .wait_color
    mov dx, 0x3c4
    mov ax, 0x0202
    out dx, ax
    mov ax, 0xa000
    mov es, ax
    xor di, di
    mov cx, 38400
    mov al, 0xff
    rep stosb
    mov dx, 0x3c8
    mov al, 2
    out dx, al
    inc dx
    xor al, al
    out dx, al
    mov al, 63
    out dx, al
    xor al, al
    out dx, al
    mov byte [0x500], 2
.wait_planar:
    cmp byte [0x501], 2
    jne .wait_planar

    mov ax, 0x13
    int 0x10
    mov ax, 0xa000
    mov es, ax
    xor di, di
    mov cx, 64000
    mov al, 1
    rep stosb
    mov word [es:0], 0x0201
    mov word [es:2], 0x0403
    mov dx, 0x3c8
    mov al, 1
    out dx, al
    inc dx
    mov al, 63
    out dx, al
    xor al, al
    out dx, al
    out dx, al
    mov byte [0x500], 3
.wait_chain:
    cmp byte [0x501], 3
    jne .wait_chain

    mov ax, 3
    int 0x10
    mov byte [0x500], 4
.wait_vbe:
    cmp byte [0x501], 4
    jne .wait_vbe
    xor ax, ax
    mov es, ax
    mov di, 0x600
    mov ax, 0x4f01
    mov cx, 0x101
    int 0x10
    mov [0x510], ax
    mov byte [0x500], 7
.wait_vbe_mode:
    cmp byte [0x501], 7
    jne .wait_vbe_mode
    mov ax, 0x4f02
    mov bx, 0x101
    int 0x10
    mov [0x512], ax
    mov byte [0x500], 8
.wait_vbe_bank:
    cmp byte [0x501], 8
    jne .wait_vbe_bank
    mov word [0x516], 0
.fill_vbe:
    mov ax, 0x4f05
    xor bx, bx
    mov dx, [0x516]
    int 0x10
    mov ax, 0xa000
    mov es, ax
    xor di, di
    mov cx, 32768
    mov ax, [0x516]
    inc al
    mov ah, al
    cld
    rep stosw
    inc word [0x516]
    cmp word [0x516], 5
    jne .fill_vbe
    mov dx, 0x3c8
    mov al, 1
    out dx, al
    inc dx
    mov si, palette
    mov cx, 15
.palette:
    lodsb
    out dx, al
    loop .palette
    mov ax, 0x4f05
    xor bx, bx
    mov dx, 1
    int 0x10
    mov [0x514], ax
    mov byte [0x500], 9
.wait_command:
    cmp byte [0x501], 9
    jne .wait_command
    mov byte [0x500], 10
.command:
    cmp byte [0x502], 2
    je .test_gr_a1_clock
    cmp byte [0x502], 1
    jne .command
    xor ax, ax
    mov es, ax
    mov di, 0x600
    mov ax, [0x520]
    mov bx, [0x522]
    mov cx, [0x524]
    mov dx, [0x526]
    int 0x10
    mov [0x528], ax
    mov [0x52a], bx
    mov [0x52c], cx
    mov [0x52e], dx
    mov byte [0x502], 0
    jmp .command

.test_gr_a1_clock:
    pushf
    cli
    mov dx, 0x3ce
    mov ax, 0x2609
    out dx, ax
    mov al, 0xa1
    out dx, al
    inc dx
    in al, dx
    and al, 0x80
    mov bl, al
    xor bp, bp
    rdtsc
    mov esi, eax
.count_clock:
    mov dx, 0x3cf
    in al, dx
    and al, 0x80
    cmp al, bl
    je .same_clock
    mov bl, al
    inc bp
.same_clock:
    rdtsc
    sub eax, esi
    cmp eax, 3333333
    jb .count_clock
    mov [0x530], bp
    mov [0x534], eax
    popf
    mov byte [0x502], 0
    jmp .command

palette:
    db 63, 0, 0, 0, 63, 0, 0, 0, 63, 63, 63, 63, 63, 63, 0

times 510-($-$$) db 0
dw 0xaa55
