@ VCkit's ARM assembly V30 core (WonderSwan CPU), for the old 3DS's ARM11.
@ Written for VCkit; it runs alongside Mednafen's C core (v30mz.c), on the same
@ registers (vckit_v30 in v30fast.h). Ideas taken from how fast GBA/DS-era
@ emulators are built (NitroSwan's ARMV30MZ among them): no code from them.
@
@ Why it is faster than the C core:
@  - the program counter is a host pointer (PCP): fetching a byte is one load,
@    instead of segment*16 + offset, a page lookup and a store, every byte
@  - each instruction ends by jumping straight to the next one's handler
@    through a 256-entry table (no loop, no switch bounds check)
@  - the hot state (state block, PC pointer, cycle counter, table, PC limit)
@    stays in ARM registers for the whole run
@
@ The rules it keeps, so its results match the C core exactly:
@  - an opcode it has no handler for goes to the C handler (vckit_v30_fallback),
@    after the PC and the cycle counters are stored; afterwards everything is
@    read back (C may have switched banks, segments or taken an interrupt)
@  - cycles are subtracted where the C handler does its CLK, so the sound,
@    which reads the timestamp during RAM writes, sees the same time
@  - the code window: PCP is only used while the whole next instruction lies
@    in the same 64 KB bank and the same 64 KB segment. LIM is the last
@    allowed value of PCP after the opcode byte (6 bytes before the window's
@    end: an instruction is at most 6 bytes without prefixes, and the next
@    opcode must also be readable). Past it, C runs that instruction (v_edge).
@    If the code is not in fast memory (cartridge SRAM), LIM is 0 and every
@    instruction goes to C.
@  - the interrupt check: C checks before every instruction. Only C code can
@    make an interrupt pending or set IF (port writes, STI, POPF, IRET and
@    interrupts are all done in C), and C checks right after each of its
@    instructions, so between C instructions the check would always find
@    nothing to do; this core skips it.
@
@ Registers: r4 = T (vckit_v30), r5 = PCP, r6 = CYC (v30mz_ICount),
@ r7 = OPT (opcode table), r8 = LIM. r9-r11 are free for handlers and survive
@ calls; r0-r3, r12, lr do not. On entry to a handler r0 = the opcode byte and
@ PCP points just after it.

#if defined(__arm__) && !defined(VCKIT_NO_ASM)
        .syntax unified
        .arch   armv6k
        .arm

T       .req    r4
PCP     .req    r5
CYC     .req    r6
OPT     .req    r7
LIM     .req    r8

@ vckit_v30 layout (v30fast.h; checked by _Static_assert in v30mz.c)
        .equ    R_AW, 0
        .equ    R_CW, 2
        .equ    R_DW, 4
        .equ    R_BW, 6
        .equ    R_SP, 8
        .equ    R_BP, 10
        .equ    R_IX, 12
        .equ    R_IY, 14
        .equ    B_AL, 0
        .equ    B_AH, 1
        .equ    S_DS1, 16
        .equ    S_PS, 18
        .equ    S_SS, 20
        .equ    S_DS0, 22
        .equ    O_PC, 24
        .equ    F_S, 28         @ SignVal: SF = negative
        .equ    F_A, 32         @ AuxVal: AF = non-zero
        .equ    F_O, 36         @ OverVal: OF = non-zero
        .equ    F_Z, 40         @ ZeroVal: ZF = zero
        .equ    F_C, 44         @ CarryVal: CF = non-zero
        .equ    F_P, 48         @ ParityVal: PF = parity of the low byte
        .equ    O_PAGE, 64
        .equ    O_EBDS, 128
        .equ    O_EBSS, 132
        .equ    O_PCBASE, 136
        .equ    O_PCLO, 140
        .equ    O_TSK, 144
        .equ    O_SPOS, 148
        .equ    O_ICP, 152
        .equ    O_TSP, 156
        .equ    O_PFX, 160
        .equ    O_EO, 164
        .equ    O_EA, 168

@ ---------------------------------------------------------------------------
@ macros

@ end of an instruction that takes clk cycles: stop if none are left, else on
@ to the next one (or to C, if it may not fit in the code window)
        .macro  NEXT clk
        ldrb    r0, [PCP], #1
        subs    CYC, CYC, #\clk
        ble     v_out
        cmp     PCP, LIM
        ldrls   pc, [OPT, r0, lsl #2]
        b       v_edge
        .endm

@ same, cycles already subtracted (the C handler counts them before a write)
        .macro  NEXT0
        ldrb    r0, [PCP], #1
        cmp     CYC, #0
        ble     v_out
        cmp     PCP, LIM
        ldrls   pc, [OPT, r0, lsl #2]
        b       v_edge
        .endm

@ byte register offsets in vckit_v30: AL CL DL BL AH CH DH BH = 0 2 4 6 1 3 5 7
        .macro  RB_REG dst, m           @ named by ModRM bits 3-5
        and     \dst, \m, #0x18
        mov     \dst, \dst, lsr #2
        tst     \m, #0x20
        orrne   \dst, \dst, #1
        .endm
        .macro  RB_RM dst, m            @ named by bits 0-2
        and     \dst, \m, #3
        mov     \dst, \dst, lsl #1
        tst     \m, #4
        orrne   \dst, \dst, #1
        .endm
        .macro  RW_REG dst, m           @ word register, bits 3-5
        and     \dst, \m, #0x38
        mov     \dst, \dst, lsr #2
        .endm
        .macro  RW_RM dst, m            @ word register, bits 0-2
        and     \dst, \m, #7
        mov     \dst, \dst, lsl #1
        .endm

@ SignVal = ZeroVal = ParityVal = the result, sign-extended (as Mednafen does)
        .macro  F_SZPB r
        sxtb    r12, \r
        str     r12, [T, #F_S]
        str     r12, [T, #F_Z]
        str     r12, [T, #F_P]
        .endm
        .macro  F_SZPW r
        sxth    r12, \r
        str     r12, [T, #F_S]
        str     r12, [T, #F_Z]
        str     r12, [T, #F_P]
        .endm

@ PUSH r1 (16-bit) / POP into r0, on SS:SP (never the prefix: Mednafen uses SS)
        .macro  PUSHW
        ldrh    r2, [T, #R_SP]
        ldrh    r3, [T, #S_SS]
        sub     r2, r2, #2
        strh    r2, [T, #R_SP]
        uxth    r2, r2
        add     r0, r2, r3, lsl #4
        bl      v_wr16
        .endm
        .macro  POPW
        ldrh    r2, [T, #R_SP]
        ldrh    r3, [T, #S_SS]
        add     r0, r2, r3, lsl #4
        bl      v_rd16
        ldrh    r2, [T, #R_SP]
        add     r2, r2, #2
        strh    r2, [T, #R_SP]
        .endm

@ relative jump by r0 (sign-extended): inside the window it is just PCP += r0
        .macro  JREL clk
        add     r1, PCP, r0
        ldr     r2, [T, #O_PCLO]
        cmp     r1, r2
        cmphs   LIM, r1
        blo     9f
        mov     PCP, r1
        NEXT    \clk
9:      bl      v_jfar
        NEXT    \clk
        .endm

@ jump to offset r0 (16-bit) in the same segment
        .macro  JABS clk
        ldr     r2, [T, #O_PCBASE]
        add     r1, r2, r0
        ldr     r2, [T, #O_PCLO]
        cmp     r1, r2
        cmphs   LIM, r1
        blo     9f
        mov     PCP, r1
        NEXT    \clk
9:      strh    r0, [T, #O_PC]
        bl      v_encode
        NEXT    \clk
        .endm

@ ---------------------------------------------------------------------------
        .text
        .align  2

@ void vckit_v30_run(void): run until v30mz_ICount <= 0. Called by v30mz.c
@ with cycles left and the interrupt check done; runs at least one instruction.
        .global vckit_v30_run
        .type   vckit_v30_run, %function
vckit_v30_run:
        push    {r3-r11, lr}            @ 10 registers: keeps the stack 8-byte aligned for C
        ldr     T, =vckit_v30
        b       v_run

@ back from C: r0 = 1 to go on, 0 to stop (C has stored everything)
v_after:
        cmp     r0, #0
        beq     v_exit
v_run:
        ldr     r2, [T, #O_ICP]
        ldr     CYC, [r2]
        bl      v_encode
        bl      v_segs
        ldr     OPT, =v_optab
        ldrb    r0, [PCP], #1
        cmp     PCP, LIM
        ldrls   pc, [OPT, r0, lsl #2]
        b       v_edge

@ out of cycles (PCP is past the next opcode)
v_out:
        sub     PCP, PCP, #1
        bl      v_sync
v_exit:
        pop     {r3-r11, pc}

@ the next instruction may not fit in the code window: C runs it
v_edge:
        sub     PCP, PCP, #1
        bl      v_sync
        bl      vckit_v30_step
        b       v_after

@ no handler here: the C handler runs it (r0 = opcode)
v_fb:
        bl      v_sync
        bl      vckit_v30_fallback
        b       v_after

@ store PC, ICount and timestamp for C. Keeps r0.
v_sync:
        ldr     r2, [T, #O_PCBASE]
        sub     r2, PCP, r2
        strh    r2, [T, #O_PC]
v_synccyc:                              @ cycles only; keeps r0 and r1
        ldr     r2, [T, #O_ICP]
        str     CYC, [r2]
        ldr     r3, [T, #O_TSK]
        sub     r3, r3, CYC
        ldr     r2, [T, #O_TSP]
        str     r3, [r2]
        bx      lr

@ operand bases for DS0 and SS (no prefix). Keeps r0.
v_segs:
        ldrh    r1, [T, #S_DS0]
        mov     r1, r1, lsl #4
        str     r1, [T, #O_EBDS]
        ldrh    r1, [T, #S_SS]
        mov     r1, r1, lsl #4
        str     r1, [T, #O_EBSS]
        bx      lr

@ PS:PC (from vckit_v30) -> PCP, the window (PCLO..LIM) and PCBASE
v_encode:
        ldrh    r0, [T, #O_PC]
        ldrh    r1, [T, #S_PS]
        add     r1, r0, r1, lsl #4      @ linear address (up to 0x10FFEF)
        and     r2, r1, #0xF0000
        add     r2, T, r2, lsr #14
        ldr     r2, [r2, #O_PAGE]       @ the bank's host address
        bic     r1, r1, #0xFF0000       @ offset in the bank
        cmp     r2, #0
        beq     1f
        add     PCP, r2, r1
        sub     r3, PCP, r0
        str     r3, [T, #O_PCBASE]      @ host address of offset 0 (valid inside the window)
        cmp     r1, r0                  @ window start: back to the bank start or the segment start
        movhi   r12, r0
        movls   r12, r1
        sub     r12, PCP, r12
        str     r12, [T, #O_PCLO]
        rsb     r1, r1, #0x10000        @ bytes to the bank end
        rsb     r0, r0, #0x10000        @ bytes to the segment end
        cmp     r1, r0
        movhi   r1, r0
        add     LIM, PCP, r1
        sub     LIM, LIM, #6
        bx      lr
1:      ldr     PCP, =v_dummy           @ not in fast memory: every instruction goes to C
        sub     r3, PCP, r0
        str     r3, [T, #O_PCBASE]
        str     PCP, [T, #O_PCLO]
        mov     LIM, #0
        bx      lr

@ a relative jump that leaves the window: r0 = displacement
v_jfar:
        ldr     r2, [T, #O_PCBASE]
        sub     r1, PCP, r2
        add     r1, r1, r0
        strh    r1, [T, #O_PC]          @ keeps the low 16 bits: wraps in the segment like C
        b       v_encode

        .ltorg

@ ---------------------------------------------------------------------------
@ memory. r0 = linear address (bits 16-19 = bank, as cpu_readmem20 masks it).
@ They keep r9-r11.

@ byte read -> r0
v_rd8:
        and     r1, r0, #0xF0000
        add     r1, T, r1, lsr #14
        ldr     r1, [r1, #O_PAGE]
        bic     r2, r0, #0xFF0000
        cmp     r1, #0
        ldrbne  r0, [r1, r2]
        bxne    lr
        b       vckit_v30_rd            @ cartridge SRAM: the C function

@ word read -> r0 (two byte reads at A and A+1, like Mednafen's PhysRead16)
v_rd16:
        and     r1, r0, #0xF0000
        add     r1, T, r1, lsr #14
        ldr     r1, [r1, #O_PAGE]
        bic     r2, r0, #0xFF0000
        add     r3, r2, #1
        cmp     r1, #0
        cmpne   r3, #0x10000            @ the second byte is in the next bank
        beq     1f
        ldrb    r0, [r1, r2]!
        ldrb    r3, [r1, #1]
        orr     r0, r0, r3, lsl #8
        bx      lr
1:      push    {r0, lr}
        bl      v_rd8
        ldr     r1, [sp]
        str     r0, [sp]
        add     r0, r1, #1
        bl      v_rd8
        pop     {r1, lr}
        orr     r0, r1, r0, lsl #8
        bx      lr

@ byte write: r0 = address, r1 = value (0-255). Internal RAM below 0x2000 is
@ written here; the rest goes to the same C code as before.
v_wr8:
        tst     r0, #0xF0000
        bne     2f
        bic     r0, r0, #0xFF0000
        ldr     r2, [T, #O_SPOS]
        ldrb    r2, [r2]
        cmp     r2, r0, lsr #6
        beq     1f                      @ the sound's wave table: it catches up first (needs the time)
        cmp     r0, #0x2000
        bhs     vckit_v30_ramw          @ tiles, maps, palette: C marks them changed
        ldr     r2, [T, #O_PAGE]        @ bank 0 = wsRAM
        strb    r1, [r2, r0]
        bx      lr
1:      push    {r0, lr}
        bl      v_synccyc
        pop     {r0, lr}
        b       vckit_v30_ramw
2:      push    {r0, lr}
        bl      v_synccyc
        pop     {r0, lr}
        b       vckit_v30_wr

@ word write: r0 = address, r1 = value (0-0xFFFF): bytes at A and A+1
v_wr16:
        tst     r0, #0xF0000
        bne     1f
        bic     r2, r0, #0xFF0000
        add     r3, r2, #1
        cmp     r3, #0x2000
        bhs     1f
        ldr     r12, [T, #O_SPOS]
        ldrb    r12, [r12]
        cmp     r12, r2, lsr #6
        cmpne   r12, r3, lsr #6
        beq     1f
        ldr     r3, [T, #O_PAGE]
        strb    r1, [r3, r2]!
        mov     r1, r1, lsr #8
        strb    r1, [r3, #1]
        bx      lr
1:      push    {r0, r1, r2, lr}
        and     r1, r1, #0xFF
        bl      v_wr8
        ldm     sp, {r0, r1}
        add     r0, r0, #1
        mov     r1, r1, lsr #8
        bl      v_wr8
        pop     {r0, r1, r2, pc}

@ ModRM memory operand: r9 = ModRM (below 0xC0) -> r0 = linear address,
@ r1 = offset (both also stored, as EA and EO: C handlers reuse them). Reads the displacement at PCP.
v_ea:
        and     r2, r9, #0xC0
        mov     r3, #0
        cmp     r2, #0x40
        ldrsbeq r3, [PCP], #1           @ mod 1: 8-bit displacement, signed
        ldrbhi  r3, [PCP], #1           @ mod 2: 16-bit displacement
        ldrbhi  r12, [PCP], #1
        orrhi   r3, r3, r12, lsl #8
        and     r1, r9, #7
        add     pc, pc, r1, lsl #4      @ 4 instructions per case
        nop
        ldrh    r0, [T, #R_BW]          @ 0: BW+IX
        ldrh    r1, [T, #R_IX]
        add     r3, r3, r0
        b       ea_ds
        ldrh    r0, [T, #R_BW]          @ 1: BW+IY
        ldrh    r1, [T, #R_IY]
        add     r3, r3, r0
        b       ea_ds
        ldrh    r0, [T, #R_BP]          @ 2: BP+IX
        ldrh    r1, [T, #R_IX]
        add     r3, r3, r0
        b       ea_ss
        ldrh    r0, [T, #R_BP]          @ 3: BP+IY
        ldrh    r1, [T, #R_IY]
        add     r3, r3, r0
        b       ea_ss
        ldrh    r1, [T, #R_IX]          @ 4: IX
        b       ea_ds
        nop
        nop
        ldrh    r1, [T, #R_IY]          @ 5: IY
        b       ea_ds
        nop
        nop
        cmp     r2, #0                  @ 6: BP, or with mod 0 a direct address
        beq     ea_direct
        ldrh    r1, [T, #R_BP]
        b       ea_ss
        ldrh    r1, [T, #R_BW]          @ 7: BW
ea_ds:  add     r1, r3, r1
        uxth    r1, r1
        strh    r1, [T, #O_EO]
        ldr     r0, [T, #O_EBDS]
        add     r0, r0, r1
        str     r0, [T, #O_EA]
        bx      lr
ea_ss:  add     r1, r3, r1
        uxth    r1, r1
        strh    r1, [T, #O_EO]
        ldr     r0, [T, #O_EBSS]
        add     r0, r0, r1
        str     r0, [T, #O_EA]
        bx      lr
ea_direct:
        ldrb    r1, [PCP], #1
        ldrb    r12, [PCP], #1
        orr     r1, r1, r12, lsl #8
        b       ea_ds

@ ---------------------------------------------------------------------------
@ arithmetic, with Mednafen's flag values. r0 = operation (ModRM/opcode bits
@ 3-5: ADD OR ADC SBB AND SUB XOR CMP), r1 = dst, r2 = src -> r3 = result.
@ Uses r0, r12.

v_alu8:
        add     pc, pc, r0, lsl #2
        nop
        b       a8_add
        b       a8_or
        b       a8_adc
        b       a8_sbb
        b       a8_and
        b       a8_sub
        b       a8_xor
        b       a8_sub
a8_adc: ldr     r0, [T, #F_C]
        cmp     r0, #0
        addne   r2, r2, #1
a8_add: add     r3, r1, r2
        and     r0, r3, #0x100
        str     r0, [T, #F_C]
        eor     r0, r3, r2
        eor     r12, r3, r1
        and     r0, r0, r12
        and     r0, r0, #0x80
        str     r0, [T, #F_O]
        eor     r0, r3, r2
        eor     r0, r0, r1
        and     r0, r0, #0x10
        str     r0, [T, #F_A]
        F_SZPB  r3
        and     r3, r3, #0xFF
        bx      lr
a8_sbb: ldr     r0, [T, #F_C]
        cmp     r0, #0
        addne   r2, r2, #1
a8_sub: sub     r3, r1, r2
        and     r0, r3, #0x100
        str     r0, [T, #F_C]
        eor     r0, r1, r2
        eor     r12, r1, r3
        and     r0, r0, r12
        and     r0, r0, #0x80
        str     r0, [T, #F_O]
        eor     r0, r3, r2
        eor     r0, r0, r1
        and     r0, r0, #0x10
        str     r0, [T, #F_A]
        F_SZPB  r3
        and     r3, r3, #0xFF
        bx      lr
a8_or:  orr     r3, r1, r2
        b       a8_log
a8_and: and     r3, r1, r2
        b       a8_log
a8_xor: eor     r3, r1, r2
a8_log: mov     r0, #0
        str     r0, [T, #F_C]
        str     r0, [T, #F_O]
        str     r0, [T, #F_A]
        F_SZPB  r3
        bx      lr

v_alu16:
        add     pc, pc, r0, lsl #2
        nop
        b       a16_add
        b       a16_or
        b       a16_adc
        b       a16_sbb
        b       a16_and
        b       a16_sub
        b       a16_xor
        b       a16_sub
a16_adc:
        ldr     r0, [T, #F_C]
        cmp     r0, #0
        addne   r2, r2, #1
a16_add:
        add     r3, r1, r2
        and     r0, r3, #0x10000
        str     r0, [T, #F_C]
        eor     r0, r3, r2
        eor     r12, r3, r1
        and     r0, r0, r12
        and     r0, r0, #0x8000
        str     r0, [T, #F_O]
        eor     r0, r3, r2
        eor     r0, r0, r1
        and     r0, r0, #0x10
        str     r0, [T, #F_A]
        F_SZPW  r3
        uxth    r3, r3
        bx      lr
a16_sbb:
        ldr     r0, [T, #F_C]
        cmp     r0, #0
        addne   r2, r2, #1
a16_sub:
        sub     r3, r1, r2
        and     r0, r3, #0x10000
        str     r0, [T, #F_C]
        eor     r0, r1, r2
        eor     r12, r1, r3
        and     r0, r0, r12
        and     r0, r0, #0x8000
        str     r0, [T, #F_O]
        eor     r0, r3, r2
        eor     r0, r0, r1
        and     r0, r0, #0x10
        str     r0, [T, #F_A]
        F_SZPW  r3
        uxth    r3, r3
        bx      lr
a16_or: orr     r3, r1, r2
        b       a16_log
a16_and:
        and     r3, r1, r2
        b       a16_log
a16_xor:
        eor     r3, r1, r2
a16_log:
        mov     r0, #0
        str     r0, [T, #F_C]
        str     r0, [T, #F_O]
        str     r0, [T, #F_A]
        F_SZPW  r3
        bx      lr

@ ---------------------------------------------------------------------------
@ opcode handlers

@ ALU, 6 operand forms (opcode bits 0-2); the operation is opcode bits 3-5.
@ CMP (operation 7) keeps no result. Cycles as in Mednafen: register forms 1;
@ memory forms 3, CMP 2; "reg, mem" forms 2; immediate forms 1.

alu_f0:                                 @ op rm8, r8
        mov     r11, r0, lsr #3
        and     r11, r11, #7
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        mov     r10, r0
        bl      v_rd8
        mov     r1, r0
        RB_REG  r2, r9
        ldrb    r2, [T, r2]
        mov     r0, r11
        bl      v_alu8
        cmp     r11, #7
        beq     2f
        mov     r0, r10
        mov     r1, r3
        bl      v_wr8
        NEXT    3
2:      NEXT    2
1:      RB_RM   r10, r9
        ldrb    r1, [T, r10]
        RB_REG  r2, r9
        ldrb    r2, [T, r2]
        mov     r0, r11
        bl      v_alu8
        cmp     r11, #7
        strbne  r3, [T, r10]
        NEXT    1

alu_f1:                                 @ op rm16, r16
        mov     r11, r0, lsr #3
        and     r11, r11, #7
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        mov     r10, r0
        bl      v_rd16
        mov     r1, r0
        RW_REG  r2, r9
        ldrh    r2, [T, r2]
        mov     r0, r11
        bl      v_alu16
        cmp     r11, #7
        beq     2f
        mov     r0, r10
        mov     r1, r3
        bl      v_wr16
        NEXT    3
2:      NEXT    2
1:      RW_RM   r10, r9
        ldrh    r1, [T, r10]
        RW_REG  r2, r9
        ldrh    r2, [T, r2]
        mov     r0, r11
        bl      v_alu16
        cmp     r11, #7
        strhne  r3, [T, r10]
        NEXT    1

alu_f2:                                 @ op r8, rm8
        mov     r11, r0, lsr #3
        and     r11, r11, #7
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        bl      v_rd8
        mov     r2, r0
        RB_REG  r10, r9
        ldrb    r1, [T, r10]
        mov     r0, r11
        bl      v_alu8
        cmp     r11, #7
        strbne  r3, [T, r10]
        NEXT    2
1:      RB_RM   r2, r9
        ldrb    r2, [T, r2]
        RB_REG  r10, r9
        ldrb    r1, [T, r10]
        mov     r0, r11
        bl      v_alu8
        cmp     r11, #7
        strbne  r3, [T, r10]
        NEXT    1

alu_f3:                                 @ op r16, rm16
        mov     r11, r0, lsr #3
        and     r11, r11, #7
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        bl      v_rd16
        mov     r2, r0
        RW_REG  r10, r9
        ldrh    r1, [T, r10]
        mov     r0, r11
        bl      v_alu16
        cmp     r11, #7
        strhne  r3, [T, r10]
        NEXT    2
1:      RW_RM   r2, r9
        ldrh    r2, [T, r2]
        RW_REG  r10, r9
        ldrh    r1, [T, r10]
        mov     r0, r11
        bl      v_alu16
        cmp     r11, #7
        strhne  r3, [T, r10]
        NEXT    1

alu_f4:                                 @ op AL, imm8
        mov     r11, r0, lsr #3
        and     r0, r11, #7
        ldrb    r2, [PCP], #1
        ldrb    r1, [T, #B_AL]
        bl      v_alu8
        cmp     r11, #7
        strbne  r3, [T, #B_AL]
        NEXT    1

alu_f5:                                 @ op AW, imm16
        mov     r11, r0, lsr #3
        and     r0, r11, #7
        ldrb    r2, [PCP], #1
        ldrb    r3, [PCP], #1
        orr     r2, r2, r3, lsl #8
        ldrh    r1, [T, #R_AW]
        bl      v_alu16
        cmp     r11, #7
        strhne  r3, [T, #R_AW]
        NEXT    1

        .irp    n, 00,08,10,18,20,28,30,38
        .set    op_\n, alu_f0
        .endr
        .irp    n, 01,09,11,19,21,29,31,39
        .set    op_\n, alu_f1
        .endr
        .irp    n, 02,0a,12,1a,22,2a,32,3a
        .set    op_\n, alu_f2
        .endr
        .irp    n, 03,0b,13,1b,23,2b,33,3b
        .set    op_\n, alu_f3
        .endr
        .irp    n, 04,0c,14,1c,24,2c,34,3c
        .set    op_\n, alu_f4
        .endr
        .irp    n, 05,0d,15,1d,25,2d,35,3d
        .set    op_\n, alu_f5
        .endr

@ group 80/82 (op rm8, imm8), 81 (op rm16, imm16), 83 (op rm16, imm8
@ sign-extended). Mednafen counts the cycles (3 memory, 1 register) before
@ writing the result.
op_80:
        ldrb    r9, [PCP], #1
        and     r11, r9, #0x38
        mov     r11, r11, lsr #3
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        mov     r10, r0
        bl      v_rd8
        mov     r1, r0
        ldrb    r2, [PCP], #1
        sub     CYC, CYC, #3
        mov     r0, r11
        bl      v_alu8
        cmp     r11, #7
        beq     2f
        mov     r0, r10
        mov     r1, r3
        bl      v_wr8
2:      NEXT0
1:      RB_RM   r10, r9
        ldrb    r1, [T, r10]
        ldrb    r2, [PCP], #1
        sub     CYC, CYC, #1
        mov     r0, r11
        bl      v_alu8
        cmp     r11, #7
        strbne  r3, [T, r10]
        NEXT0
        .set    op_82, op_80

op_81:
op_83:
        ldrb    r9, [PCP], #1
        and     r11, r9, #0x38
        mov     r11, r11, lsr #3
        tst     r0, #2
        orrne   r11, r11, #0x100        @ 83: 8-bit immediate
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        mov     r10, r0
        bl      v_rd16
        mov     r1, r0
        bl      g81_imm
        sub     CYC, CYC, #3
        and     r0, r11, #7
        bl      v_alu16
        and     r0, r11, #7
        cmp     r0, #7
        beq     2f
        mov     r0, r10
        mov     r1, r3
        bl      v_wr16
2:      NEXT0
1:      RW_RM   r10, r9
        ldrh    r1, [T, r10]
        bl      g81_imm
        sub     CYC, CYC, #1
        and     r0, r11, #7
        bl      v_alu16
        and     r0, r11, #7
        cmp     r0, #7
        strhne  r3, [T, r10]
        NEXT0
g81_imm:                                @ -> r2 (keeps r1)
        tst     r11, #0x100
        ldrsbne r2, [PCP], #1
        uxthne  r2, r2
        bxne    lr
        ldrb    r2, [PCP], #1
        ldrb    r3, [PCP], #1
        orr     r2, r2, r3, lsl #8
        bx      lr

@ TEST rm, r (flags of AND only)
op_84:
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        bl      v_rd8
        mov     r1, r0
        RB_REG  r2, r9
        ldrb    r2, [T, r2]
        mov     r0, #4
        bl      v_alu8
        NEXT    2
1:      RB_RM   r1, r9
        ldrb    r1, [T, r1]
        RB_REG  r2, r9
        ldrb    r2, [T, r2]
        mov     r0, #4
        bl      v_alu8
        NEXT    1

op_85:
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        bl      v_rd16
        mov     r1, r0
        RW_REG  r2, r9
        ldrh    r2, [T, r2]
        mov     r0, #4
        bl      v_alu16
        NEXT    2
1:      RW_RM   r1, r9
        ldrh    r1, [T, r1]
        RW_REG  r2, r9
        ldrh    r2, [T, r2]
        mov     r0, #4
        bl      v_alu16
        NEXT    1

op_a8:                                  @ TEST AL, imm8
        ldrb    r2, [PCP], #1
        ldrb    r1, [T, #B_AL]
        mov     r0, #4
        bl      v_alu8
        NEXT    1

op_a9:                                  @ TEST AW, imm16
        ldrb    r2, [PCP], #1
        ldrb    r3, [PCP], #1
        orr     r2, r2, r3, lsl #8
        ldrh    r1, [T, #R_AW]
        mov     r0, #4
        bl      v_alu16
        NEXT    1

@ INC / DEC word register (carry unchanged)
op_inc:
        and     r1, r0, #7
        mov     r1, r1, lsl #1
        ldrh    r2, [T, r1]
        add     r3, r2, #1
        cmp     r3, #0x8000             @ was 0x7FFF
        moveq   r0, #1
        movne   r0, #0
        str     r0, [T, #F_O]
        eor     r0, r3, r2
        eor     r0, r0, #1
        and     r0, r0, #0x10
        str     r0, [T, #F_A]
        F_SZPW  r3
        strh    r3, [T, r1]
        NEXT    1
op_dec:
        and     r1, r0, #7
        mov     r1, r1, lsl #1
        ldrh    r2, [T, r1]
        sub     r3, r2, #1
        cmp     r2, #0x8000
        moveq   r0, #1
        movne   r0, #0
        str     r0, [T, #F_O]
        eor     r0, r3, r2
        eor     r0, r0, #1
        and     r0, r0, #0x10
        str     r0, [T, #F_A]
        F_SZPW  r3
        strh    r3, [T, r1]
        NEXT    1
        .irp    n, 40,41,42,43,44,45,46,47
        .set    op_\n, op_inc
        .endr
        .irp    n, 48,49,4a,4b,4c,4d,4e,4f
        .set    op_\n, op_dec
        .endr

@ PUSH / POP word register. PUSH stores the register's value after SP has
@ moved (so PUSH SP stores SP-2, as Mednafen does); POP SP ends with value+2.
op_push:
        and     r11, r0, #7
        mov     r11, r11, lsl #1
        ldrh    r2, [T, #R_SP]
        ldrh    r3, [T, #S_SS]
        sub     r2, r2, #2
        strh    r2, [T, #R_SP]
        uxth    r2, r2
        ldrh    r1, [T, r11]
        add     r0, r2, r3, lsl #4
        bl      v_wr16
        NEXT    1
op_pop:
        and     r11, r0, #7
        mov     r11, r11, lsl #1
        ldrh    r2, [T, #R_SP]
        ldrh    r3, [T, #S_SS]
        add     r0, r2, r3, lsl #4
        bl      v_rd16
        strh    r0, [T, r11]
        ldrh    r2, [T, #R_SP]
        add     r2, r2, #2
        strh    r2, [T, #R_SP]
        NEXT    1
        .irp    n, 50,51,52,53,54,55,56,57
        .set    op_\n, op_push
        .endr
        .irp    n, 58,59,5a,5b,5c,5d,5e,5f
        .set    op_\n, op_pop
        .endr

@ conditional jumps: taken 3 cycles, not taken 1. JP/JNP (parity) stay in C.
@ JL/JNL/JLE/JNLE use Mednafen's own conditions (JL also needs ZF clear).
v_jtaken:
        JREL    3

op_70:  ldr     r1, [T, #F_O]           @ JO
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        bne     v_jtaken
        NEXT    1
op_71:  ldr     r1, [T, #F_O]           @ JNO
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        beq     v_jtaken
        NEXT    1
op_72:  ldr     r1, [T, #F_C]           @ JC
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        bne     v_jtaken
        NEXT    1
op_73:  ldr     r1, [T, #F_C]           @ JNC
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        beq     v_jtaken
        NEXT    1
op_74:  ldr     r1, [T, #F_Z]           @ JZ
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        beq     v_jtaken
        NEXT    1
op_75:  ldr     r1, [T, #F_Z]           @ JNZ
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        bne     v_jtaken
        NEXT    1
op_76:  ldr     r1, [T, #F_C]           @ JBE: CF or ZF
        ldr     r2, [T, #F_Z]
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        bne     v_jtaken
        cmp     r2, #0
        beq     v_jtaken
        NEXT    1
op_77:  ldr     r1, [T, #F_C]           @ JA: CF clear and ZF clear
        ldr     r2, [T, #F_Z]
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        bne     1f
        cmp     r2, #0
        bne     v_jtaken
1:      NEXT    1
op_78:  ldr     r1, [T, #F_S]           @ JS
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        blt     v_jtaken
        NEXT    1
op_79:  ldr     r1, [T, #F_S]           @ JNS
        ldrsb   r0, [PCP], #1
        cmp     r1, #0
        bge     v_jtaken
        NEXT    1

@ r1 bit 31 = SF xor OF, r3 = ZeroVal (0 = ZF set)
        .macro  SFOF
        ldr     r1, [T, #F_S]
        ldr     r2, [T, #F_O]
        ldr     r3, [T, #F_Z]
        cmp     r2, #0
        movne   r2, #0x80000000
        eor     r1, r1, r2
        ldrsb   r0, [PCP], #1
        .endm
op_7c:  SFOF                            @ JL: SF != OF and ZF clear
        cmp     r3, #0
        beq     1f
        tst     r1, #0x80000000
        bne     v_jtaken
1:      NEXT    1
op_7d:  SFOF                            @ JNL: ZF set or SF == OF
        cmp     r3, #0
        beq     v_jtaken
        tst     r1, #0x80000000
        beq     v_jtaken
        NEXT    1
op_7e:  SFOF                            @ JLE: ZF set or SF != OF
        cmp     r3, #0
        beq     v_jtaken
        tst     r1, #0x80000000
        bne     v_jtaken
        NEXT    1
op_7f:  SFOF                            @ JNLE: SF == OF and ZF clear
        cmp     r3, #0
        beq     1f
        tst     r1, #0x80000000
        beq     v_jtaken
1:      NEXT    1

@ MOV
op_88:                                  @ MOV rm8, r8
        ldrb    r9, [PCP], #1
        RB_REG  r1, r9
        ldrb    r11, [T, r1]
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        mov     r1, r11
        bl      v_wr8
        NEXT    1
1:      RB_RM   r1, r9
        strb    r11, [T, r1]
        NEXT    1

op_89:                                  @ MOV rm16, r16
        ldrb    r9, [PCP], #1
        RW_REG  r1, r9
        ldrh    r11, [T, r1]
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        mov     r1, r11
        bl      v_wr16
        NEXT    1
1:      RW_RM   r1, r9
        strh    r11, [T, r1]
        NEXT    1

op_8a:                                  @ MOV r8, rm8
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        bl      v_rd8
        RB_REG  r1, r9
        strb    r0, [T, r1]
        NEXT    1
1:      RB_RM   r1, r9
        ldrb    r0, [T, r1]
        RB_REG  r1, r9
        strb    r0, [T, r1]
        NEXT    1

op_8b:                                  @ MOV r16, rm16
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        bl      v_rd16
        RW_REG  r1, r9
        strh    r0, [T, r1]
        NEXT    1
1:      RW_RM   r1, r9
        ldrh    r0, [T, r1]
        RW_REG  r1, r9
        strh    r0, [T, r1]
        NEXT    1

op_8d:                                  @ LEA r16, m (a register operand reuses the last offset)
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        ldrhhs  r1, [T, #O_EO]
        blo     1f
2:      RW_REG  r2, r9
        strh    r1, [T, r2]
        NEXT    1
1:      bl      v_ea
        b       2b

op_c6:                                  @ MOV rm8, imm8
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        ldrb    r1, [PCP], #1
        bl      v_wr8
        NEXT    1
1:      ldrb    r0, [PCP], #1
        RB_RM   r1, r9
        strb    r0, [T, r1]
        NEXT    1

op_c7:                                  @ MOV rm16, imm16
        ldrb    r9, [PCP], #1
        cmp     r9, #0xC0
        bhs     1f
        bl      v_ea
        ldrb    r1, [PCP], #1
        ldrb    r2, [PCP], #1
        orr     r1, r1, r2, lsl #8
        bl      v_wr16
        NEXT    1
1:      ldrb    r0, [PCP], #1
        ldrb    r2, [PCP], #1
        orr     r0, r0, r2, lsl #8
        RW_RM   r1, r9
        strh    r0, [T, r1]
        NEXT    1

op_movb:                                @ B0-B7: MOV r8, imm8
        RB_RM   r1, r0
        ldrb    r2, [PCP], #1
        strb    r2, [T, r1]
        NEXT    1
op_movw:                                @ B8-BF: MOV r16, imm16
        and     r1, r0, #7
        mov     r1, r1, lsl #1
        ldrb    r2, [PCP], #1
        ldrb    r3, [PCP], #1
        orr     r2, r2, r3, lsl #8
        strh    r2, [T, r1]
        NEXT    1
        .irp    n, b0,b1,b2,b3,b4,b5,b6,b7
        .set    op_\n, op_movb
        .endr
        .irp    n, b8,b9,ba,bb,bc,bd,be,bf
        .set    op_\n, op_movw
        .endr

@ MOV with a direct address (DS0, or the prefix). The second byte of a word
@ wraps inside the segment here (Mednafen does that for these four only).
op_a0:
        ldrb    r1, [PCP], #1
        ldrb    r2, [PCP], #1
        orr     r1, r1, r2, lsl #8
        ldr     r0, [T, #O_EBDS]
        add     r0, r0, r1
        bl      v_rd8
        strb    r0, [T, #B_AL]
        NEXT    1
op_a1:
        ldrb    r1, [PCP], #1
        ldrb    r2, [PCP], #1
        orr     r11, r1, r2, lsl #8
        ldr     r0, [T, #O_EBDS]
        add     r0, r0, r11
        bl      v_rd8
        strb    r0, [T, #B_AL]
        add     r11, r11, #1
        uxth    r11, r11
        ldr     r0, [T, #O_EBDS]
        add     r0, r0, r11
        bl      v_rd8
        strb    r0, [T, #B_AH]
        NEXT    1
op_a2:
        ldrb    r1, [PCP], #1
        ldrb    r2, [PCP], #1
        orr     r1, r1, r2, lsl #8
        ldr     r0, [T, #O_EBDS]
        add     r0, r0, r1
        ldrb    r1, [T, #B_AL]
        bl      v_wr8
        NEXT    1
op_a3:
        ldrb    r1, [PCP], #1
        ldrb    r2, [PCP], #1
        orr     r11, r1, r2, lsl #8
        ldr     r0, [T, #O_EBDS]
        add     r0, r0, r11
        ldrb    r1, [T, #B_AL]
        bl      v_wr8
        add     r11, r11, #1
        uxth    r11, r11
        ldr     r0, [T, #O_EBDS]
        add     r0, r0, r11
        ldrb    r1, [T, #B_AH]
        bl      v_wr8
        NEXT    1

op_90:                                  @ NOP
        NEXT    3
op_xchg:                                @ 91-97: XCHG AW, r16
        and     r1, r0, #7
        mov     r1, r1, lsl #1
        ldrh    r2, [T, r1]
        ldrh    r3, [T, #R_AW]
        strh    r3, [T, r1]
        strh    r2, [T, #R_AW]
        NEXT    3
        .irp    n, 91,92,93,94,95,96,97
        .set    op_\n, op_xchg
        .endr
op_98:                                  @ CBW
        ldrsb   r1, [T, #B_AL]
        mov     r1, r1, asr #8
        strb    r1, [T, #B_AH]
        NEXT    1
op_99:                                  @ CWD
        ldrsb   r1, [T, #B_AH]
        mov     r1, r1, asr #8
        strh    r1, [T, #R_DW]
        NEXT    1

@ jumps, calls, returns
op_eb:                                  @ JMP short
        ldrsb   r0, [PCP], #1
        JREL    4
op_e9:                                  @ JMP near
        ldrb    r1, [PCP], #1
        ldrb    r2, [PCP], #1
        orr     r0, r1, r2, lsl #8
        sxth    r0, r0
        JREL    4
op_e8:                                  @ CALL near: push the return offset, jump
        ldrb    r1, [PCP], #1
        ldrb    r2, [PCP], #1
        orr     r11, r1, r2, lsl #8
        ldr     r2, [T, #O_PCBASE]
        sub     r1, PCP, r2
        PUSHW
        sxth    r0, r11
        JREL    5
op_c3:                                  @ RET near
        POPW
        JABS    6
op_e2:                                  @ LOOP: CW--, jump if not 0
        ldrsb   r0, [PCP], #1
        ldrh    r1, [T, #R_CW]
        sub     r1, r1, #1
        strh    r1, [T, #R_CW]
        movs    r1, r1, lsl #16
        beq     1f
        JREL    5
1:      NEXT    2

@ segment prefixes: DS0 and SS operands use this segment for one instruction.
@ The bases are switched, the next opcode goes through v_pftab (C, with
@ Mednafen's prefix variables set, for opcodes without a handler here), and
@ OPT points at v_rstab, so the dispatch after that instruction first puts
@ the bases back (v_restore).
op_26:  ldrh    r1, [T, #S_DS1]
        b       v_pfx
op_2e:  ldrh    r1, [T, #S_PS]
        b       v_pfx
op_36:  ldrh    r1, [T, #S_SS]
        b       v_pfx
op_3e:  ldrh    r1, [T, #S_DS0]
v_pfx:
        mov     r1, r1, lsl #4
        str     r1, [T, #O_PFX]
        str     r1, [T, #O_EBDS]
        str     r1, [T, #O_EBSS]
        sub     CYC, CYC, #1            @ CLK(1); no stop here (C doesn't either)
        ldr     OPT, =v_rstab
        ldr     r2, =v_pftab
        ldrb    r0, [PCP], #1
        cmp     PCP, LIM
        ldrls   pc, [r2, r0, lsl #2]
        sub     PCP, PCP, #1            @ near the window's end: C runs it
        bl      v_sync
        bl      vckit_v30_step_pfx
        b       v_after
v_fbp:                                  @ prefixed opcode without a handler here
        bl      v_sync
        bl      vckit_v30_fallback_pfx
        b       v_after
v_restore:
        bl      v_segs
        ldr     OPT, =v_optab
        ldr     pc, [OPT, r0, lsl #2]

        .ltorg

@ ---------------------------------------------------------------------------
@ tables: an opcode with a label op_XX above gets it, the others go to C.
@ In .data and global so the PC test (pctest/host.c, VCKIT_ASM_OFF) can send
@ chosen opcodes back to C to find which handler differs.
        .section .note.GNU-stack,"",%progbits
        .data
        .align  2
        .global vckit_v30_optab, vckit_v30_pftab, vckit_v30_fb, vckit_v30_fbp
        .set    vckit_v30_fb, v_fb
        .set    vckit_v30_fbp, v_fbp
vckit_v30_optab:

        .macro  ENT n, def
        .ifdef  op_\n
        .word   op_\n
        .else
        .word   \def
        .endif
        .endm

v_optab:
        .irp    h, 0,1,2,3,4,5,6,7,8,9,a,b,c,d,e,f
        .irp    l, 0,1,2,3,4,5,6,7,8,9,a,b,c,d,e,f
        ENT     \h\l, v_fb
        .endr
        .endr
v_pftab:
vckit_v30_pftab:
        .irp    h, 0,1,2,3,4,5,6,7,8,9,a,b,c,d,e,f
        .irp    l, 0,1,2,3,4,5,6,7,8,9,a,b,c,d,e,f
        ENT     \h\l, v_fbp
        .endr
        .endr
v_rstab:
        .rept   256
        .word   v_restore
        .endr

        .align  2
v_dummy:
        .word   0, 0
#endif
