@ pc_write: reading and writing the PC (ARMv6-M ARM BranchWritePC(), ALUWritePC(), BXWritePC(),
@ BLXWritePC(), LoadWritePC()). Build and run it with `make -C tests check` (see tests/Makefile).
@ faults.s has the writes that clear EPSR.T, after which the next instruction faults.
@
@ It prints "pc_write: PASS" and ends with `svc 1`. On a failed check it prints
@ "pc_write: FAIL <check number>" and executes `svc 2`, which stops the simulator with an
@ "Unsupported instruction" error and exit status 1.
@
@ The checks, by number:
@   1-2    MOV Rd, PC and ADD Rd, PC read the instruction's address + 4 (bit 0 clear)
@   3-5    MOV PC and ADD PC ignore bit 0 of the value (ALUWritePC() is BranchWritePC()), and the PC
@          then still reads with bit 0 clear
@   6-7    BX and POP {PC} to an address with bit 0 set branch to that address with bit 0 clear, and
@          the PC then reads with bit 0 clear
@   8-9    BL and BLX set LR to the next instruction's address with bit 0 set; BX LR returns

    .syntax unified
    .cpu cortex-m0
    .thumb

    .ifndef RAM_START
    .equ RAM_START, 0x40000000      @ `make sim`; `make board` needs 0x20000000
    .endif
    .equ MSP_TOP,   RAM_START + 0x10000
    .equ UART,      0xE0000000      @ a store prints its low byte

    @ Fail with check number \n unless condition \cond holds
    .macro expect cond, n
    b\cond 1f
    movs r0, #\n
    b fail
1:
    .endm

    @ Fail with check number \n unless MOV reads the PC as its own address + 4
    .macro expect_pc_read n
2:  mov r1, pc
    ldr r2, =2b + 4
    cmp r1, r2
    expect eq, \n
    .endm

    .text
vectors:
    .word MSP_TOP                   @ 0x00: initial MSP
    .word _start                    @ 0x04: reset
    .rept 30
    .word unexpected                @ 0x08-0x7C: exceptions 2-31
    .endr

    .global _start
    .type _start, %function
_start:
    @ --- Reading the PC
read_mov:
    mov r0, pc
    ldr r1, =read_mov + 4
    cmp r0, r1
    expect eq, 1
    movs r0, #0
read_add:
    add r0, pc
    ldr r1, =read_add + 4
    cmp r0, r1
    expect eq, 2

    @ --- MOV PC and ADD PC ignore bit 0
    ldr r0, =mov_odd + 1
    mov pc, r0
    movs r0, #3
    b fail
mov_odd:
    expect_pc_read 3
    ldr r0, =mov_even
    mov pc, r0
    movs r0, #4
    b fail
mov_even:
    movs r0, #3                     @ add_odd - (add_here + 4), plus bit 0
add_here:
    add pc, r0
    movs r0, #5
    b fail
add_odd:
    .if add_odd - add_here != 6
    .error "the code between add_here and add_odd changed: fix the offset in r0"
    .endif
    expect_pc_read 5

    @ --- Interworking writes with bit 0 set: EPSR.T stays set
    ldr r0, =bx_odd + 1
    bx r0
    movs r0, #6
    b fail
bx_odd:
    expect_pc_read 6
    ldr r0, =pop_odd + 1
    push {r0}
    pop {pc}
    movs r0, #7
    b fail
pop_odd:
    expect_pc_read 7

    @ --- BL and BLX: LR is the next instruction's address with bit 0 set
    movs r2, #0
    bl get_lr
bl_return:
    ldr r1, =bl_return + 1
    cmp r2, r1
    expect eq, 8
    movs r2, #0
    ldr r3, =get_lr                 @ a function symbol: bit 0 set
    blx r3
blx_return:
    ldr r1, =blx_return + 1
    cmp r2, r1
    expect eq, 9

    ldr r0, =msg_pass
    bl puts
    svc 1                           @ end of simulation

    .ltorg

@ Copy LR to r2 and return
    .type get_lr, %function
get_lr:
    mov r2, lr
    bx lr

@ Any exception
    .type unexpected, %function
unexpected:
    movs r0, #99
    b fail

@ Print "pc_write: FAIL <r0>" and stop the simulator with an error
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
    .asciz "pc_write: PASS\n"
msg_fail:
    .asciz "pc_write: FAIL "
