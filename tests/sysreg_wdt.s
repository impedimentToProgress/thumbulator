@ sysreg_wdt: MRS, MSR, CPS and the barriers (DMB, DSB, ISB), with watchdog exceptions taken from
@ Thread mode on both stacks. Build and run it with `make -C tests check` (see tests/Makefile).
@
@ It prints "sysreg_wdt: PASS" and ends with `svc 1`. On a failed check it prints
@ "sysreg_wdt: FAIL <check number>" and executes `svc 2`, which stops the simulator with an
@ "Unsupported instruction" error and exit status 1.
@
@ The checks, by number:
@   1-5    Reset: Thread mode (IPSR 0), CONTROL 0, PRIMASK 0, MSP = SP = initial SP
@   6-10   APSR, IAPSR, EAPSR, XPSR, IPSR, EPSR, IEPSR: MSR writes only the flags, MRS reads the views
@   11-13  CPSID/CPSIE and MSR PRIMASK
@   14     DMB, DSB, ISB (and DMB with a reserved option) fall through to the next instruction
@   15-21  MSR/MRS PSP and MSP, CONTROL.SPSEL switches SP between them
@   22-35  Watchdog exceptions from Thread mode on the process stack: EXC_RETURN 0xFFFFFFFD, the
@          handler runs on the main stack with IPSR 16, the frame is on the process stack, and
@          CONTROL.SPSEL reads as zero and ignores writes in Handler mode
@   36-44  The same on the main stack: EXC_RETURN 0xFFFFFFF9 (Thread mode after reset)
@   45-55  CONTROL.nPRIV (Cortex-M0+ only; skipped when it reads as zero, as on the Cortex-M0):
@          unprivileged code reads MSP/PSP as zero, cannot write them, PRIMASK or CONTROL, but can
@          write the flags; the watchdog handler makes Thread mode privileged again
@ Exceptions interrupt 32-bit instructions too (checks 33 and 44): the watchdog rolls that
@ instruction back and it runs again after the handler. The handler returns with POP {..., PC}
@ and with BX LR, alternately.

    .syntax unified
    .cpu cortex-m0
    .thumb

    .ifndef RAM_START
    .equ RAM_START, 0x40000000      @ `make sim`; `make board` needs 0x20000000
    .endif
    .equ MSP_TOP,   RAM_START + 0x10000
    .equ PSP_TOP,   RAM_START + 0x8000
    .equ VARS,      RAM_START + 0x100
    .equ UART,      0xE0000000      @ a store prints its low byte
    .equ WDT_SEED,  0x8000002C      @ simulator control register: watchdog period in cycles
    .equ SEED,      200

    @ Written by the watchdog handler (offsets from VARS; RAM starts zeroed)
    .equ V_HITS,    0x00            @ exceptions taken
    .equ V_EXCRET,  0x04            @ LR (EXC_RETURN) at handler entry
    .equ V_SP,      0x08            @ SP at handler entry
    .equ V_MSP,     0x0C            @ MRS MSP at handler entry
    .equ V_PSP,     0x10            @ MRS PSP
    .equ V_CONTROL, 0x14            @ MRS CONTROL
    .equ V_IPSR,    0x18            @ MRS IPSR
    .equ V_XPSR,    0x1C            @ MRS XPSR after setting the flags to Z and C
    .equ V_IEPSR,   0x20            @ MRS IEPSR
    .equ V_EAPSR,   0x24            @ MRS EAPSR
    .equ V_T32,     0x28            @ exceptions that interrupted a 32-bit instruction
    .equ V_DROP,    0x2C            @ non-zero: the handler clears CONTROL.nPRIV (and this)
    .equ V_CTRL_W,  0x30            @ MRS CONTROL after the handler writes SPSEL

    @ Fail with check number \n unless condition \cond holds
    .macro expect cond, n
    b\cond 1f
    movs r0, #\n
    b fail
1:
    .endm

    .text
vectors:
    .word MSP_TOP                   @ 0x00: initial MSP
    .word _start                    @ 0x04: reset
    .rept 14
    .word unexpected                @ 0x08-0x3C: exceptions 2-15
    .endr
    .word wdt_handler               @ 0x40: exception 16 (IRQ 0), the watchdog

    .global _start
    .type _start, %function
_start:
    ldr r7, =VARS

    @ --- Reset enters privileged Thread mode on the main stack
    mrs r0, ipsr
    cmp r0, #0
    expect eq, 1
    mrs r0, control
    cmp r0, #0
    expect eq, 2
    mrs r0, primask
    cmp r0, #0
    expect eq, 3
    ldr r1, =MSP_TOP
    mrs r0, msp
    cmp r0, r1
    expect eq, 4
    mov r0, sp
    cmp r0, r1
    expect eq, 5

    @ --- MSR APSR writes only the flags, and the condition codes see them
    ldr r4, =0xA00000FF             @ N and C, and bits that are not flags
    msr apsr_nzcvq, r4
    expect mi, 6
    expect cs, 6
    expect ne, 6
    expect vc, 6
    mrs r0, apsr
    ldr r1, =0xA0000000
    cmp r0, r1
    expect eq, 7
    ldr r4, =0x50000000             @ Z and V
    msr apsr_nzcvq, r4
    expect eq, 8
    expect vs, 8
    expect pl, 8
    expect cc, 8

    @ The xPSR views in Thread mode: exception number 0, EPSR reads as zero
    mrs r0, xpsr
    mrs r1, iapsr
    mrs r2, eapsr
    mrs r3, iepsr
    mrs r5, epsr
    mrs r6, ipsr
    cmp r0, r4
    expect eq, 9
    cmp r1, r4
    expect eq, 9
    cmp r2, r4
    expect eq, 9
    cmp r3, #0
    expect eq, 9
    cmp r5, #0
    expect eq, 9
    cmp r6, #0
    expect eq, 9

    @ Writes to IPSR, EPSR and IEPSR are ignored; XPSR, IAPSR and EAPSR write the flags
    movs r5, #0
    mvns r5, r5                     @ all ones (sets N, which the MSRs below overwrite)
    msr apsr_nzcvq, r4
    msr ipsr, r5
    msr epsr, r5
    msr iepsr, r5
    mrs r0, xpsr
    cmp r0, r4
    expect eq, 10
    ldr r1, =0x8000003F
    msr xpsr_nzcvq, r1
    mrs r0, xpsr
    msr iapsr_nzcvq, r4
    mrs r2, apsr
    msr eapsr_nzcvq, r1
    mrs r3, apsr
    ldr r1, =0x80000000
    cmp r0, r1
    expect eq, 10
    cmp r2, r4
    expect eq, 10
    cmp r3, r1
    expect eq, 10

    @ --- PRIMASK: CPS and MSR change it in privileged code
    cpsid i
    mrs r0, primask
    cmp r0, #1
    expect eq, 11
    cpsie i
    mrs r0, primask
    cmp r0, #0
    expect eq, 12
    movs r0, #3                     @ only bit 0 exists
    msr primask, r0
    mrs r1, primask
    movs r0, #0
    msr primask, r0
    mrs r2, primask
    cmp r1, #1
    expect eq, 13
    cmp r2, #0
    expect eq, 13

    @ --- The barriers are 32-bit instructions that fall through
    movs r0, #0
    dmb
    adds r0, #1
    dsb
    adds r0, #1
    isb
    adds r0, #1
    .inst.w 0xF3BF8F50              @ DMB with a reserved option: executes as DMB SY
    adds r0, #1
    cmp r0, #4
    expect eq, 14
    b pool1_end
    .ltorg                          @ literals for the code above
pool1_end:

    @ --- PSP, MSP and CONTROL.SPSEL
    ldr r1, =PSP_TOP
    ldr r0, =PSP_TOP + 3            @ MSR PSP clears bits [1:0]
    msr psp, r0
    mrs r0, psp
    cmp r0, r1
    expect eq, 15
    movs r0, #2
    msr control, r0                 @ Thread mode: SP is now the PSP
    isb
    mrs r0, control
    cmp r0, #2
    expect eq, 16
    mov r0, sp
    cmp r0, r1
    expect eq, 17
    mrs r0, msp
    ldr r1, =MSP_TOP
    cmp r0, r1
    expect eq, 18
    push {r4}                       @ goes on the process stack
    mrs r0, psp
    mrs r2, msp
    pop {r4}
    ldr r1, =PSP_TOP - 4
    cmp r0, r1
    expect eq, 19
    ldr r1, =MSP_TOP
    cmp r2, r1
    expect eq, 19
    ldr r0, =MSP_TOP - 0x10         @ MSR MSP writes the banked MSP
    msr msp, r0
    mrs r1, msp
    mov r2, sp
    ldr r3, =MSP_TOP
    msr msp, r3
    cmp r1, r0
    expect eq, 20
    ldr r0, =PSP_TOP
    cmp r2, r0
    expect eq, 21

    @ --- Watchdog exceptions from Thread mode on the process stack
    movs r0, #0
    str r0, [r7, #V_HITS]
    str r0, [r7, #V_T32]
    ldr r4, =0x90000000             @ N and V
    bl wdt_arm
loop_psp:
    msr apsr_nzcvq, r4
    dmb
    mrs r0, apsr
    dsb
    isb
    mrs r1, control
    cmp r0, r4                      @ the flags survive the exceptions
    expect eq, 22
    cmp r1, #2
    expect eq, 23
    ldr r0, [r7, #V_HITS]
    cmp r0, #8
    blo loop_psp
    bl wdt_disarm

    @ What the handler saw (the last exception)
    ldr r0, [r7, #V_EXCRET]
    ldr r1, =0xFFFFFFFD             @ Thread mode, process stack
    cmp r0, r1
    expect eq, 24
    ldr r0, [r7, #V_IPSR]
    cmp r0, #16
    expect eq, 25
    ldr r0, [r7, #V_CONTROL]
    cmp r0, #0                      @ main stack, privileged
    expect eq, 26
    ldr r0, [r7, #V_CTRL_W]
    cmp r0, #0
    expect eq, 26
    ldr r1, =MSP_TOP
    ldr r0, [r7, #V_SP]             @ the handler starts at the top of the main stack...
    cmp r0, r1
    expect eq, 27
    ldr r0, [r7, #V_MSP]
    cmp r0, r1
    expect eq, 28
    ldr r0, [r7, #V_PSP]            @ ... and the 8-word frame is on the process stack
    ldr r1, =PSP_TOP - 32
    cmp r0, r1
    expect eq, 29
    ldr r0, [r7, #V_XPSR]
    ldr r1, =0x60000010             @ Z, C and exception 16
    cmp r0, r1
    expect eq, 30
    ldr r0, [r7, #V_IEPSR]
    cmp r0, #16
    expect eq, 31
    ldr r0, [r7, #V_EAPSR]
    ldr r1, =0x60000000
    cmp r0, r1
    expect eq, 32
    ldr r0, [r7, #V_T32]
    cmp r0, #0
    expect ne, 33
    mrs r0, control
    cmp r0, #2
    expect eq, 34
    mov r0, sp
    ldr r1, =PSP_TOP
    cmp r0, r1
    expect eq, 35

    @ --- Back to the main stack
    movs r0, #0
    msr control, r0
    isb
    mov r0, sp
    ldr r1, =MSP_TOP
    cmp r0, r1
    expect eq, 36
    mrs r0, psp
    ldr r1, =PSP_TOP
    cmp r0, r1
    expect eq, 37
    b pool2_end
    .ltorg
pool2_end:

    @ --- Watchdog exceptions from Thread mode on the main stack
    movs r0, #0
    str r0, [r7, #V_HITS]
    str r0, [r7, #V_T32]
    ldr r4, =0x30000000             @ Z and C
    bl wdt_arm
loop_msp:
    msr apsr_nzcvq, r4
    dmb
    mrs r0, apsr
    isb
    cmp r0, r4
    expect eq, 38
    ldr r0, [r7, #V_HITS]
    cmp r0, #8
    blo loop_msp
    bl wdt_disarm

    ldr r0, [r7, #V_EXCRET]
    ldr r1, =0xFFFFFFF9             @ Thread mode, main stack
    cmp r0, r1
    expect eq, 39
    ldr r0, [r7, #V_SP]             @ the frame is on the main stack
    ldr r1, =MSP_TOP - 32
    cmp r0, r1
    expect eq, 40
    ldr r0, [r7, #V_PSP]
    ldr r1, =PSP_TOP
    cmp r0, r1
    expect eq, 41
    ldr r0, [r7, #V_CONTROL]
    cmp r0, #0
    expect eq, 42
    ldr r0, [r7, #V_CTRL_W]
    cmp r0, #0
    expect eq, 42
    ldr r0, [r7, #V_IPSR]
    cmp r0, #16
    expect eq, 43
    ldr r0, [r7, #V_T32]
    cmp r0, #0
    expect ne, 44

    @ --- CONTROL.nPRIV: unprivileged Thread mode
    movs r0, #1
    msr control, r0
    isb
    mrs r0, control
    cmp r0, #0
    beq npriv_done                  @ Cortex-M0 (`make sim CORTEX_M0=1`): no nPRIV
    cmp r0, #1
    expect eq, 45
    mrs r0, msp                     @ the stack pointers read as zero
    cmp r0, #0
    expect eq, 46
    mrs r0, psp
    cmp r0, #0
    expect eq, 47
    movs r0, #1
    msr primask, r0                 @ ignored
    cpsid i                         @ ignored
    ldr r0, =PSP_TOP - 0x100
    msr psp, r0                     @ ignored
    msr msp, r0                     @ ignored
    movs r0, #2
    msr control, r0                 @ ignored: still unprivileged, on the main stack
    mrs r0, control
    cmp r0, #1
    expect eq, 48
    mov r0, sp
    ldr r1, =MSP_TOP
    cmp r0, r1
    expect eq, 49
    ldr r4, =0x20000000             @ the flags are writable: C only
    msr apsr_nzcvq, r4
    expect cs, 50
    expect ne, 50

    @ The watchdog handler is privileged; it clears nPRIV on request
    movs r0, #1
    str r0, [r7, #V_DROP]
    movs r0, #0
    str r0, [r7, #V_HITS]
    bl wdt_arm
wait_npriv:
    ldr r0, [r7, #V_HITS]
    cmp r0, #0
    beq wait_npriv
    bl wdt_disarm
    mrs r0, control
    cmp r0, #0
    expect eq, 51
    mrs r0, primask                 @ the unprivileged writes were ignored
    cmp r0, #0
    expect eq, 52
    mrs r0, psp
    ldr r1, =PSP_TOP
    cmp r0, r1
    expect eq, 53
    mrs r0, msp
    ldr r1, =MSP_TOP
    cmp r0, r1
    expect eq, 54
    ldr r0, [r7, #V_EXCRET]
    ldr r1, =0xFFFFFFF9
    cmp r0, r1
    expect eq, 55
npriv_done:

    ldr r0, =msg_pass
    bl puts
    svc 1                           @ end of simulation

    .ltorg

@ Watchdog period on and off. Nothing here is on the stack.
    .type wdt_arm, %function
wdt_arm:
    ldr r1, =WDT_SEED
    ldr r0, =SEED
    str r0, [r1]
    bx lr

    .type wdt_disarm, %function
wdt_disarm:
    ldr r1, =WDT_SEED
    movs r0, #0
    str r0, [r1]
    bx lr

@ Exception 16. Records what it sees in VARS; uses r0-r3 (in the frame) and r4 (pushed).
    .type wdt_handler, %function
wdt_handler:
    mov r2, sp                      @ SP and MSP before this handler pushes anything
    mrs r3, msp
    push {r4, lr}
    ldr r4, =VARS
    str r2, [r4, #V_SP]
    str r3, [r4, #V_MSP]
    mov r0, lr
    str r0, [r4, #V_EXCRET]
    mrs r0, psp
    str r0, [r4, #V_PSP]
    mrs r0, control
    str r0, [r4, #V_CONTROL]
    movs r1, #2
    orrs r1, r0
    msr control, r1                 @ Handler mode: the SPSEL write is ignored, nPRIV unchanged
    mrs r1, control
    str r1, [r4, #V_CTRL_W]
    mrs r0, ipsr
    str r0, [r4, #V_IPSR]
    ldr r0, =0x60000000             @ Z and C
    msr apsr_nzcvq, r0
    mrs r0, xpsr
    str r0, [r4, #V_XPSR]
    mrs r0, iepsr
    str r0, [r4, #V_IEPSR]
    mrs r0, eapsr
    str r0, [r4, #V_EAPSR]

    @ Was a 32-bit instruction interrupted? The frame holds its address, and the frame is on
    @ the stack that EXC_RETURN bit 2 names (1: process stack).
    mov r1, lr
    lsls r1, r1, #29                @ bit 2 to N
    bpl 1f
    mrs r2, psp
1:  ldr r0, [r2, #24]               @ stacked return address
    movs r1, #1
    bics r0, r1
    ldrh r0, [r0]
    ldr r1, =0xE800                 @ first halfwords from 0xE800 up are 32-bit instructions
    cmp r0, r1
    blo 2f
    ldr r0, [r4, #V_T32]
    adds r0, #1
    str r0, [r4, #V_T32]

    @ On request, make Thread mode privileged again
2:  ldr r0, [r4, #V_DROP]
    cmp r0, #0
    beq 3f
    movs r0, #0
    str r0, [r4, #V_DROP]
    msr control, r0

    @ Return with POP {..., PC} after odd-numbered exceptions, BX LR after even-numbered ones
3:  ldr r0, [r4, #V_HITS]
    adds r0, #1
    str r0, [r4, #V_HITS]
    lsrs r0, r0, #1                 @ bit 0 to C
    bcc 4f
    pop {r4, pc}
4:  pop {r4}
    pop {r1}
    bx r1

@ Any other exception
    .type unexpected, %function
unexpected:
    movs r0, #99
    b fail

@ Print "sysreg_wdt: FAIL <r0>" and stop the simulator with an error
    .type fail, %function
fail:
    mov r4, r0
    bl wdt_disarm
    ldr r0, =msg_fail
    bl puts
    ldr r2, =UART
    movs r1, #'0'
1:  cmp r4, #10                     @ two decimal digits
    blo 2f
    subs r4, #10
    adds r1, #1
    b 1b
2:  str r1, [r2]
    adds r4, #'0'
    str r4, [r2]
    movs r1, #'\n'
    str r1, [r2]
    svc 2                           @ any SVC but 1 is an error: exit status 1

@ Print the NUL-terminated string at r0
    .type puts, %function
puts:
    ldr r2, =UART
1:  ldrb r1, [r0]
    cmp r1, #0
    beq 2f
    str r1, [r2]
    adds r0, #1
    b 1b
2:  bx lr

    .ltorg

msg_pass:
    .asciz "sysreg_wdt: PASS\n"
msg_fail:
    .asciz "sysreg_wdt: FAIL "
