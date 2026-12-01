@ except_frame: the exception frame and exception return (ARMv6-M PushStack(), ExceptionTaken(),
@ ExceptionReturn(), PopStack()), using one-shot watchdog exceptions. Build and run it with
@ `make -C tests check` (see tests/Makefile).
@
@ It prints "except_frame: PASS" and ends with `svc 1`. On a failed check it prints
@ "except_frame: FAIL <check number>" and executes `svc 2`, which stops the simulator with an
@ "Unsupported instruction" error and exit status 1.
@
@ Each phase sets the flags, arms the watchdog and runs a block of NOPs, during which the exception
@ is taken. The handler disarms the watchdog and records what it sees. The checks, by number:
@   1-9    Thread mode, main stack, SP 8-byte aligned: EXC_RETURN 0xFFFFFFF9, the frame at SP - 32,
@          the stacked xPSR (flags, EPSR.T, no SPREALIGN, IPSR 0), the stacked return address
@          (a NOP in the block, bit 0 clear), IPSR 16 in the handler; afterwards the flags, SP and
@          IPSR 0 are back
@   11-18  The same with SP 4 modulo 8: the frame is 8-byte aligned at SP - 36, the stacked xPSR has
@          SPREALIGN (bit 9) set, and the return adds the 4 bytes back to SP
@   21-29  The same on the process stack (EXC_RETURN 0xFFFFFFFD); the handler runs on the main stack
@   31-45  A nested exception: the handler arms the watchdog again and is interrupted. The inner
@          frame (EXC_RETURN 0xFFFFFFF1) holds the outer handler's IPSR (16) and is realigned; the
@          return to Handler mode restores IPSR 16 and the outer handler's SP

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
    .equ SEED,      32              @ shorter than the NOP blocks (one cycle per NOP)

    @ Globals (offsets from VARS; RAM starts zeroed)
    .equ V_HITS,    0x00            @ exceptions taken
    .equ V_DEPTH,   0x04            @ exceptions active
    .equ V_NEST,    0x08            @ non-zero: the outermost handler nests an exception (and clears this)
    @ What the handler sees, one slot per nesting level at VARS + 0x40 * depth (r6: level 1, r5: level 2)
    .equ S_FRAME,       0x00        @ frame address
    .equ S_EXCRET,      0x04        @ LR (EXC_RETURN)
    .equ S_XPSR,        0x08        @ stacked xPSR
    .equ S_PC,          0x0C        @ stacked return address
    .equ S_IPSR,        0x10        @ MRS IPSR
    .equ S_SP,          0x14        @ SP at entry
    .equ S_IPSR_AFTER,  0x18        @ MRS IPSR after the nested exception returned
    .equ S_SP_AFTER,    0x1C        @ SP after the nested exception returned

    @ Fail with check number \n unless condition \cond holds
    .macro expect cond, n
    b\cond 1f
    movs r0, #\n
    b fail
1:
    .endm

    @ Fail with check number \n unless the word at [\base, #\off] is \value
    .macro expect_word base, off, value, n
    ldr r0, [\base, #\off]
    ldr r1, =\value
    cmp r0, r1
    expect eq, \n
    .endm

    @ Take one watchdog exception with the flags set to \flags, during NOP block \n (labels
    @ block<n>_start, block<n>_end), then check that the flags came back (check \n)
    .macro take_exception flags, n
    ldr r4, =\flags
    ldr r1, =WDT_SEED
    ldr r0, =SEED
    msr apsr_nzcvq, r4
    str r0, [r1]                    @ arm
block\n\()_start:
    .rept 48
    nop
    .endr
block\n\()_end:
    mrs r0, apsr
    cmp r0, r4
    expect eq, \n
    .endm

    @ Fail with check number \n unless the stacked return address in slot \slot has bit 0 clear
    @ and lies in [\start, \end)
    .macro expect_pc slot, start, end, n
    ldr r0, [\slot, #S_PC]
    lsls r1, r0, #31
    expect eq, \n
    ldr r1, =\start
    cmp r0, r1
    expect hs, \n
    ldr r1, =\end
    cmp r0, r1
    expect lo, \n
    .endm

    @ A literal pool here, with a branch around it
    .macro pool
    b 2f
    .ltorg
2:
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
    ldr r6, =VARS + 0x40            @ level-1 slot
    ldr r5, =VARS + 0x80            @ level-2 slot

    @ --- Thread mode, main stack, SP 8-byte aligned
    take_exception 0x90000000, 1    @ N and V
    expect_word r7, V_HITS, 1, 2
    expect_word r6, S_EXCRET, 0xFFFFFFF9, 3
    expect_word r6, S_FRAME, MSP_TOP - 32, 4
    expect_word r6, S_XPSR, 0x91000000, 5       @ N, V, T
    expect_pc r6, block1_start, block1_end, 6
    expect_word r6, S_IPSR, 16, 7
    mov r0, sp
    ldr r1, =MSP_TOP
    cmp r0, r1
    expect eq, 8
    mrs r0, ipsr
    cmp r0, #0
    expect eq, 9
    pool

    @ --- Thread mode, main stack, SP 4 modulo 8
    sub sp, #4
    take_exception 0x60000000, 11   @ Z and C
    expect_word r7, V_HITS, 2, 12
    expect_word r6, S_EXCRET, 0xFFFFFFF9, 13
    expect_word r6, S_FRAME, MSP_TOP - 40, 14   @ (SP - 32) aligned down to 8 bytes
    expect_word r6, S_XPSR, 0x61000200, 15      @ Z, C, T, SPREALIGN
    expect_pc r6, block11_start, block11_end, 16
    expect_word r6, S_SP, MSP_TOP - 40, 17
    mov r0, sp
    ldr r1, =MSP_TOP - 4
    cmp r0, r1
    expect eq, 18
    add sp, #4
    pool

    @ --- Thread mode, process stack, SP 4 modulo 8
    ldr r0, =PSP_TOP - 4
    msr psp, r0
    movs r0, #2
    msr control, r0
    isb
    take_exception 0x30000000, 21   @ C and V
    expect_word r7, V_HITS, 3, 22
    expect_word r6, S_EXCRET, 0xFFFFFFFD, 23
    expect_word r6, S_FRAME, PSP_TOP - 40, 24
    expect_word r6, S_XPSR, 0x31000200, 25      @ C, V, T, SPREALIGN
    expect_pc r6, block21_start, block21_end, 26
    expect_word r6, S_SP, MSP_TOP, 27           @ the handler starts on the main stack
    mov r0, sp
    ldr r1, =PSP_TOP - 4
    cmp r0, r1
    expect eq, 28
    mrs r0, control
    cmp r0, #2
    expect eq, 28
    mrs r0, msp
    ldr r1, =MSP_TOP
    cmp r0, r1
    expect eq, 29
    movs r0, #0
    msr control, r0                 @ back to the main stack
    isb
    pool

    @ --- A nested exception, from Thread mode on the main stack, SP 8-byte aligned
    movs r0, #1
    str r0, [r7, #V_NEST]
    take_exception 0x80000000, 31   @ N
    expect_word r7, V_HITS, 5, 32
    @ The outer exception
    expect_word r6, S_EXCRET, 0xFFFFFFF9, 33
    expect_word r6, S_FRAME, MSP_TOP - 32, 34
    expect_word r6, S_XPSR, 0x81000000, 35
    expect_pc r6, block31_start, block31_end, 36
    pool
    @ The inner exception: taken in Handler mode, after the outer handler pushed 3 words
    expect_word r5, S_EXCRET, 0xFFFFFFF1, 37
    expect_word r5, S_FRAME, MSP_TOP - 80, 38   @ (MSP_TOP - 44 - 32) aligned down to 8 bytes
    ldr r0, [r5, #S_XPSR]
    lsls r0, r0, #4                 @ drop the flags, which belong to the outer handler
    ldr r1, =0x01000210 << 4        @ T, SPREALIGN, IPSR 16
    cmp r0, r1
    expect eq, 39
    expect_pc r5, hblock_start, hblock_end, 40
    expect_word r5, S_IPSR, 16, 41
    @ The return to Handler mode
    expect_word r6, S_IPSR_AFTER, 16, 42
    expect_word r6, S_SP_AFTER, MSP_TOP - 44, 43
    @ The return to Thread mode
    mrs r0, ipsr
    cmp r0, #0
    expect eq, 44
    mov r0, sp
    ldr r1, =MSP_TOP
    cmp r0, r1
    expect eq, 45

    ldr r0, =msg_pass
    bl puts
    svc 1                           @ end of simulation

    .ltorg

@ Exception 16: disarms the watchdog (one shot) and records what it sees in this nesting level's
@ slot. Uses r0-r3 (in the frame); pushes r4 and r5.
    .type wdt_handler, %function
wdt_handler:
    ldr r1, =WDT_SEED
    movs r0, #0
    str r0, [r1]
    mov r2, sp                      @ SP at entry, before this handler pushes anything
    push {r4, r5, lr}
    ldr r4, =VARS
    ldr r5, [r4, #V_DEPTH]
    adds r5, #1
    str r5, [r4, #V_DEPTH]
    lsls r3, r5, #6
    adds r3, r4                     @ r3: this level's slot
    str r2, [r3, #S_SP]
    mov r0, lr
    str r0, [r3, #S_EXCRET]
    lsls r0, r0, #29                @ EXC_RETURN bit 2 to N: the frame is on the process stack
    bpl 1f
    mrs r2, psp
1:  str r2, [r3, #S_FRAME]
    ldr r0, [r2, #0x18]
    str r0, [r3, #S_PC]
    ldr r0, [r2, #0x1C]
    str r0, [r3, #S_XPSR]
    mrs r0, ipsr
    str r0, [r3, #S_IPSR]

    @ On request, at level 1: arm the watchdog again and let its exception preempt this handler
    cmp r5, #1
    bne 2f
    ldr r0, [r4, #V_NEST]
    cmp r0, #0
    beq 2f
    movs r0, #0
    str r0, [r4, #V_NEST]
    ldr r0, =SEED
    str r0, [r1]                    @ arm
hblock_start:
    .rept 48
    nop
    .endr
hblock_end:
    mrs r0, ipsr
    str r0, [r3, #S_IPSR_AFTER]
    mov r0, sp
    str r0, [r3, #S_SP_AFTER]

2:  ldr r0, [r4, #V_HITS]
    adds r0, #1
    str r0, [r4, #V_HITS]
    subs r5, #1
    str r5, [r4, #V_DEPTH]
    pop {r4, r5, pc}

@ Any other exception
    .type unexpected, %function
unexpected:
    movs r0, #99
    b fail

@ Print "except_frame: FAIL <r0>" and stop the simulator with an error
    .type fail, %function
fail:
    mov r4, r0
    ldr r1, =WDT_SEED               @ disarm the watchdog
    movs r0, #0
    str r0, [r1]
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
    .asciz "except_frame: PASS\n"
msg_fail:
    .asciz "except_frame: FAIL "
