# thumbulator
Cycle-accurate ARMv6-M simulator

## Building
    make sim

Build options can be combined, for example `make sim CORTEX_M0=1 STRICT_ALIGN=1`.

### Timing model
By default, instruction cycle counts match the **Cortex-M0+** (Arm DDI 0484B, table 3-1) with
zero wait states. To use **Cortex-M0** timings (Arm DDI 0432C, table 3-1) instead:

    make sim CORTEX_M0=1

The Cortex-M0's longer pipeline makes every instruction that writes the PC one cycle slower;
all other counts are the same:

| Instruction                    | Cortex-M0+ (default) | Cortex-M0 (`CORTEX_M0=1`) |
|--------------------------------|---------------------:|--------------------------:|
| B, B\<cond\> (taken)           | 2                    | 3                         |
| BL                             | 3                    | 4                         |
| BX, BLX                        | 2                    | 3                         |
| MOV PC, Rm / ADD PC, PC, Rm    | 2                    | 3                         |
| POP {..., PC}                  | 3+N                  | 4+N                       |

N is the number of registers in the list, including PC.

Notes on the timing model:
- Loads and stores take 2 cycles; the Cortex-M0+ single-cycle I/O port is not modeled.
- MULS takes 32 cycles (the small-multiplier configuration of both cores).
- WFE and WFI take 2 cycles and do not wait; NOP, YIELD and SEV take 1.
- BKPT executes as a NOP and takes 1 cycle. On hardware it halts or raises a HardFault,
  depending on the debug configuration.
- Exception entry and return latency are not modeled. CPS, MRS, MSR and the barrier
  instructions (ISB, DMB, DSB) are not implemented.

### Strict alignment
ARMv6-M does not support unaligned memory accesses: a word access must be 4-byte aligned and a
halfword access 2-byte aligned, or the core takes a HardFault. By default the simulator does not
check this, and an unaligned access silently uses the aligned-down address. To catch such accesses:

    make sim STRICT_ALIGN=1

Any unaligned LDR/STR, LDRH/STRH/LDRSH, LDM/STM or PUSH/POP then stops the simulation with an error
naming the instruction, access size, address and PC, for example:

    Error: Unaligned 4-byte ldr at 0x00003162, pc=0x000002BC

The exit status is 1; with `-g` the simulator stops for GDB instead. Byte accesses are unaffected.
Without `STRICT_ALIGN=1`, no alignment checks are compiled in.
