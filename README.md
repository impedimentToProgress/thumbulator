# thumbulator
Cycle-accurate ARMv6-M, ARMv7-M and ARMv8-M Baseline simulator

thumbulator runs a raw ARMv6-M (Thumb) flash image and counts the cycles it takes, using the
instruction timings of the Cortex-M0+ (or, optionally, the Cortex-M0). Built with
`make sim CORTEX_M3=1` it runs ARMv7-M (Thumb-2) images instead, with Cortex-M3 timings
(see [ARMv7-M](#armv7-m-cortex-m3)), and built with `make sim CORTEX_M23=1` it runs ARMv8-M
Baseline programs with Cortex-M23 timings (see
[ARMv8-M Baseline (Cortex-M23)](#armv8-m-baseline-cortex-m23)). It has a GDB remote stub
for debugging, simulated power-failure resets and a cycle-driven watchdog. For intermittent-computing
research it also has Ratchet/Clank instrumentation (memory-access tracing, checkpoint cost
accounting, idempotence analysis), which is compiled in only with `make sim RATCHET_CLANK=1`.

## Building
Requirements: a C99 compiler (`gcc`), `make`, and the OpenSSL development libraries. The link
step always passes `-lssl -lcrypto`, although nothing uses them in a default build (see `MD5`
below). On Debian/Ubuntu:

    sudo apt install build-essential libssl-dev

Then:

    make sim        # builds ./sim_main
    make clean      # removes ./sim_main and object files

`make sim` always rebuilds every file, so you can switch options without `make clean`. The build is warning-free with GCC and clang.

### Build options
Pass these on the `make` command line; they can be combined, for example
`make sim CORTEX_M0=1 STRICT_ALIGN=1`.

| Option           | Effect                                                                        |
|------------------|-------------------------------------------------------------------------------|
| `CORTEX_M0=1`    | Cortex-M0 instead of Cortex-M0+: its instruction timings ([Timing model](#timing-model)) and no CONTROL.nPRIV ([Processor model](#processor-model)) |
| `CORTEX_M3=1`    | ARMv7-M (Thumb-2) with Cortex-M3 timings instead of ARMv6-M ([ARMv7-M](#armv7-m-cortex-m3)). Cannot be combined with `CORTEX_M0=1` or `CORTEX_M23=1`. |
| `CORTEX_M23=1`   | ARMv8-M Baseline with Cortex-M23 timings ([ARMv8-M Baseline](#armv8-m-baseline-cortex-m23)). Cannot be combined with `CORTEX_M0=1` or `CORTEX_M3=1`. |
| `STRICT_ALIGN=1` | Stop on unaligned word/halfword accesses ([Strict alignment](#strict-alignment)) |
| `GDB_PORT=<port>`| TCP port for the GDB server (default 10583; see [Debugging with GDB](#debugging-with-gdb)) |
| `RATCHET_CLANK=1`| Enable the Ratchet/Clank research instrumentation ([Intermittent-computing research](#intermittent-computing-research-ratchet-clank)) |
| `COPS="..."`     | Replace the compiler flags (default `-std=c99 -O3 -Wall -pedantic`), e.g. to add `-g`. The options above still apply. |

`make board` builds the same simulator with RAM at `0x20000000`, the usual Cortex-M SRAM base,
instead of `0x40000000`. It takes the same options, for example `make board CORTEX_M0=1`. Link
programs for the RAM base of the build they will run on: a program built for one base fails
with "Memory access out of range" on the other. For any other base, set `RAM_START` (see
[Compile-time parameters](#compile-time-parameters)).

Every other setting is a `#define` in the source; see [Compile-time parameters](#compile-time-parameters).

## Running a program
    ./sim_main program.bin          # run
    ./sim_main -g program.bin       # run under GDB (see Debugging with GDB)

- **Input:** a raw binary image (`arm-none-eabi-objcopy -O binary program.elf program.bin`), not
  an ELF file. It is loaded into flash at address `0x00000000` (up to 8 MB).
- **Reset:** the initial SP is read from word 0 of the image and the reset vector from word 1. The
  reset vector must be a Thumb address (bit 0 set); otherwise the first instruction faults and the
  simulation stops (see [Processor model](#processor-model)). The program starts in privileged
  Thread mode on the main stack.
- **Memory:** RAM starts zeroed. Nothing is loaded into RAM, so startup code must copy any
  initialized data (`.data`) from flash itself.
- **Output:** each store to `0xE0000000` prints the low byte of the stored value to stdout. This
  can be turned off with `DISABLE_PROGRAM_PRINTING 1`.
- **Exit:** the program ends the simulation with `svc 1` (encoding `0xDF01`). The simulator then
  prints the totals to stdout and exits with status 0:

      Program exit after
      	197 ticks
      	124 instructions

  "Ticks" are cycles. Any other `svc` is an error.
- **Errors:** an invalid memory access, undefined instruction or failed check prints a message to
  stderr and exits with status 1.
- **stderr** also gets a short banner at startup (file name, flash and RAM ranges).

### Example
A minimal program that prints a line and exits. `hello.c`:

```c
#include <stdint.h>

#define UART (*(volatile uint32_t *)0xE0000000)   // thumbulator prints the low byte of each store

extern uint32_t __stack;                          // top of RAM, from thumbulator.ld
int main(void);

void _start(void)
{
    main();
    __asm volatile("svc 1");                      // svc 1 ends the simulation
}

// Word 0: initial SP, word 1: reset vector
__attribute__((section(".vectors"), used))
static const void *const vectors[] = { &__stack, _start };

static void print(const char *s)
{
    while (*s)
        UART = *s++;
}

int main(void)
{
    print("Hello from thumbulator\n");
    return 0;
}
```

`thumbulator.ld` (this example has no initialized data, so it needs no `.data` copy):

```
MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 8M
    RAM   (rwx) : ORIGIN = 0x40000000, LENGTH = 8M
}

SECTIONS
{
    .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) } > FLASH
    .bss  : { *(.bss*) *(COMMON) } > RAM
}

__stack = ORIGIN(RAM) + LENGTH(RAM);
```

Build and run it:

    arm-none-eabi-gcc -mcpu=cortex-m0 -mthumb -O2 -nostdlib -T thumbulator.ld hello.c -o hello.elf
    arm-none-eabi-objcopy -O binary hello.elf hello.bin
    ./sim_main hello.bin

stdout shows:

    Hello from thumbulator
    Program exit after
    	197 ticks
    	124 instructions

### Debugging with GDB
`./sim_main -g program.bin` starts a GDB remote server and waits for a connection before running
the first instruction. Connect with an ARM-capable GDB:

    arm-none-eabi-gdb hello.elf          # or gdb-multiarch
    (gdb) target remote localhost:10583

Tested with GDB 15 (`gdb-multiarch` on Ubuntu 24.04).

- **Port:** the server listens on TCP port **10583** (`RSP_PORT` in `rsp-server.h`) on all
  interfaces, with no authentication, and prints `Listening for RSP on port 10583`. To run several
  simulators under GDB at once, build each with its own port: `make sim GDB_PORT=<port>`. If the
  port is already in use, the simulator prints an error and exits with status 1.
- **Supported:** register and memory reads and writes (including the
  [control registers](#simulator-control-registers)), single-step, continue, software breakpoints
  and write watchpoints. Hardware breakpoints and read/access watchpoints are not supported.
- **Registers:** R0–R12, SP, LR, PC and xPSR. The PC is the address of the next instruction, with
  bit 0 clear; bit 0 of a value written to the PC is ignored. The xPSR holds the flags, the Thumb
  bit (EPSR.T) and the exception number; writes to it are ignored.
- **Exit and errors:** with `-g`, program exit (`svc 1`) and simulator errors stop with a SIGTRAP
  instead of exiting. The next `continue` ends the simulation, which GDB reports as "Remote
  connection closed".
- **Watchpoints:** the simulator stops after the instruction that writes the watched address. GDB
  for ARM expects the stop before that instruction runs, so it steps one more instruction and
  reports the hit one instruction late.
- **Power failures:** a write watchpoint on `0x80000010` stops the simulator once
  `cyclesSinceReset` reaches `resetAfterCycles`. A GDB script can use this to simulate a power
  failure by writing `do_reset`.

## Memory map
| Address range               | Contents                                                          |
|-----------------------------|-------------------------------------------------------------------|
| `0x00000000`–`0x007FFFFF`   | Flash, 8 MB. Holds the program image; also writable by the program. |
| `0x40000000`–`0x407FFFFF`   | RAM, 8 MB. Zeroed at start. `0x20000000`–`0x207FFFFF` with `make board`. |
| `0x80000000`–`0x80000047`   | Simulator control registers (below)                               |
| `0xE0000000`                | Console: a store prints its low byte (if enabled); a load returns 0 |
| `0xE000E010`–`0xE000E01C`   | SysTick: CSR, RVR, CVR, CALIB. Counts down by cycles; its interrupt is not implemented. |

Any other address stops the simulation with "Memory access out of range". Note that `make sim`
puts RAM at `0x40000000`, not at `0x20000000` as on most Cortex-M parts; use `make board` for
`0x20000000`.

### Simulator control registers
32-bit registers at `0x80000000` + offset. A program can write them with ordinary stores, and GDB
can read and write them. A program **cannot read** them: a load from this range is an error.

| Offset        | Register            | Meaning                                                    |
|---------------|---------------------|------------------------------------------------------------|
| `0x00`/`0x04` | `cycleCount`        | Total cycles (low/high word)                               |
| `0x08`/`0x0C` | `wastedCycles`      | Cycles re-executed after checkpoint restores (low/high word) |
| `0x10`        | `cyclesSinceReset`  | Cycles since the last reset. A GDB write watchpoint here is special (see above). |
| `0x14`        | `cyclesSinceCP`     | Cycles since the last checkpoint                           |
| `0x18`        | `addrOfCP`          | Address of the checkpoint routine; reaching it clears `cyclesSinceCP` (`RATCHET_CLANK=1` builds only) |
| `0x1C`        | `addrOfRestoreCP`   | Address of the restore routine; reaching it adds `cyclesSinceCP` to `wastedCycles` (`RATCHET_CLANK=1` builds only) |
| `0x20`        | `resetAfterCycles`  | Threshold for the power-failure watchpoint                 |
| `0x24`        | `do_reset`          | Write non-zero to reset the CPU, as a power failure would: execution restarts at the reset vector, in the reset state. RAM and flash keep their contents, and so does `wdt_seed` (the watchdog stays armed). |
| `0x28`        | `PRINT_STATE_DIFF`  | Non-zero: print changed registers after every instruction (stderr) |
| `0x2C`        | `wdt_seed`          | Non-zero: raise exception 16 (IRQ 0, vector at `0x40`) every `wdt_seed` cycles |
| `0x30`        | `wdt_val`           | Watchdog cycle counter                                     |
| `0x34`–`0x44` | `md5[0..4]`         | MD5 command and result (see `MD5`; currently unusable)     |

The watchdog takes its exception by rolling the registers back to before the instruction during
which the count was reached. That instruction's address is stacked, so it runs again when the
handler returns; any memory writes it made are not undone. If that instruction is the store that
armed the watchdog, there is nothing to roll back to, so the exception is taken one instruction
later and returns to the instruction after the store.

See [Processor model](#processor-model) for how the exception is taken and returned from.

`PRINT_STATE_DIFF` and the watchdog both need the registers saved before every instruction, so the
simulator only does that while one of them is non-zero (or `VERIFY_BRANCHES_TAGGED` or
`PRINT_CHECKPOINTS` is compiled in). Either one slows simulation noticeably: skipping the copy made
the UlSWaP benchmarks about 40% faster. The store that turns `PRINT_STATE_DIFF` on prints no diff
of its own.

## Processor model
thumbulator executes the ARMv6-M instruction set: the 16-bit Thumb instructions and the 32-bit BL,
MRS, MSR, DMB, DSB and ISB. Any other 32-bit instruction stops the simulation with an error,
"Unsupported instruction" (or "Malformed instruction" when its first halfword is in
`0xE800`–`0xEFFF` or `0xF800`–`0xFFFF`).

- **Reset** enters privileged Thread mode on the main stack (MSP), with PRIMASK and CONTROL clear.
- **The PC** reads as the instruction's address + 4 (MOV, ADD; ADR and LDR (literal) use that
  value aligned down to 4 bytes), and its bit 0 is always 0: the Thumb state is EPSR.T. Writes to
  the PC follow the architecture:
  - B, B\<cond\>, BL, and MOV PC and ADD PC (`BranchWritePC()`, `ALUWritePC()`) ignore bit 0 of
    the target.
  - BX, BLX and POP {..., PC} (`BXWritePC()`, `BLXWritePC()`, `LoadWritePC()`), exception returns
    and vector fetches (including reset) set EPSR.T from bit 0 of the target. When it is 0, the
    next instruction faults (INVSTATE, a HardFault on ARMv6-M). thumbulator does not model the
    HardFault: it stops with `Error: EPSR.T is clear at <address>`. BX PC is such a branch, since
    the PC reads with bit 0 clear.
  - BL and BLX set LR to the next instruction's address with bit 0 set.
- **MRS and MSR** access APSR, IAPSR, EAPSR, XPSR, IPSR, EPSR, IEPSR, MSP, PSP, PRIMASK and CONTROL.
  The xPSR writes change only the flags (N, Z, C, V), and the EPSR reads as zero. Encodings the
  architecture calls UNPREDICTABLE (SP or PC as the register, any other special register, an MSR
  mask other than `10`) stop the simulation with "Unsupported instruction".
- **Stacks:** SP is the MSP or the PSP. Setting CONTROL.SPSEL in Thread mode switches SP to the
  PSP; in Handler mode SPSEL reads as zero and ignores writes, and SP is always the MSP.
- **Privilege:** CONTROL.nPRIV makes Thread mode unprivileged, as on a Cortex-M0+ built with its
  unprivileged/privileged option. Unprivileged code reads MSP, PSP and PRIMASK as zero; its writes
  to them and to CONTROL are ignored and CPS does nothing, but it can still write the flags.
  Memory accesses are not checked. Handler mode is always privileged, so an exception handler can
  clear nPRIV. With `CORTEX_M0=1` there is no nPRIV, as on the Cortex-M0: CONTROL bit 0 reads as
  zero and all code is privileged.
- **PRIMASK** is set and cleared by CPSID/CPSIE and MSR, and MRS reads it, but it masks nothing:
  the watchdog exception is still taken.
- **Barriers:** memory accesses complete in program order and nothing is prefetched, so DMB, DSB
  and ISB (with any option) only take time.
- **Exception entry:** the only exception is the watchdog's (exception 16, see
  [Simulator control registers](#simulator-control-registers)). Entry pushes the 8-word frame
  (R0–R3, R12, LR, return address, xPSR) onto the active stack, 8-byte aligned: if SP is 4 modulo
  8, the frame starts 4 bytes lower and bit 9 (SPREALIGN) of the stacked xPSR is set. The stacked
  xPSR also holds the flags, the Thumb bit (EPSR.T, bit 24) and the interrupted code's IPSR; the
  return address has bit 0 clear. The CPU then switches to Handler mode on the MSP with IPSR 16,
  sets LR to EXC_RETURN (`0xFFFFFFF9` from Thread mode on the MSP, `0xFFFFFFFD` from Thread mode on
  the PSP, `0xFFFFFFF1` from Handler mode) and branches to the vector at `0x40`, whose bit 0 sets
  EPSR.T.
- **Exception return:** in Handler mode, BX or POP {..., PC} with an EXC_RETURN value pops the
  frame from the stack that EXC_RETURN names, adds back the SPREALIGN word, and restores the flags,
  IPSR and EPSR.T (if that is 0, the instruction returned to faults). What the architecture calls
  UNPREDICTABLE stops the simulation with an error: an EXC_RETURN other than the three above, a
  stacked return address with bit 0 set, or a stacked IPSR that does not match the mode returned
  to (0 for Thread mode, non-zero for Handler mode).
- Unlike the hardware, exceptions have no priorities: a handler that runs longer than the
  watchdog period is interrupted by the next watchdog exception.

## Compile-time parameters
Apart from the build options, these are plain `#define`s: edit the file and rebuild. Only
`RAM_START`, `STRICT_ALIGNMENT`, `TIMING_CORTEX_M0`, `ARMV8M_BASE`, `RSP_PORT` and `RATCHET_CLANK` can also be set with `-D`
(the build options and `make board` do this for you).

### `sim_support.h`
**Memory map**

| Parameter                        | Default        | Meaning                                         |
|----------------------------------|----------------|-------------------------------------------------|
| `RAM_START`                      | `0x40000000`   | Base of RAM (`make board`: `0x20000000`)        |
| `RAM_SIZE`, `RAM_ADDRESS_MASK`   | 8 MB           | RAM size (a power of two); the mask follows from it |
| `FLASH_START`                    | `0x0`          | Base of flash                                   |
| `FLASH_SIZE`, `FLASH_ADDRESS_MASK` | 8 MB         | Flash size (a power of two); the mask follows from it                    |
| `CPU_FREQ`                       | `24000000`     | Only sets the SysTick CALIB value (`CPU_FREQ/100`) |
| `MEMMAPIO_START`, `MEMMAPIO_SIZE`| `0x80000000`, 72 bytes | Control-register window                 |
| `WATCHPOINT_ADDR`                | `0x80000010`   | Address of the power-failure watchpoint         |

**Program output**

| Parameter                  | Default | Meaning                                                  |
|----------------------------|---------|----------------------------------------------------------|
| `DISABLE_PROGRAM_PRINTING` | `0`     | `0` prints stores to `0xE0000000` to stdout; `1` discards them |

**Tracing** (all off by default)

| Parameter                  | Output | Prints                                                 |
|----------------------------|--------|--------------------------------------------------------|
| `PRINT_INST`               | stderr | Disassembly of each instruction                        |
| `PRINT_ALL_STATE`          | stdout | PC and all registers before each instruction           |
| `PRINT_STATE_DIFF_INIT`    | stderr | Changed registers after each instruction. This is the initial value of the `PRINT_STATE_DIFF` control register. Its default `(0 & (PRINT_ALL_STATE))` is always 0; set it to `1` to enable. |
| `PRINT_STORES_WITH_STATE`  | stdout | `write: <address> <value>` for each store. Its default is also `(0 & ...)`; set it to `1` to enable. |
| `PRINT_ALL_MEM`            | stderr | Every RAM and flash read and write                     |
| `PRINT_RAM_WRITES`         | stderr | Every RAM write                                        |
| `PRINT_FLASH_WRITES`       | stderr | Every flash write                                      |

**Checks** (all off by default: each one trades speed for catching program or simulator errors)

| Parameter                | Default | Meaning                                                      |
|--------------------------|---------|--------------------------------------------------------------|
| `STRICT_ALIGNMENT`       | `0`     | Stop on unaligned word/halfword accesses (`make sim STRICT_ALIGN=1`) |
| `MEM_CHECKS`             | `0`     | Older, partial check: unaligned word accesses at the memory interface only |
| `VERIFY_BRANCHES_TAGGED` | `0`     | Error if the PC changes without the instruction marking a branch |
| `HOOK_GPR_ACCESSES`      | `0`     | Warn "SP crosses heap" whenever LR is written (every BL/BLX call) while SP is below `RAM_START + 0x10000`. The check is `report_sp()` in `sim_support.c`, installed for LR (index 14) in the `gprWriteHooks` table there. |

### Intermittent-computing research (Ratchet, Clank)
These parameters are in `ratchet_clank.h`, and the instrumentation itself is in `ratchet_clank.c`.
`RATCHET_CLANK` is the master switch for this group. It is `0` by default, which forces every
parameter below off, whatever its own setting, and also removes the per-instruction checkpoint
tracking from the main loop (`rc_after_instruction()`: the `addrOfCP`/`addrOfRestoreCP` checks
and the hard-coded checkpoint addresses). Build with `make sim RATCHET_CLANK=1` (or
`-DRATCHET_CLANK=1`) to compile the instrumentation in; the individual settings below then apply
as written.

| Parameter            | Setting      | Meaning (only with `RATCHET_CLANK=1`)                       |
|----------------------|--------------|-------------------------------------------------------------|
| `RATCHET_CLANK`      | `0`          | Master switch for everything in this table                  |
| `PRINT_MEM_OPS`      | `1`          | Log each program load and store to stdout: `cycle insn R addr value` or `cycle insn W addr old new` (values in decimal) |
| `MEM_COUNT_INST`     | `0`          | Count loads, stores and checkpoints; print the totals at exit |
| `PRINT_CHECKPOINTS`  | `0`          | Print a line (stderr) each time a checkpoint address is reached |
| `REPORT_IDEM_BREAKS` | `0`          | Clank idempotence analysis: CSV of read/write conflicts at each checkpoint (stderr) |
| `IGNORE_ADDRESS`     | `0x40000000` | Address excluded from the idempotence analysis (absolute: does not follow `RAM_START`) |

The checkpoint addresses used by `PRINT_CHECKPOINTS`, `MEM_COUNT_INST` and `REPORT_IDEM_BREAKS`
are hard-coded in `ratchet_clank.c`, in the `switch (cp_addr)` in `rc_after_instruction()`: `0xD8`, `0xF0`, `0x102`,
`0x116`, `0x12A`, `0x13E`, `0x152`, `0x168`, `0x180` and `0x19C`. They belong to one particular
program build, so change them for yours.

### `exmemwb.h`
| Parameter            | Default | Meaning                                                      |
|----------------------|---------|--------------------------------------------------------------|
| `ARMV7M`             | `0`     | ARMv7-M with Cortex-M3 timings (`make sim CORTEX_M3=1`)      |
| `TIMING_CORTEX_M0`   | `0`     | Select the Cortex-M0: its timings, and no CONTROL.nPRIV (`make sim CORTEX_M0=1`) |
| `TIMING_BRANCH`      | 2 (M0: 3, M3: 3) | B, taken B\<cond\>, BX, BLX                         |
| `TIMING_BRANCH_LINK` | 3 (M0: 4, M3: 3) | BL                                                  |
| `TIMING_PC_UPDATE`   | 2 (M0: 3, M3: 3) | MOV/ADD PC                                          |
| `TIMING_POP_PC`      | 2 (M0: 3, M3: 3) | Added to 1+N for POP {..., PC}                      |
| `TIMING_SYSTEM`      | 3 (M0: 4, M3: 1) | MRS, MSR, DMB, DSB, ISB (ARMv7-M: `exmemwb_v7m.c` times them itself) |
| `TIMING_MULS`        | 32 (M3: 1) | MULS                                                      |
| `TIMING_WFX`         | 2 (M3: 1) | WFE, WFI                                                   |
| `TIMING_MEM`         | 2       | Single loads and stores (ARMv6-M)                            |
| `TIMING_M3_P`, `TIMING_M3_P_LOAD` | 2, 3 | Cortex-M3 pipeline refill after a branch, and after a load to the PC |
| `ARMV8M_BASE`        | `0`     | ARMv8-M Baseline with Cortex-M23 timings (`make sim CORTEX_M23=1`) |
| `TIMING_LDM_BASE_IN_LIST` | 0 (M23: 2) | Added to 1+N for an LDM whose list includes the base register |
| `TIMING_DIV`         | 37 (M23 only) | SDIV, UDIV: the Cortex-M23's small divider (the fast one takes 21) |

Every other instruction's cycle count is the return value of its handler in `exmemwb_*.c`, for
example `adcs()` in `exmemwb_arith.c` returns 1. The Cortex-M3 load, store, multiply and divide
timings are in `exmemwb_v7m.c`, and the ARMv8-M Baseline instructions' counts are macros at the top
of `exmemwb_v8mb.c`. The Cortex-M23 build uses the default (Cortex-M0+) values above.

### Other files
| Parameter      | Location                       | Meaning                                         |
|----------------|--------------------------------|-------------------------------------------------|
| `MD5`          | `sim_support.c` (undefined)    | Lets a debugger request an MD5 of RAM and flash through `md5[0]`. It currently does not compile when defined: the macro name clashes with OpenSSL's `MD5()` function. |
| `RSP_PORT`     | `rsp-server.h`                 | GDB server port, default 10583 (`make sim GDB_PORT=<port>`). Must be 1–65535; the build fails otherwise. |

## Timing model
By default, instruction cycle counts match the **Cortex-M0+** (Arm DDI 0484B, table 3-1) with
zero wait states. To use **Cortex-M0** timings (Arm DDI 0432C, table 3-1) instead:

    make sim CORTEX_M0=1

The Cortex-M0's longer pipeline makes every instruction that writes the PC one cycle slower,
and MRS, MSR and the barriers also take one cycle more; all other counts are the same:

| Instruction                    | Cortex-M0+ (default) | Cortex-M0 (`CORTEX_M0=1`) |
|--------------------------------|---------------------:|--------------------------:|
| B, B\<cond\> (taken)           | 2                    | 3                         |
| BL                             | 3                    | 4                         |
| BX, BLX                        | 2                    | 3                         |
| MOV PC, Rm / ADD PC, PC, Rm    | 2                    | 3                         |
| POP {..., PC}                  | 3+N                  | 4+N                       |
| MRS, MSR                       | 3                    | 4                         |
| DMB, DSB, ISB                  | 3                    | 4                         |

N is the number of registers in the list, including PC.

Notes on the timing model:
- Loads and stores take 2 cycles; the Cortex-M0+ single-cycle I/O port is not modeled.
- MULS takes 32 cycles (the small-multiplier configuration of both cores).
- WFE and WFI take 2 cycles and do not wait; NOP, YIELD and SEV take 1.
- BKPT executes as a NOP and takes 1 cycle. On hardware it halts or raises a HardFault,
  depending on the debug configuration.
- CPSID and CPSIE take 1 cycle.
- Exception entry and return latency are not modeled.

For the Cortex-M3 timings of `CORTEX_M3=1` builds, see [ARMv7-M](#armv7-m-cortex-m3).

## Strict alignment
ARMv6-M does not support unaligned memory accesses: a word access must be 4-byte aligned and a
halfword access 2-byte aligned, or the core takes a HardFault. By default the simulator does not
check this, and an unaligned access silently uses the aligned-down address. To catch such accesses:

    make sim STRICT_ALIGN=1

Any unaligned LDR/STR, LDRH/STRH/LDRSH, LDM/STM or PUSH/POP then stops the simulation with an error
naming the instruction, access size, address and PC, for example:

    Error: Unaligned 4-byte ldr at 0x00003162, pc=0x000002BC

The exit status is 1; with `-g` the simulator stops for GDB instead. Byte accesses are unaffected.
Without `STRICT_ALIGN=1`, no alignment checks are compiled in.

ARMv7-M (`CORTEX_M3=1`) allows unaligned LDR, STR, LDRH, STRH and LDRSH, as the Cortex-M3 does
when CCR.UNALIGN_TRP is clear (its reset value), and the simulator performs them byte by byte.
GCC relies on this: it emits unaligned word accesses for ARMv7-M by default (`-munaligned-access`).
`STRICT_ALIGN=1` then models UNALIGN_TRP set, and stops on those too. LDM, STM, PUSH, POP, LDRD,
STRD and the exclusives always stop on an unaligned address, as they fault on hardware.

ARMv8-M Baseline (`CORTEX_M23=1`) has the ARMv6-M rule, and `STRICT_ALIGN=1` works the same way
in that build. Its exclusive and acquire/release accesses (LDREX, STREX, LDA, STL and their
variants) are always checked, with or without the option.

## ARMv7-M (Cortex-M3)
`make sim CORTEX_M3=1` builds a simulator for the ARMv7-M architecture (Arm DDI 0403E) with
Cortex-M3 r2p0 timings. It runs ARMv7-M images, such as GCC output for `-mcpu=cortex-m3`, and
ARMv6-M images as well. The default build is unchanged and remains ARMv6-M only.

Implemented:
- All ARMv7-M Thumb instructions: the 32-bit data-processing, bit-field, saturate, multiply,
  long multiply and divide instructions; every load/store addressing mode, including LDRD/STRD,
  LDM/STM, the unprivileged forms (executed as privileged) and the PLD/PLI hints (no-ops); TBB/TBH,
  CBZ/CBNZ, B.W, BL; MRS/MSR for every special register (APSR with Q, IPSR, EPSR, MSP, PSP,
  PRIMASK, BASEPRI, BASEPRI_MAX, FAULTMASK, CONTROL); hints and barriers (no-ops).
- IT blocks, including the 16-bit instructions that set flags only outside an IT block.
- LDREX/STREX/CLREX with a local exclusive monitor. STREX succeeds only at the address of the last
  LDREX; STREX, CLREX and exception entry and return clear the monitor.
- Exceptions stack and restore the IT state, the Q flag and IPSR in xPSR, and LDR, LDM and POP into
  the PC perform an exception return in Handler mode, as BX does. Otherwise exception entry and
  return, and the PC writes, work as in the default build (see [Processor model](#processor-model)):
  LDR, LDM and POP to the PC set EPSR.T from bit 0 of the value (`LoadWritePC()`), and the
  32-bit B, BL, CBZ, CBNZ, TBB and TBH ignore it. CPSID i and CPSID f set PRIMASK and FAULTMASK, which
  only MRS reads: nothing masks the watchdog.

**The watchdog and STREX.** The watchdog's rollback (see
[Simulator control registers](#simulator-control-registers)) restores the exclusive monitor with
the registers. A STREX that will be rolled back skips its memory write. Without this, an atomic
increment interrupted at its STREX would be applied twice: the first execution would write
memory, and the rerun after the handler would fail and retry.

Not implemented: the ARMv7E-M DSP instructions (Cortex-M4), floating point, coprocessor
instructions, privilege checks (except that CPS, shared with ARMv6-M, does nothing in unprivileged
code), and the fault exceptions (an undefined or unpredictable
instruction, or a disallowed unaligned access, stops the simulation with an error).

`insnCount` counts every instruction that reaches execute, including the IT instruction and
instructions skipped because their IT condition failed (each takes a cycle).

### Cortex-M3 timing model
Cycle counts follow the Cortex-M3 r2p0 Technical Reference Manual (Arm DDI 0337H), table 3.1 and
section "Load/store timings", with zero wait states. Where the TRM gives a range without the rule
behind it, the model picks a value:

| Instruction | Cycles | TRM |
|-------------|-------:|-----|
| Data processing, MUL, MULS, bit field, extend, reverse, CLZ, SSAT/USAT | 1 | 1 |
| MLA, MLS | 2 | 2 |
| SMULL, UMULL | 5 | 3 to 5, early termination |
| SMLAL, UMLAL | 7 | 4 to 7, early termination |
| SDIV, UDIV | 12 | 2 to 12, early termination |
| B, BL, BX, BLX, MOV/ADD PC; B\<cond\>, CBZ, CBNZ taken | 1 + P = 3 | 1 + P, P = 1 to 3 |
| B\<cond\>, CBZ, CBNZ not taken | 1 | 1 |
| Single load (LDR, LDRB, LDRH, LDRSB, LDRSH, literal, LDREX) | 2, or 1 when pipelined | 2 |
| Store with an immediate offset (STR, STRB, STRH) | 1 | "always one cycle" |
| Store with a register offset | 2, or 1 when pipelined | 2 |
| Unaligned load | +1 (halfword at an odd address, word at a halfword boundary), +2 (word at an odd address) | same; stores: none |
| LDRD, STRD | 3 | 1 + N, "three cycles" |
| LDM, STM, PUSH, POP | 1 + N | 1 + N |
| LDR PC | 5 | "at least five cycles" |
| LDM, POP with PC | 1 + N + 3 | 1 + N + P, three for the reload |
| TBB, TBH | 6 | "at least six cycles" |
| IT | 0 after a 16-bit instruction (folded), else 1 | 1, foldable |
| Instruction whose IT condition fails | 1 | |
| MRS, MSR, CPS | 1 | 1 or 2 |
| DMB, DSB / ISB | 1 / 1 + P | 1 + B |
| WFE, WFI, SEV, YIELD, NOP | 1 | 1 + W for WFE, WFI |

N is the number of registers transferred. A load or store is pipelined (one cycle less) when it
immediately follows a single load without base update, and that load's destination is not used
to compute its address. Loads with base update take 2 cycles and are not pipelined, and nothing
pipelines behind a store. LDREX and STREX pipeline as loads; LDRD, STRD, LDM and STM do not
pipeline. Not modeled: the extra cycle the TRM allows for PC-relative loads ("might add a
cycle"), a base-update load shortening to one cycle when the next instruction reads no registers,
and the dependence of P on the target's alignment and width.

## ARMv8-M Baseline (Cortex-M23)
    make sim CORTEX_M23=1

This build runs programs for ARMv8-M Baseline, the architecture of the Cortex-M23 (compile them
with `-mcpu=cortex-m23`). It also runs ARMv6-M programs, which are a subset. It follows the Armv8-M
Architecture Reference Manual (Arm DDI 0553B.z) for a processor without the Main Extension and
without the Security Extension, that is, a Cortex-M23 built without TrustZone. The code is in
`exmemwb_v8mb.c`, with the exception changes in `except.c`.

**Instructions.** In addition to the ARMv6-M 16-bit instructions, this build executes:
- CBZ, CBNZ, and the 32-bit B.W, BL, MOVW, MOVT, SDIV and UDIV. Division by zero gives 0.
- LDREX, STREX, CLREX and the byte and halfword forms, with a local exclusive monitor.
- The load-acquire and store-release instructions LDA, STL, LDAEX and STLEX, in all three sizes.
- MRS and MSR for APSR, IPSR, EPSR and their combinations, MSP, PSP, PRIMASK and CONTROL. Writing
  CONTROL.SPSEL in Thread mode switches between the main and process stacks.
- ISB, DMB, DSB, SG and TT/TTT.

MRS, MSR, ISB, DMB and DSB are ARMv6-M instructions too (see [Processor model](#processor-model)).
This build has its own MRS and MSR, which follow ARMv8-M.

**Without the Security Extension** the processor is always in Non-secure state:
- SG executes as a NOP.
- BXNS, BLXNS, TTA and TTAT are undefined.
- The stack limit registers (MSPLIM, PSPLIM) do not exist.

**No MPU and privilege**
- There is no MPU. TT and TTT therefore return `0x000C0000` (no region, read and write
  permitted) in privileged code, and 0 in unprivileged code.
- CONTROL.nPRIV makes Thread mode unprivileged for MRS, MSR, CPS and TT, as the manual says.
  Memory accesses are not checked.

**Errors.** The rest of Thumb-2 (the Main Extension), IT and the 32-bit UDF stop the simulation
with an "Undefined instruction" error. Encodings the manual calls UNPREDICTABLE stop it with an
"Unpredictable instruction" error. Examples are MSR with a mask other than `10`, MRS of BASEPRI, and
SDIV with SP as an operand.

**Exceptions** follow ARMv8-M:
- Reset enters Thread mode.
- The frame is aligned to 8 bytes, recorded in the stacked RETPSR.SPREALIGN bit, and holds the
  Thumb bit and the interrupted exception number.
- An exception taken from the process stack stacks there and switches to the main stack.
- EXC_RETURN is `0xFFFFFFB0` from Handler mode, `0xFFFFFFB8` from Thread mode on the main stack
  and `0xFFFFFFBC` from Thread mode on the process stack. BX and POP {PC} in Handler mode accept
  only these values. Any other value, including ARMv6-M's `0xFFFFFFF9`, stops the simulation
  with "Invalid exception return".
- Entry and return clear the exclusive monitor.
- PC writes set EPSR.T as in the default build (see [Processor model](#processor-model)), except
  that an exception return ignores bit 0 of the stacked return address (`BranchTo()` in the
  ARMv8-M pseudocode) instead of stopping the simulation.

**The watchdog and STREX.** The watchdog's rollback (see
[Simulator control registers](#simulator-control-registers)) restores the exclusive monitor with
the registers. A STREX that will be rolled back skips its memory write. Without this, an atomic
increment interrupted at its STREX would be applied twice: the first execution would write
memory, and the rerun after the handler would fail and retry.

### Cortex-M23 timing model
Cycle counts follow Arm DDI 0550D (Cortex-M23 r2p0 TRM), table 4-1, with zero wait states and no
single-cycle I/O port. The ARMv6-M instructions take the same cycles as on the Cortex-M0+ (the
default build), except LDM with the base register in its list:

| Instruction                                   | Cycles |
|-----------------------------------------------|-------:|
| LDM with the base register in the list        | 3+N    |
| MOVW, MOVT                                    | 3      |
| B.W, BL                                       | 3      |
| CBZ, CBNZ                                     | 2 taken, 1 not taken |
| SDIV, UDIV                                    | 37     |
| LDREX, STREX, LDAEX, STLEX (all sizes)        | 4      |
| LDA, STL (all sizes)                          | 3      |
| CLREX                                         | 1      |
| MRS, MSR, ISB, DMB, DSB, SG, TT               | 3      |

Notes:
- **Multiplier and divider.** Both are build options of the processor. thumbulator models the
  small ones: MULS takes 32 cycles (the fast multiplier takes 1), and SDIV and UDIV take 37.
  The TRM's "Configurable options" section gives the divider 21 (fast) or 37 (small) cycles,
  while its table 4-1 says 17 or 34; `TIMING_DIV` in `exmemwb.h` sets the value.
- **MOVW and MOVT** take 3 cycles in table 4-1, which is the value used.

Simulation is about 8% slower than the default build (about 146 instead of 159 million
instructions per second on ten UlSWaP benchmarks), because every instruction goes through
`v8mb_execute()`.

## Tests
`tests/` holds test programs. They are built with an `arm-none-eabi` toolchain and run on
`./sim_main`:

    make sim
    make -C tests check             # CROSS=<prefix> selects another toolchain

- `tests/sysreg_wdt.s` checks MRS, MSR, CPS and the barriers, and takes watchdog exceptions from
  Thread mode on both stacks.
- `tests/except_frame.s` checks exception entry and return: the frame's address and alignment,
  the stacked xPSR and return address, and a nested exception.
- `tests/pc_write.s` checks reads of the PC and the writes that keep EPSR.T set.
- `tests/reset.s` resets itself through `do_reset`, from Thread mode on the process stack and from
  the watchdog handler, and checks the reset state each time.

Each test prints `<name>: PASS`, or `<name>: FAIL <n>` with the number of the failed check (the
checks are listed at the top of each file) and exit status 1. `tests/faults.s` holds the PC writes
that must stop the simulator, one program per case: `make -C tests check` runs each one and checks
the error message and its address, printing `fault_<case>: PASS`. They all pass on the default and
the `CORTEX_M0=1` simulator. For a `make board` simulator, use
`make -C tests check RAM_START=0x20000000`.

The tests check ARMv6-M behavior. On a `CORTEX_M3=1` simulator they pass too, except
`sysreg_wdt` from check 46 on: it checks that unprivileged code reads MSP and PSP as zero, and the
ARMv7-M code has no privilege checks. A `CORTEX_M23=1` simulator passes `pc_write`, `reset` and
the fault cases except `fault_excret_pc`; `sysreg_wdt` and `except_frame` fail at their first
check of an EXC_RETURN value, and `fault_excret_pc` runs on, because ARMv8-M ignores bit 0 of the
stacked return address.
