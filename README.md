# thumbulator
Cycle-accurate ARMv6-M simulator

## Building
    make sim

### Strict alignment
ARMv6-M does not support unaligned memory accesses: a word access must be 4-byte aligned and a
halfword access 2-byte aligned, or the core takes a HardFault. By default the simulator does not
check this, and an unaligned access silently uses the aligned-down address. To catch such accesses:

    make sim STRICT_ALIGN=1

Any unaligned LDR/STR, LDRH/STRH/LDRSH, LDM/STM or PUSH/POP then stops the simulation with an error
naming the instruction, access size, address and PC, for example:

    Error: Unaligned 4-byte ldr at 0x00003162, pc=0x000002BC

The exit status is 1; with `-g` the simulator stops for GDB instead. Byte accesses are unaffected.
The default build is unchanged.
