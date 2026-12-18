; IRQ0PROB.COM - PC-98 probe: does a counter 0 control word drop an IRQ0
; request that is already latched in the master 8259?
;
; Background: 86Box issue #10033 (Steam Heart's has no sound effects).
; The BIOS leaves PIT counter 0 in mode 0 with IRQ0 masked, so its terminal
; count leaves IRR bit 0 set.  The game's PCMDRV unmasks IRQ0 and writes
; control word 34h (mode 2) before marking its channel busy.  The uPD71054
; and uPD8259A datasheets say the request survives that write; NP2kai drops
; it.  This program measures what real hardware does.
;
; Build: nasm -f bin -o IRQ0PROB.COM irq0prob.asm
; Run from the DOS prompt on a real PC-98 (any CPU; 8086 instructions only).
; It touches only PIT counter 0, IRQ0 and int 08h, and restores them.

        cpu     8086
        org     100h

PIC_CMD         equ     00h             ; master 8259, A0=0
PIC_IMR         equ     02h             ; master 8259, A0=1
PIT_CNT0        equ     71h
PIT_CTRL        equ     77h
IOWAIT          equ     5Fh             ; ~0.6 us per write on later models
TRIALS          equ     4

start:
        cld
        ; Initial state, as BIOS + DOS left it.
        cli
        in      al, PIC_IMR
        mov     [orig_imr], al
        mov     al, 0Ah                 ; OCW3: read IRR
        out     PIC_CMD, al
        in      al, PIC_CMD
        mov     [init_irr], al
        sti

        ; Hook int 08h (IRQ0).
        xor     ax, ax
        mov     es, ax
        cli
        mov     ax, [es:08h*4]
        mov     [old08], ax
        mov     ax, [es:08h*4+2]
        mov     [old08+2], ax
        mov     word [es:08h*4], irq0_handler
        mov     [es:08h*4+2], cs
        sti

        mov     dx, msg_head
        call    puts
        mov     dx, msg_init
        call    puts
        mov     al, [orig_imr]
        call    puthex8
        mov     dx, msg_init2
        call    puts
        mov     al, [init_irr]
        call    puthex8
        mov     dx, msg_init3
        call    puts
        mov     al, [init_irr]
        and     al, 1
        call    putdigit
        mov     dx, msg_paren
        call    puts
        mov     dx, msg_cols
        call    puts

        mov     si, tests
.next_test:
        mov     bx, [si]                ; action routine
        or      bx, bx
        jz      .done
        mov     dx, [si+2]              ; label
        call    puts
        mov     cx, TRIALS
.trial:
        push    cx
        push    si
        call    run_trial               ; bx = action
        pop     si
        pop     cx
        loop    .trial
        mov     dx, msg_crlf
        call    puts
        add     si, 4
        jmp     .next_test

.done:
        ; Put counter 0 back the way the BIOS leaves it (mode 0, count 0),
        ; restore the vector and the mask.
        cli
        mov     al, 30h
        out     PIT_CTRL, al
        call    short_wait
        xor     al, al
        out     PIT_CNT0, al
        call    short_wait
        out     PIT_CNT0, al
        xor     ax, ax
        mov     es, ax
        mov     ax, [old08]
        mov     [es:08h*4], ax
        mov     ax, [old08+2]
        mov     [es:08h*4+2], ax
        mov     al, [orig_imr]
        out     PIC_IMR, al
        sti
        mov     dx, msg_legend
        call    puts
        mov     ax, 4C00h
        int     21h

; ---------------------------------------------------------------------------
; One trial.  bx = action routine.  Prints " b a n" where
;   b = IRR bit 0 after the stale request was set up (expect 1)
;   a = IRR bit 0 after the action, IRQ0 still masked or IF=0
;   n = IRQ0 interrupts taken in ~150 us after unmasking with IF=1
run_trial:
        push    bx
        call    make_stale
        call    read_irr0
        mov     [r_before], al
        pop     bx
        call    bx                      ; action, with IF=0
        call    short_wait
        call    read_irr0
        mov     [r_after], al
        mov     word [ticks], 0
        in      al, PIC_IMR
        and     al, 0FEh                ; unmask IRQ0
        out     PIC_IMR, al
        sti
        mov     cx, 256                 ; ~150 us
.w:     out     IOWAIT, al
        loop    .w
        cli
        in      al, PIC_IMR
        or      al, 01h                 ; mask IRQ0 again
        out     PIC_IMR, al
        sti
        mov     al, ' '
        call    putc
        mov     al, [r_before]
        call    putdigit
        mov     al, [r_after]
        call    putdigit
        mov     ax, [ticks]
        cmp     ax, 9
        jbe     .one
        mov     al, 9
.one:   call    putdigit
        ret

; Leave counter 0 past terminal count in mode 0 with IRQ0 masked, exactly
; like the BIOS: control word 30h, a short count, then wait.  Returns IF=0.
make_stale:
        cli
        in      al, PIC_IMR
        or      al, 01h
        out     PIC_IMR, al
        mov     al, 30h                 ; counter 0, LSB/MSB, mode 0, binary
        out     PIT_CTRL, al
        call    short_wait
        mov     al, 40h                 ; count 0040h: ~26-32 us
        out     PIT_CNT0, al
        call    short_wait
        xor     al, al
        out     PIT_CNT0, al
        mov     cx, 4000                ; ~2.5 ms, far past terminal count
.w:     out     IOWAIT, al
        loop    .w
        ret

; al = IRR bit 0
read_irr0:
        mov     al, 0Ah
        out     PIC_CMD, al
        call    short_wait
        in      al, PIC_CMD
        and     al, 1
        ret

short_wait:
        push    cx
        mov     cx, 4
.w:     out     IOWAIT, al
        loop    .w
        pop     cx
        ret

; Write a counter 0 count of FFFFh (first mode 2/3 pulse ~27-33 ms away).
count_ffff:
        call    short_wait
        mov     al, 0FFh
        out     PIT_CNT0, al
        call    short_wait
        out     PIT_CNT0, al
        ret

; --- Actions (called with IF=0, IRQ0 masked) --------------------------------
act_none:
        ret

act_mode2:                              ; what PCMDRV writes
        mov     al, 34h
        out     PIT_CTRL, al
        jmp     count_ffff

act_mode2_cw_only:
        mov     al, 34h
        out     PIT_CTRL, al
        ret

act_mode3:
        mov     al, 36h
        out     PIT_CTRL, al
        jmp     count_ffff

act_mode0_cw_only:                      ; datasheet: OUT goes low
        mov     al, 30h
        out     PIT_CTRL, al
        ret

act_latch:                              ; counter latch command
        xor     al, al
        out     PIT_CTRL, al
        call    short_wait
        in      al, PIT_CNT0
        call    short_wait
        in      al, PIT_CNT0
        ret

act_mode0_count:                        ; count write in mode 0: OUT low
        jmp     count_ffff

act_pcmdrv_order:                       ; unmask first (IF=0), then 34h
        in      al, PIC_IMR
        and     al, 0FEh
        out     PIC_IMR, al
        mov     al, 34h
        out     PIT_CTRL, al
        jmp     count_ffff

; --- Output helpers -----------------------------------------------------------
puts:   mov     ah, 09h
        int     21h
        ret

putc:   push    dx
        mov     dl, al
        mov     ah, 02h
        int     21h
        pop     dx
        ret

putdigit:
        add     al, '0'
        jmp     putc

puthex8:
        push    ax
        mov     cl, 4
        shr     al, cl
        call    .nib
        pop     ax
        and     al, 0Fh
.nib:   cmp     al, 10
        jb      .d
        add     al, 'A'-10-'0'
.d:     add     al, '0'
        jmp     putc

; --- IRQ0 handler ---------------------------------------------------------------
irq0_handler:
        push    ax
        inc     word [cs:ticks]
        mov     al, 20h                 ; non-specific EOI
        out     PIC_CMD, al
        pop     ax
        iret

; --- Data --------------------------------------------------------------------------
tests:
        dw      act_none,          lbl_none
        dw      act_mode2,         lbl_mode2
        dw      act_mode2_cw_only, lbl_mode2cw
        dw      act_mode3,         lbl_mode3
        dw      act_latch,         lbl_latch
        dw      act_mode0_cw_only, lbl_mode0cw
        dw      act_mode0_count,   lbl_mode0cnt
        dw      act_pcmdrv_order,  lbl_pcmdrv
        dw      0, 0

msg_head    db  'IRQ0PROB - stale IRQ0 vs. PIT counter 0 control word', 13, 10, '$'
msg_init    db  'At start: IMR=$'
msg_init2   db  ' IRR=$'
msg_init3   db  ' (IRR bit 0 = $'
msg_paren   db  ')'
msg_crlf    db  13, 10, '$'
msg_cols    db  'Test                 (b a n) x4', 13, 10, '$'
lbl_none    db  'T1 nothing          $'
lbl_mode2   db  'T2 34h+count (mode2)$'
lbl_mode2cw db  'T3 34h only         $'
lbl_mode3   db  'T4 36h+count (mode3)$'
lbl_latch   db  'T5 latch cmd 00h    $'
lbl_mode0cw db  'T6 30h only (mode0) $'
lbl_mode0cnt db 'T7 count only, mode0$'
lbl_pcmdrv  db  'T8 unmask, then 34h $'
msg_legend  db  13, 10
            db  'b: IRR bit 0 before the action (setup check, expect 1)', 13, 10
            db  'a: IRR bit 0 after the action, IRQ0 still masked', 13, 10
            db  'n: IRQ0 interrupts taken after unmasking', 13, 10
            db  'Datasheets: T2/T3/T4/T5/T8 keep it (a=1 n=1); T6/T7 drop it.', 13, 10
            db  '86Box fix / NP2kai: T2/T3/T4/T8 drop it as well (a=0 n=0).', 13, 10, '$'

orig_imr    db  0
init_irr    db  0
r_before    db  0
r_after     db  0
ticks       dw  0
old08       dd  0
