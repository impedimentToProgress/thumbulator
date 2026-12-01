@ faults: PC writes that must stop the simulation. Each case is built on its own, with
@ --defsym CASE_<case>=1, and `make -C tests check` runs it (see tests/Makefile): the simulator must
@ exit with status 1 and report the error at the address of the label fault_at. If the simulator
@ carries on instead, the program reaches `svc 1` and exits with status 0, and the check fails.
@
@ Writes that clear EPSR.T, so that the instruction at fault_at faults (INVSTATE, a HardFault):
@   bx          BX to an address with bit 0 clear
@   blx         BLX to an address with bit 0 clear
@   pop         POP {PC} of an address with bit 0 clear
@   bx_pc       BX PC: the PC reads as the instruction's address + 4, with bit 0 clear
@   reset       a reset vector with bit 0 clear
@   vector      an exception vector with bit 0 clear
@   excret_t    an exception return whose stacked xPSR has EPSR.T clear
@ Exception returns that are UNPREDICTABLE, reported at the returning instruction (fault_at):
@   excret_pc   a stacked return address with bit 0 set
@   excret_bad  an invalid EXC_RETURN value

    .syntax unified
    .cpu cortex-m0
    .thumb

    .ifndef RAM_START
    .equ RAM_START, 0x40000000      @ `make sim`; `make board` needs 0x20000000
    .endif
    .equ MSP_TOP,   RAM_START + 0x10000
    .equ WDT_SEED,  0x8000002C      @ simulator control register: watchdog period in cycles
    .equ ESPR_T,    0x01000000      @ EPSR.T in the xPSR

    .text
vectors:
    .word MSP_TOP                   @ 0x00: initial MSP
    .ifdef CASE_reset
    .word fault_at                  @ 0x04: reset, bit 0 clear
    .else
    .word _start                    @ 0x04: reset
    .endif
    .rept 14
    .word 0                         @ 0x08-0x3C: exceptions 2-15
    .endr
    .ifdef CASE_vector
    .word fault_at                  @ 0x40: exception 16, bit 0 clear
    .else
    .word wdt_handler               @ 0x40: exception 16 (IRQ 0), the watchdog
    .endif

    .global _start
    .type _start, %function
_start:
    .ifdef CASE_bx
    ldr r0, =fault_at
    bx r0
    .endif

    .ifdef CASE_blx
    ldr r0, =fault_at
    blx r0
    .endif

    .ifdef CASE_pop
    ldr r0, =fault_at
    push {r0}
    pop {pc}
    .endif

    .ifdef CASE_bx_pc
    bx pc
    nop
    .endif

    @ The exception cases: take a watchdog exception from this loop
    .ifdef CASE_vector
    .equ WDT_CASE, 1
    .endif
    .ifdef CASE_excret_t
    .equ WDT_CASE, 1
    .endif
    .ifdef CASE_excret_pc
    .equ WDT_CASE, 1
    .endif
    .ifdef CASE_excret_bad
    .equ WDT_CASE, 1
    .endif
    .ifdef WDT_CASE
    ldr r1, =WDT_SEED
    movs r0, #16
    str r0, [r1]
wait:
    b wait
    .endif

    .ifndef CASE_excret_pc
    .ifndef CASE_excret_bad
fault_at:
    .endif
    .endif
    svc 1                           @ reached only if the simulator carries on

@ Exception 16: disarms the watchdog, then sets up the exception return under test. The frame is at
@ SP: the exception comes from Thread mode on the main stack, 8-byte aligned.
    .type wdt_handler, %function
wdt_handler:
    ldr r1, =WDT_SEED
    movs r0, #0
    str r0, [r1]

    .ifdef CASE_excret_t
    ldr r0, =fault_at
    str r0, [sp, #24]               @ return to fault_at...
    ldr r0, [sp, #28]
    ldr r1, =ESPR_T
    bics r0, r1
    str r0, [sp, #28]               @ ... with EPSR.T clear
    bx lr
    .endif

    .ifdef CASE_excret_pc
    ldr r0, =resume + 1
    str r0, [sp, #24]               @ a return address with bit 0 set
fault_at:
    bx lr
resume:
    svc 1                           @ reached only if the simulator carries on
    .endif

    .ifdef CASE_excret_bad
    ldr r0, =0xFFFFFFF5             @ not one of 0xFFFFFFF1, 0xFFFFFFF9, 0xFFFFFFFD
fault_at:
    bx r0
    .endif

    bx lr

    .ltorg
