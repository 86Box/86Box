;
; 86Box		A hypervisor and IBM PC system emulator that specializes in
;		running old operating systems and software designed for IBM
;		PC systems and compatibles from 1981 through fairly recent
;		system designs based on the PCI bus.
;
;		This file is part of the 86Box distribution.
;
;		Option ROM providing the INT 15h, AH=C2h PS/2 pointing device
;		BIOS services for the Chips & Technologies F82C710 UPC
;		PS/2 QuickPort mouse, both when the mouse port is built into
;		an F82C710 (configured through its configuration registers)
;		and when it is a standalone card at 02D4h.
;
;		Assemble with NBASM:
;
;		    nbasm16 f82c710_mouse.asm f82c710_mouse.rom
;
; Authors:	Sergey Kiselev (original PS/2 mouse BIOS code, Xi 8088 BIOS,
;		    https://github.com/skiselev/8088_bios, ps2aux.inc),
;		86Box contributors.
;
;		Copyright 2010-2026 Sergey Kiselev.
;		Copyright 2026 86Box contributors.
;
;		This program is free software: you can redistribute it and/or
;		modify it under the terms of the GNU General Public License
;		as published by the Free Software Foundation, either version 3
;		of the License, or (at your option) any later version.
;
;		This program is distributed in the hope that it will be
;		useful, but WITHOUT ANY WARRANTY; without even the implied
;		warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
;		PURPOSE.  See the GNU General Public License for more details.
;
;		You should have received a copy of the GNU General Public
;		License along with this program.  If not, see
;		<http://www.gnu.org/licenses/>.
;
; Notes:
;   - The mouse data port is at BASE, the status/control port at BASE+1.
;   - On an F82C710, the mouse base is register 0Dh (base >> 2).  If the
;     system BIOS did not set it, 02D4h is programmed.
;   - IRQ: AT-class systems (model byte FCh) use IRQ 12 or IRQ 2/9 (INT 74h
;     and INT 71h are both hooked, and chain on if the mouse is not the
;     source); everything else uses IRQ 2 (INT 0Ah).
;   - The ROM has no EBDA to use, so it takes 1 KB off the top of conventional
;     memory and records its segment in the BDA intra-application
;     communication area at 0040:00F0.
;

ROM_SIZE	equ	2048
ROM_BLOCKS	equ	4
ROM_LAST	equ	07FFh

BDA_SEG		equ	0040h
BDA_MEMSIZE	equ	0013h
BDA_EQUIP	equ	0010h
BDA_ICA		equ	00F0h

; UPC mouse status/control bits
STAT_DEV_IDLE	equ	01h
STAT_RX_FULL	equ	02h
STAT_TX_IDLE	equ	04h
STAT_RESET	equ	08h
STAT_INTS_ON	equ	10h
STAT_CLEAR	equ	40h
STAT_ENABLE	equ	80h
STAT_ENINT	equ	90h		; STAT_ENABLE + STAT_INTS_ON

; F82C710 configuration
UPC_STD_BASE	equ	02D4h
UPC_STD_REG	equ	0B5h		; 02D4h >> 2
UPC_CFG_VAL	equ	0ACh		; configuration index port is at 02B0h
UPC_CFG_CRI	equ	02B0h
UPC_CFG_CAP	equ	02B1h
UPC_CFG_VERIFY	equ	53h		; 0FFh - UPC_CFG_VAL
UPC_REG_MOUSE	equ	0Dh
UPC_REG_EXIT	equ	0Fh

; Layout of the 1 KB RAM block
D_FLAGS1	equ	0		; bits 2-0: index into D_DATA
D_FLAGS2	equ	1		; bit 7: driver installed, bits 2-0: package size - 1
D_DATA		equ	2		; 8 bytes
D_DRIVER	equ	10		; far pointer to the driver
D_BASE		equ	14		; UPC mouse data port
D_OLD15		equ	16		; far pointer to the previous INT 15h
D_ENT		equ	20		; 3 far pointers: previous INT 74h, 71h, 0Ah

; Offsets for registers on the stack in the INT 15h handler
C2_BP		equ	0
C2_DS		equ	2
C2_DL		equ	4
C2_DH		equ	5
C2_CL		equ	6
C2_CH		equ	7
C2_BL		equ	8
C2_BH		equ	9
C2_AL		equ	10
C2_AH		equ	11
C2_FLAGS	equ	16

.model tiny
.286
.code
	orgnf	0

;=========================================================================
; Option ROM header
;-------------------------------------------------------------------------
	db	055h, 0AAh
	db	ROM_BLOCKS
	jmp	rom_init

;=========================================================================
; load_ds - point DS to our RAM block
; Output:	DS = our segment
; Destroys:	AX
;-------------------------------------------------------------------------
load_ds:
	mov	ax,BDA_SEG
	mov	ds,ax
	mov	ds,[BDA_ICA]
	ret

;=========================================================================
; upc_disable / upc_enable - mask / unmask the mouse interrupt
; Destroys:	AX, DX
;-------------------------------------------------------------------------
upc_disable:
	mov	dx,[D_BASE]
	inc	dx
	mov	al,STAT_ENABLE
	out	dx,al
	ret

; If a byte arrived while the interrupt was masked, deliver it now,
; otherwise the UPC would never raise the interrupt again.
upc_enable:
	mov	dx,[D_BASE]
	inc	dx
	mov	al,STAT_ENINT
	out	dx,al
	in	al,dx
	test	al,STAT_RX_FULL
	jz	ue_ret
	call	process_byte
ue_ret:
	ret

;=========================================================================
; upc_read - read a byte from the mouse
; Output:	AL = byte, CF = 1 on timeout
;-------------------------------------------------------------------------
upc_read:
	push	cx
	push	dx
	push	si
	mov	dx,[D_BASE]
	inc	dx
	mov	si,16
ur_outer:
	xor	cx,cx
ur_wait:
	in	al,dx
	test	al,STAT_RX_FULL
	jnz	ur_go
	loop	ur_wait
	dec	si
	jnz	ur_outer
	stc
	jmp	short ur_ret
ur_go:
	dec	dx
	in	al,dx
	clc
ur_ret:
	pop	si
	pop	dx
	pop	cx
	ret

;=========================================================================
; upc_send - send a byte to the mouse and wait for the acknowledge
; Input:	AL = byte
; Output:	CF = 0 - success
;		CF = 1 - AH = 03h - timeout / interface error
;			 AH = 04h - resend requested
;-------------------------------------------------------------------------
upc_send:
	push	bx
	push	cx
	push	dx
	mov	bl,al
	mov	dx,[D_BASE]
	inc	dx
	in	al,dx
	test	al,STAT_RX_FULL		; discard stale data
	jz	us_wait
	dec	dx
	in	al,dx
	inc	dx
us_wait:
	xor	cx,cx
us_loop:
	in	al,dx
	test	al,STAT_TX_IDLE
	jnz	us_go
	loop	us_loop
	jmp	short us_timeout
us_go:
	dec	dx
	mov	al,bl
	out	dx,al
	call	upc_read
	jc	us_timeout
	cmp	al,0FAh			; ACK
	je	us_ok
	cmp	al,0FEh			; resend
	jne	us_timeout
	mov	ah,04h
	stc
	jmp	short us_ret
us_timeout:
	mov	ah,03h
	stc
	jmp	short us_ret
us_ok:
	clc
us_ret:
	pop	dx
	pop	cx
	pop	bx
	ret

;=========================================================================
; process_byte - read a byte from the mouse, and call the driver once
;                a whole package has been received
; Input:	DS = our segment
;-------------------------------------------------------------------------
process_byte:
	pusha
	mov	dx,[D_BASE]
	in	al,dx
	mov	ah,al			; save to AH

	mov	al,[D_FLAGS2]
	test	al,80h
	jz	pb_exit			; no mouse driver installed

	mov	al,[D_FLAGS1]
	and	al,07h			; bits 2-0 are index in buffer
	mov	bx,D_DATA
	add	bl,al
	mov	[bx],ah			; save data to the buffer

	mov	ah,[D_FLAGS2]
	and	ah,07h			; bits 2-0 are package size - 1

	cmp	al,ah			; enough bytes in the buffer?
	jae	pb_call
	inc	byte [D_FLAGS1]		; increment the index
	jmp	short pb_exit

;-------------------------------------------------------------------------
; 3 bytes (standard PS/2) and 4 bytes (MS IntelliMouse) packages are
; supported.  Stack layout (bX is byte X of the package):
;	- 3 bytes: 00 00 b2 00 b1 00 b0 00
;	- 4 bytes: 00 00 b3 00 b2 00 b0 b1
;-------------------------------------------------------------------------
pb_call:
	cmp	ah,03h
	je	pb_four
	xor	ax,ax
	mov	al,[D_DATA]
	push	ax
	mov	al,[D_DATA+1]
	push	ax
	mov	al,[D_DATA+2]
	push	ax
	mov	al,00h
	push	ax
	jmp	short pb_do

pb_four:
	mov	ah,[D_DATA+1]
	mov	al,[D_DATA]
	push	ax
	mov	ah,00h
	mov	al,[D_DATA+2]
	push	ax
	mov	al,[D_DATA+3]
	push	ax
	mov	al,00h
	push	ax

pb_do:
	sti
	call	far [D_DRIVER]
	add	sp,0008h		; remove parameters from the stack
	and	byte [D_FLAGS1],0F8h	; reset mouse data index
pb_exit:
	popa
	ret

;=========================================================================
; Mouse hardware interrupt service routines.
;
; The stubs reserve a far pointer slot on the stack, so that the interrupt
; can be chained to the previous handler with a RETF if the mouse is not
; the source of the interrupt.
;-------------------------------------------------------------------------
isr_irq12:
	push	ax
	push	ax
	mov	al,0
	jmp	short isr_common

isr_irq9:
	push	ax
	push	ax
	mov	al,1
	jmp	short isr_common

isr_irq2:
	push	ax
	push	ax
	mov	al,2

isr_common:
	push	bp
	mov	bp,sp
	push	ax
	push	bx
	push	dx
	push	ds
	xor	ah,ah
	mov	bx,ax
	shl	bx,2			; index in D_ENT
	call	load_ds
	mov	ax,[bx+D_ENT]
	mov	[bp+2],ax
	mov	ax,[bx+D_ENT+2]
	mov	[bp+4],ax

	mov	dx,[D_BASE]
	inc	dx
	in	al,dx
	test	al,STAT_RX_FULL
	jz	isr_chain		; not our interrupt

	mov	al,20h
	cmp	bx,8
	je	isr_eoi_master
	out	0A0h,al			; slave PIC
isr_eoi_master:
	out	20h,al
	call	process_byte
	pop	ds
	pop	dx
	pop	bx
	pop	ax
	pop	bp
	add	sp,4
	iret

isr_chain:
	pop	ds
	pop	dx
	pop	bx
	pop	ax
	pop	bp
	retf

;=========================================================================
; int15_hook - INT 15h handler, only function AH=C2h is handled
;-------------------------------------------------------------------------
int15_hook:
	cmp	ah,0C2h
	jne	int15_chain
	jmp	int15_c2
int15_chain:
	push	ax
	push	ax
	push	bp
	mov	bp,sp
	push	ds
	push	bx
	mov	bx,BDA_SEG
	mov	ds,bx
	mov	ds,[BDA_ICA]
	mov	bx,[D_OLD15]
	mov	[bp+2],bx
	mov	bx,[D_OLD15+2]
	mov	[bp+4],bx
	pop	bx
	pop	ds
	pop	bp
	retf

;=========================================================================
; int15_c2 - mouse functions
; Input:
;	AH = 0C2h - mouse functions
;	AL - function:
;		00h - enable / disable PS/2 mouse
;		01h - reset PS/2 mouse
;		02h - set sample rate
;		03h - set resolution
;		04h - read device type
;		05h - initialize PS/2 mouse
;		06h - set scaling or get status
;		07h - set PS/2 mouse driver address
; Output:
;	AH - exit status:
;		00h - no error
;		01h - invalid function call
;		02h - invalid input value
;		03h - interface error
;		04h - request for resend received
;		05h - no driver installed (function 0C207h has not been called)
;	CF = 1 - error
;-------------------------------------------------------------------------
int15_c2:
	push	ax
	push	bx
	push	cx
	push	dx
	push	ds
	push	bp
	mov	bp,sp			; establish stack addressing
	call	load_ds
	mov	bl,[bp+C2_AL]
	cmp	bl,08h
	jb	c2_valid
	mov	ah,01h			; invalid function call
	jmp	short c2_fail
c2_valid:
	call	upc_disable
	mov	bl,[bp+C2_AL]
	xor	bh,bh
	shl	bx,1			; address words
	cs:
	mov	bx,[bx+c2_dispatch]
	call	bx			; returns CF = 1 and AH = error on failure
	jc	c2_fail
	mov	ah,00h			; no error
	and	byte [bp+C2_FLAGS],0FEh	; clear CF
	jmp	short c2_exit
c2_fail:
	or	byte [bp+C2_FLAGS],01h	; set CF
c2_exit:
	mov	[bp+C2_AH],ah		; save return status
	call	upc_enable
	pop	bp
	pop	ds
	pop	dx
	pop	cx
	pop	bx
	pop	ax
	iret

c2_dispatch:
	dw	c2_f00
	dw	c2_f01
	dw	c2_f02
	dw	c2_f03
	dw	c2_f04
	dw	c2_f05
	dw	c2_f06
	dw	c2_f07

;=========================================================================
; The functions below return CF = 0 on success, or CF = 1 and the error
; code in AH on failure.
;=========================================================================

;=========================================================================
; c2_f00 - enable / disable PS/2 mouse
; Input:
;	AX = 0C200h
;	BH - sub-function:
;		00h - disable
;		01h - enable
;-------------------------------------------------------------------------
c2_f00:
	mov	bh,[bp+C2_BH]
	cmp	bh,01h
	ja	f00_e1			; invalid sub-function

	test	byte [D_FLAGS2],80h	; driver installed?
	jz	f00_e5			; no driver installed

	cmp	bh,00h
	je	f00_dis
	mov	al,0F4h			; device enable command
	jmp	short f00_send
f00_dis:
	mov	al,0F5h			; device disable command
f00_send:
	call	upc_send
	ret
f00_e1:
	mov	ah,01h
	stc
	ret
f00_e5:
	mov	ah,05h
	stc
	ret

;=========================================================================
; c2_f01 - reset PS/2 mouse
; Input:
;	AX = 0C201h
; Output:
;	BL - Basic Assurance Test (BAT) completion status
;	     0AAh - BAT successful
;	     0FCh - BAT error
;	BH = device ID
;-------------------------------------------------------------------------
c2_f01:
	mov	cx,10			; try the reset 10 times
f01_retry:
	mov	al,0FFh			; reset auxiliary device, set defaults
	call	upc_send
	jnc	f01_got			; no error - continue
	cmp	ah,03h			; timeout error?
	loopz	f01_retry		; try again
	stc
	ret
f01_got:
	call	upc_read
	jc	f01_e3			; interface error
	mov	[bp+C2_BL],al
	call	upc_read
	jc	f01_e3			; interface error
	mov	[bp+C2_BH],al
	clc
	ret
f01_e3:
	mov	ah,03h
	stc
	ret

;=========================================================================
; c2_f02 - set sample rate
; Input:
;	AX = 0C202h
;	BH - sample rate:
;		00h - 10 samples per second
;		01h - 20 samples per second
;		02h - 40 samples per second
;		03h - 60 samples per second
;		04h - 80 samples per second
;		05h - 100 samples per second
;		06h - 200 samples per second
;-------------------------------------------------------------------------
c2_f02:
	mov	bh,[bp+C2_BH]
	cmp	bh,06h
	ja	f02_e2			; invalid input value
	mov	bl,bh
	mov	bh,00h			; rate index in BX

	mov	al,0F3h			; set sample rate
	call	upc_send
	jc	f02_ret			; error

	cs:
	mov	al,[bx+c2_rate_table]
	call	upc_send
f02_ret:
	ret
f02_e2:
	mov	ah,02h
	stc
	ret

c2_rate_table:
	db	10, 20, 40, 60, 80, 100, 200

;=========================================================================
; c2_f03 - set resolution
; Input:
;	AX = 0C203h
;	BH - resolution value:
;		00h - 1 count per millimeter
;		01h - 2 counts per millimeter
;		02h - 4 counts per millimeter
;		03h - 8 counts per millimeter
;-------------------------------------------------------------------------
c2_f03:
	mov	bh,[bp+C2_BH]
	cmp	bh,03h
	ja	f03_e2			; invalid input value

	mov	al,0E8h			; set resolution
	call	upc_send
	jc	f03_ret			; error

	mov	al,bh
	call	upc_send
f03_ret:
	ret
f03_e2:
	mov	ah,02h
	stc
	ret

;=========================================================================
; c2_f04 - read device type
; Input:
;	AX = 0C204h
; Output:
;	BH = device type
;-------------------------------------------------------------------------
c2_f04:
	mov	al,0F2h			; read device type
	call	upc_send
	jc	f04_ret			; error
	call	upc_read
	jc	f04_e3
	mov	[bp+C2_BH],al
	clc
f04_ret:
	ret
f04_e3:
	mov	ah,03h
	stc
	ret

;=========================================================================
; c2_f05 - initialize PS/2 mouse
; Input:
;	AX = 0C205h
;	BH = data package size in bytes (03h or 04h)
;-------------------------------------------------------------------------
c2_f05:
	mov	bh,[bp+C2_BH]
	cmp	bh,03h
	jb	f05_e2			; invalid input value
	cmp	bh,04h
	ja	f05_e2			; invalid input value
	dec	bh

	mov	al,[D_FLAGS2]
	and	al,0F8h			; mask out package size bits
	or	al,bh			; add the new package size
	mov	[D_FLAGS2],al

	mov	cx,5			; try the reset 5 times
f05_retry:
	mov	al,0FFh			; reset auxiliary device, set defaults
	call	upc_send
	jnc	f05_got			; no error - continue
	cmp	ah,03h			; timeout error?
	loopz	f05_retry		; try again
	stc
	ret
f05_got:
	call	upc_read
	jc	f05_e3			; interface error
	call	upc_read
	jc	f05_e3			; interface error
	clc
	ret
f05_e2:
	mov	ah,02h
	stc
	ret
f05_e3:
	mov	ah,03h
	stc
	ret

;=========================================================================
; c2_f06 - set scaling or get status
; Input:
;	AX = 0C206h
;	BH - sub-function:
;		00h - return status
;		01h - set scaling factor to 1:1
;		02h - set scaling factor to 2:1
; Output:
;	if BH = 00h on entry:
;		BL - status byte 1:
;			bit 0 = 1 - right button pressed
;			bit 1 = 0 - reserved
;			bit 2 = 1 - left button pressed
;			bit 3 = 0 - reserved
;			bit 4 = 0 - 1:1 scaling, 1 - 2:1 scaling
;			bit 5 = 0 - disable, 1 - enable
;			bit 6 = 0 - stream mode, 1 - remote mode
;			bit 7 = 0 - reserved
;		CL - status byte 2 (resolution, 00h to 03h)
;		DL - status byte 3 (sample rate)
;-------------------------------------------------------------------------
c2_f06:
	mov	bh,[bp+C2_BH]
	cmp	bh,02h
	ja	f06_e1			; invalid sub-function
	je	f06_scale21
	cmp	bh,01h
	je	f06_scale11
					; BH == 0, return status
	mov	al,0E9h			; request status command
	call	upc_send
	jc	f06_ret			; error
	call	upc_read
	jc	f06_e3			; interface error
	mov	[bp+C2_BL],al
	call	upc_read
	jc	f06_e3			; interface error
	mov	[bp+C2_CL],al
	call	upc_read
	jc	f06_e3			; interface error
	mov	[bp+C2_DL],al
	clc
	ret

f06_scale21:
	mov	al,0E7h			; set 2:1 scaling factor command
	jmp	short f06_send
f06_scale11:
	mov	al,0E6h			; set 1:1 scaling factor command
f06_send:
	call	upc_send
f06_ret:
	ret
f06_e1:
	mov	ah,01h
	stc
	ret
f06_e3:
	mov	ah,03h
	stc
	ret

;=========================================================================
; c2_f07 - set PS/2 mouse driver
; Input:
;	AX = 0C207h
;	ES:BX - pointer to mouse driver
;-------------------------------------------------------------------------
c2_f07:
	mov	bx,[bp+C2_BL]
	mov	[D_DRIVER],bx
	mov	ax,es
	mov	[D_DRIVER+2],ax
	or	ax,ax
	jnz	f07_set
	or	bx,bx
	jnz	f07_set
	and	byte [D_FLAGS2],7Fh	; remove handler
	clc
	ret
f07_set:
	or	byte [D_FLAGS2],80h
	clc
	ret

;=========================================================================
; hook_vec - hook an interrupt vector, saving the previous one
; Input:
;	DS = our segment, ES = 0000h
;	DI = vector address
;	BX = where to save the previous vector
;	AX = offset of the new handler (the segment is CS)
;-------------------------------------------------------------------------
hook_vec:
	push	ax
	es:
	mov	ax,[di]
	mov	[bx],ax
	es:
	mov	ax,[di+2]
	mov	[bx+2],ax
	pop	ax
	es:
	mov	[di],ax
	push	cs
	pop	ax
	es:
	mov	[di+2],ax
	ret

;=========================================================================
; print_str - print the zero-terminated string at CS:SI
;-------------------------------------------------------------------------
print_str:
	cs:
	lodsb
	or	al,al
	jz	ps_ret
	mov	ah,0Eh
	mov	bx,0007h
	int	10h
	jmp	short print_str
ps_ret:
	ret

;=========================================================================
; print_hex - print AX as four hex digits
;-------------------------------------------------------------------------
print_hex:
	mov	cx,4
ph_loop:
	rol	ax,4
	push	ax
	and	al,0Fh
	add	al,'0'
	cmp	al,'9'
	jbe	ph_digit
	add	al,07h
ph_digit:
	mov	ah,0Eh
	mov	bx,0007h
	int	10h
	pop	ax
	loop	ph_loop
	ret

;=========================================================================
; rom_init - option ROM initialization, called by the system BIOS
;-------------------------------------------------------------------------
rom_init:
	pushf
	pusha
	push	ds
	push	es
	cld

;-------------------------------------------------------------------------
; Look for an F82C710: unlock its configuration registers, and see if
; the index register can be read back.
;-------------------------------------------------------------------------
	mov	dx,02FAh
	mov	al,055h
	out	dx,al
	mov	dx,03FAh
	mov	al,0AAh			; 0FFh - first value
	out	dx,al
	mov	al,036h
	out	dx,al
	mov	al,UPC_CFG_VAL
	out	dx,al
	mov	dx,02FAh
	mov	al,UPC_CFG_VERIFY
	out	dx,al

	mov	dx,UPC_CFG_CRI
	mov	al,UPC_REG_MOUSE
	out	dx,al
	in	al,dx
	cmp	al,UPC_REG_MOUSE
	jne	ri_standalone

	inc	dx			; configuration access port
	in	al,dx
	or	al,al			; already configured by the system BIOS?
	jnz	ri_leave_cfg
	mov	al,UPC_STD_REG
	out	dx,al
ri_leave_cfg:
	mov	bl,al
	dec	dx
	mov	al,UPC_REG_EXIT		; leave configuration mode
	out	dx,al
	inc	dx
	out	dx,al
	xor	bh,bh
	shl	bx,2
	mov	si,bx
	jmp	short ri_probe

ri_standalone:
	mov	si,UPC_STD_BASE

;-------------------------------------------------------------------------
; Make sure there actually is a mouse port there.
;-------------------------------------------------------------------------
ri_probe:
	mov	dx,si
	inc	dx
	in	al,dx
	cmp	al,0FFh
	jne	ri_present
	jmp	ri_exit

ri_present:
	mov	al,STAT_CLEAR		; clear the port
	out	dx,al
	mov	al,STAT_ENINT
	out	dx,al

;-------------------------------------------------------------------------
; Take 1 KB off the top of conventional memory for our data.
;-------------------------------------------------------------------------
	mov	ax,BDA_SEG
	mov	ds,ax
	mov	ax,[BDA_MEMSIZE]
	shl	ax,6
	cmp	ax,[BDA_ICA]		; already installed?
	jne	ri_install
	jmp	ri_exit
ri_install:
	mov	ax,0F000h
	mov	es,ax
	es:
	mov	dl,[0FFFEh]		; model byte, FCh = AT
	mov	ax,[BDA_MEMSIZE]
	dec	ax
	mov	[BDA_MEMSIZE],ax
	shl	ax,6
	mov	[BDA_ICA],ax
	mov	es,ax
	push	dx
	xor	ax,ax
	xor	di,di
	mov	cx,512
	rep
	stosw
	pop	dx
	push	es
	pop	ds
	mov	[D_BASE],si

;-------------------------------------------------------------------------
; Hook the interrupts.
;-------------------------------------------------------------------------
	xor	ax,ax
	mov	es,ax
	cli

	mov	bx,D_OLD15
	mov	di,0054h
	mov	ax,offset int15_hook
	call	hook_vec

	cmp	dl,0FCh
	jne	ri_xt

	mov	bx,D_ENT		; IRQ 12
	mov	di,01D0h
	mov	ax,offset isr_irq12
	call	hook_vec
	mov	bx,D_ENT+4		; IRQ 2/9
	mov	di,01C4h
	mov	ax,offset isr_irq9
	call	hook_vec

	in	al,0A1h
	and	al,0EDh			; unmask IRQ 9 and IRQ 12
	out	0A1h,al
	jmp	short ri_unmask_master

ri_xt:
	mov	bx,D_ENT+8		; IRQ 2
	mov	di,0028h
	mov	ax,offset isr_irq2
	call	hook_vec

ri_unmask_master:
	in	al,21h
	and	al,0FBh			; unmask IRQ 2
	out	21h,al

;-------------------------------------------------------------------------
; Report a pointing device in the equipment flags, and display the banner.
;-------------------------------------------------------------------------
	mov	ax,BDA_SEG
	mov	ds,ax
	or	byte [BDA_EQUIP],04h

	mov	si,offset msg_banner
	call	print_str
	mov	ds,[BDA_ICA]
	mov	ax,[D_BASE]
	call	print_hex
	mov	si,offset msg_end
	call	print_str

ri_exit:
	pop	es
	pop	ds
	popa
	popf
	retf

msg_banner:
	db	'PS/2 QuickPort mouse BIOS (F82C710) at ', 0
msg_end:
	db	'h', 0Dh, 0Ah, 0

;=========================================================================
; Padding and checksum
;-------------------------------------------------------------------------
	org	ROM_LAST
	db	0
	.checksum ROM_SIZE ROM_LAST

.end
