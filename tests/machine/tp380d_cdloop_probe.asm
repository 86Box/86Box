; ThinkPad 380D probe: how long does the BIOS's IRQ0 wait loop take with the
; CPU cache disabled?
;
; Question: the 380D BIOS (I1ET49WW, E000:4A61) runs
;     xor cx,cx
;   L: testb [0040:006B],1 ; jne done ; loop L
; (65536 iterations) with CR0 = 60000010h (CD and NW set), after loading PIT
; channel 0 with count 0 (55 ms) about 26+ ms earlier. This probe times the same
; instruction sequence against PIT channel 0 for several iteration counts, with
; (1) the cache as DOS leaves it, (2) CD=1 NW=0, (3) CD=1 NW=1.
;
; Real mode only (plain DOS, no EMM386 / Windows). Interrupts are off while
; timing. CR0 is restored after every run. WBINVD is run after CD is set so the
; test code and data are not served from the cache.
;
; Build: nasm -f bin -o CDLOOP.COM tests/machine/tp380d_cdloop_probe.asm
; Output: screen and RESULT.TXT in the current directory.
;
; Evidence class of the result: [M] measured on the 380D.

        bits    16
        cpu     586
        org     0x100

start:
        smsw    ax
        test    al, 1
        jz      .real
        mov     dx, msg_v86
        mov     ah, 9
        int     0x21
        mov     ax, 0x4c01
        int     0x21
.real:
        mov     eax, cr0
        mov     [cr0_orig], eax
        mov     di, outbuf

        mov     si, s_head
        call    emit_str
        mov     eax, [cr0_orig]
        call    emit_hex32
        mov     si, s_nl
        call    emit_str

        xor     bp, bp                  ; mode index 0..2
.modeloop:
        mov     si, s_mode0
        cmp     bp, 1
        jne     .m2
        mov     si, s_mode1
.m2:    cmp     bp, 2
        jne     .m3
        mov     si, s_mode2
.m3:    call    emit_str

        mov     bx, iters               ; table of iteration counts
.iterloop:
        mov     cx, [bx]
        push    bx
        push    bp
        call    run                     ; out: ax=ticks, dl=irr, dh=early
        pop     bp
        pop     bx
        push    ax
        push    dx
        mov     ax, [bx]
        test    ax, ax
        jnz     .nz
        mov     si, s_64k
        call    emit_str
        jmp     .iterdone
.nz:    call    emit_dec
.iterdone:
        mov     si, s_ticks
        call    emit_str
        pop     dx
        pop     ax
        push    dx
        call    emit_dec
        pop     dx
        mov     si, s_wrap
        test    dl, 1
        jz      .nw
        call    emit_str
.nw:    test    dh, 1
        jz      .ne
        mov     si, s_early
        call    emit_str
.ne:    mov     si, s_nl
        call    emit_str
        add     bx, 2
        cmp     word [bx], 0xffff
        jne     .iterloop

        inc     bp
        cmp     bp, 3
        jb      .modeloop

        ; terminate and print
        mov     byte [di], '$'
        mov     dx, outbuf
        mov     ah, 9
        int     0x21

        ; write RESULT.TXT (best effort)
        mov     dx, fname
        xor     cx, cx
        mov     ah, 0x3c
        int     0x21
        jc      .done
        mov     bx, ax
        mov     cx, di
        sub     cx, outbuf
        mov     dx, outbuf
        mov     ah, 0x40
        int     0x21
        mov     ah, 0x3e
        int     0x21
.done:
        mov     ax, 0x4c00
        int     0x21

; ---------------------------------------------------------------------------
; run: bp = mode (0 cache untouched, 1 CD, 2 CD+NW), cx = iterations (0 = 65536)
; out: ax = PIT ch0 ticks elapsed (mod 65536), dl = IRR bit 0 at the end (the
;      count wrapped at least once if set), dh = 1 if the loop left early
run:
        push    ds
        push    es
        push    si
        mov     ax, 0x40
        mov     ds, ax
        mov     al, [0x6b]
        and     byte [0x6b], 0xfe
        push    ax                      ; saved flag byte
        ; let any pending IRQ0 be taken so IRR bit 0 starts clear
.flush: sti
        nop
        nop
        nop
        nop
        cli
        mov     al, 0x0a
        out     0x20, al
        in      al, 0x20
        test    al, 1
        jnz     .flush
        and     byte [0x6b], 0xfe

        mov     eax, [cs:cr0_orig]
        cmp     bp, 1
        jb      .set
        or      eax, 0x40000000
        cmp     bp, 2
        jb      .set
        or      eax, 0x20000000
.set:   cmp     bp, 0
        je      .nocd
        mov     cr0, eax
        wbinvd
.nocd:
        mov     al, 0                   ; latch channel 0
        out     0x43, al
        in      al, 0x40
        mov     ah, al
        in      al, 0x40
        xchg    al, ah
        mov     si, ax                  ; start count
.l:     test    byte [0x6b], 1
        jne     .early
        loop    .l
        xor     dh, dh
        jmp     .end
.early: mov     dh, 1
.end:   mov     al, 0
        out     0x43, al
        in      al, 0x40
        mov     ah, al
        in      al, 0x40
        xchg    al, ah                  ; end count
        mov     ebx, [cs:cr0_orig]
        mov     cr0, ebx                ; restore CR0 at once
        sub     si, ax                  ; ticks = start - end (counts down)
        mov     ax, si
        mov     bl, dh
        mov     al, 0x0a
        out     0x20, al
        in      al, 0x20
        and     al, 1
        mov     dl, al
        mov     dh, bl
        mov     ax, si
        pop     cx
        and     cl, 1
        or      [0x6b], cl              ; put the flag bit back
        sti
        pop     si
        pop     es
        pop     ds
        ret

; ---------------------------------------------------------------------------
emit_str:                               ; si -> zero-terminated string, to [di]
        push    ax
.n:     mov     al, [si]
        inc     si
        test    al, al
        jz      .d
        mov     [di], al
        inc     di
        jmp     .n
.d:     pop     ax
        ret

emit_dec:                               ; ax unsigned 16-bit decimal
        push    ax
        push    bx
        push    cx
        push    dx
        mov     bx, 10
        xor     cx, cx
.a:     xor     dx, dx
        div     bx
        push    dx
        inc     cx
        test    ax, ax
        jnz     .a
.b:     pop     dx
        add     dl, '0'
        mov     [di], dl
        inc     di
        loop    .b
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

emit_hex32:                             ; eax
        push    cx
        push    ebx
        mov     ebx, eax
        mov     cx, 8
.h:     rol     ebx, 4
        mov     al, bl
        and     al, 15
        add     al, '0'
        cmp     al, '9'
        jbe     .o
        add     al, 7
.o:     mov     [di], al
        inc     di
        loop    .h
        pop     ebx
        pop     cx
        ret

cr0_orig: dd    0
fname:    db    'RESULT.TXT', 0
msg_v86:  db    'Virtual-8086 mode: boot plain DOS without EMM386/Windows.', 13, 10, '$'
s_head:   db    'tp380d CD-loop probe. CR0 as found: ', 0
s_nl:     db    13, 10, 0
s_mode0:  db    13, 10, 'Mode 0: cache as found', 13, 10, 0
s_mode1:  db    13, 10, 'Mode 1: CD=1 NW=0 (after WBINVD)', 13, 10, 0
s_mode2:  db    13, 10, 'Mode 2: CD=1 NW=1 (after WBINVD), as the BIOS runs it', 13, 10, 0
s_ticks:  db    ' iterations: ticks(1.193 MHz)=', 0
s_wrap:   db    '  RELOADED(IRQ0 pending; ticks still valid if run < 55 ms)', 0
s_early:  db    '  EARLY-EXIT', 0
s_64k:    db    '65536', 0
iters:    dw    1024, 4096, 16384, 0, 0xffff
outbuf:   times 2048 db 0
