@ reset: resets that the program asks for, by writing the do_reset control register (0x80000024).
@ Build and run it with `make -C tests check` (see tests/Makefile).
@
@ RAM keeps its contents across a reset, so a counter there tells the boots apart:
@   boot 1  switches to the process stack, sets PRIMASK and the flags, and resets with a store
@   boot 2  arms the watchdog; its handler resets, from Handler mode
@   boot 3  prints "reset: PASS" and ends with `svc 1`
@ On a failed check it prints "reset: FAIL <check number>" and executes `svc 2`, which stops the
@ simulator with an "Unsupported instruction" error and exit status 1.
@
@ The checks, by number, made on every boot:
@   1      the reset handler's first instruction ran
@   2-5    SP is the initial MSP, IPSR is 0 (Thread mode), CONTROL is 0 (privileged, main stack),
@          PRIMASK is 0
@   6-8    there are three boots, and the stores to do_reset reset at once

    .syntax unified
    .cpu cortex-m0
    .thumb

    .ifndef RAM_START
    .equ RAM_START, 0x40000000      @ `make sim`; `make board` needs 0x20000000
    .endif
    .equ MSP_TOP,   RAM_START + 0x10000
    .equ PSP_TOP,   RAM_START + 0x8000
    .equ VARS,      RAM_START + 0x100
    .equ V_BOOTS,   0x00            @ boots so far (RAM starts zeroed)
    .equ UART,      0xE0000000      @ a store prints its low byte
    .equ DO_RESET,  0x80000024      @ simulator control register: non-zero resets the CPU
    .equ WDT_SEED,  0x8000002C      @ simulator control register: watchdog period in cycles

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
    movs r6, #0x5A                  @ the first instruction (a reset clears r6)
    ldr r7, =VARS
    ldr r0, [r7, #V_BOOTS]
    adds r0, #1
    str r0, [r7, #V_BOOTS]

    @ --- Every boot: the first instruction ran, and the CPU is in its reset state
    cmp r6, #0x5A
    expect eq, 1
    mov r0, sp
    ldr r1, =MSP_TOP
    cmp r0, r1
    expect eq, 2
    mrs r0, ipsr
    cmp r0, #0
    expect eq, 3
    mrs r0, control
    cmp r0, #0
    expect eq, 4
    mrs r0, primask
    cmp r0, #0
    expect eq, 5

    ldr r0, [r7, #V_BOOTS]
    cmp r0, #1
    beq boot1
    cmp r0, #2
    beq boot2
    cmp r0, #3
    beq boot3
    movs r0, #6                     @ too many boots
    b fail

    @ --- Boot 1: reset from Thread mode on the process stack, with PRIMASK and the flags set
boot1:
    ldr r0, =PSP_TOP
    msr psp, r0
    movs r0, #2
    msr control, r0
    isb
    cpsid i
    ldr r0, =0xF0000000
    msr apsr_nzcvq, r0
    ldr r0, =DO_RESET
    movs r1, #1
    str r1, [r0]                    @ the next instruction is _start
    movs r0, #7
    b fail

    @ --- Boot 2: reset from the watchdog handler
boot2:
    ldr r1, =WDT_SEED
    movs r0, #32
    str r0, [r1]
wait:
    b wait

    @ --- Boot 3
boot3:
    ldr r0, =msg_pass
    bl puts
    svc 1                           @ end of simulation

    .ltorg

@ Exception 16: disarm the watchdog (a reset does not), then reset from Handler mode
    .type wdt_handler, %function
wdt_handler:
    ldr r1, =WDT_SEED
    movs r0, #0
    str r0, [r1]
    ldr r0, =DO_RESET
    movs r1, #1
    str r1, [r0]                    @ the next instruction is _start
    movs r0, #8
    b fail

@ Any other exception
    .type unexpected, %function
unexpected:
    movs r0, #99
    b fail

@ Print "reset: FAIL <r0>" and stop the simulator with an error
    .type fail, %function
fail:
    mov r4, r0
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
    .asciz "reset: PASS\n"
msg_fail:
    .asciz "reset: FAIL "
