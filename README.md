# thumbulator
Cycle-accurate ARMv6-M simulator

thumbulator runs a raw ARMv6-M (Thumb) flash image and counts the cycles it takes, using the
instruction timings of the Cortex-M0+ (or, optionally, the Cortex-M0). It has a GDB remote stub
for debugging, and hooks for intermittent-computing research: memory-access tracing, simulated
power-failure resets, a cycle-driven watchdog, and checkpoint cost accounting.

> **Note:** the default settings in `sim_support.h` are tuned for that research, not for general
> use. Out of the box the simulator **discards the program's output** and **logs every memory
> access to stdout**. To run ordinary programs, see [Seeing program output](#seeing-program-output).

## Building
Requirements: a C99 compiler (`gcc`), `make`, and the OpenSSL development libraries. The link
step always passes `-lssl -lcrypto`, although nothing uses them in a default build (see `MD5`
below). On Debian/Ubuntu:

    sudo apt install build-essential libssl-dev

Then:

    make sim        # builds ./sim_main
    make clean      # removes ./sim_main and object files

`make sim` always rebuilds every file, so you can switch options without `make clean`. The build
prints a few dozen compiler warnings; they are expected.

### Build options
Pass these on the `make` command line; they can be combined, for example
`make sim CORTEX_M0=1 STRICT_ALIGN=1`.

| Option           | Effect                                                                        |
|------------------|-------------------------------------------------------------------------------|
| `CORTEX_M0=1`    | Cortex-M0 instruction timings instead of Cortex-M0+ ([Timing model](#timing-model)) |
| `STRICT_ALIGN=1` | Stop on unaligned word/halfword accesses ([Strict alignment](#strict-alignment)) |
| `GDB_PORT=<port>`| TCP port for the GDB server (default 10583; see [Debugging with GDB](#debugging-with-gdb)) |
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
  reset vector must be a Thumb address (bit 0 set).
- **Memory:** RAM starts zeroed. Nothing is loaded into RAM, so startup code must copy any
  initialized data (`.data`) from flash itself.
- **Output:** each store to `0xE0000000` prints the low byte of the stored value to stdout. This
  only happens in builds with `DISABLE_PROGRAM_PRINTING 0` (the default is 1).
- **Exit:** the program ends the simulation with `svc 1` (encoding `0xDF01`). The simulator then
  prints the totals to stdout and exits with status 0:

      Program exit after
      	197 ticks
      	124 instructions

  "Ticks" are cycles. Any other `svc` is an error.
- **Errors:** an invalid memory access, undefined instruction or failed check prints a message to
  stderr and exits with status 1.
- **stderr** also gets a short banner at startup (file name, flash and RAM ranges).

### Seeing program output
With the default settings, a program's output never appears and stdout is flooded with
memory-access records. To use thumbulator as an ordinary simulator, set these in `sim_support.h`
and rebuild:

```c
#define DISABLE_PROGRAM_PRINTING 0      // print what the program writes to 0xE0000000
#define PRINT_MEM_OPS 0                 // stop logging every load and store to stdout
```

If your stack sits in the first 64 KB of RAM (below `0x40010000`, for example with a linker
script that uses a small RAM region), also set `HOOK_GPR_ACCESSES 0`. Otherwise every function
call prints a "SP crosses heap" warning.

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

With program output enabled, stdout shows:

    Hello from thumbulator
    Program exit after
    	197 ticks
    	124 instructions

### Debugging with GDB
`./sim_main -g program.bin` starts a GDB remote server and waits for a connection before running
the first instruction. Connect with an ARM-capable GDB:

    arm-none-eabi-gdb hello.elf          # or gdb-multiarch
    (gdb) target remote localhost:10583

- **Port:** the server listens on TCP port **10583** (`RSP_PORT` in `rsp-server.h`) on all
  interfaces, with no authentication, and prints `Listening for RSP on port 10583`. To run several
  simulators under GDB at once, build each with its own port: `make sim GDB_PORT=<port>`. If the
  port is already in use, the simulator prints an error and exits with status 1.
- **Supported:** register and memory reads and writes (including the
  [control registers](#simulator-control-registers)), single-step, continue, software breakpoints
  and write watchpoints. Hardware breakpoints and read/access watchpoints are not supported.
- **Exit and errors:** with `-g`, program exit and simulator errors return control to GDB instead
  of exiting.
- **Power failures:** a write watchpoint on `0x80000010` stops the simulator once
  `cyclesSinceReset` reaches `resetAfterCycles`. A GDB script can use this to simulate a power
  failure by writing `do_reset`.

## Memory map
| Address range               | Contents                                                          |
|-----------------------------|-------------------------------------------------------------------|
| `0x00000000`–`0x007FFFFF`   | Flash, 8 MB. Holds the program image; also writable by the program. |
| `0x40000000`–`0x407FFFFF`   | RAM, 8 MB. Zeroed at start. `0x20000000`–`0x207FFFFF` with `make board`. |
| `0x80000000`–`0x80000043`   | Simulator control registers (below)                               |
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
| `0x18`        | `addrOfCP`          | Address of the checkpoint routine; reaching it clears `cyclesSinceCP` |
| `0x1C`        | `addrOfRestoreCP`   | Address of the restore routine; reaching it adds `cyclesSinceCP` to `wastedCycles` |
| `0x20`        | `resetAfterCycles`  | Threshold for the power-failure watchpoint                 |
| `0x24`        | `do_reset`          | Write non-zero to reset the CPU, as a power failure would. RAM and flash keep their contents. |
| `0x28`        | `PRINT_STATE_DIFF`  | Non-zero: print changed registers after every instruction (stderr) |
| `0x2C`        | `wdt_seed`          | Non-zero: raise exception 16 (IRQ 0, vector at `0x40`) every `wdt_seed` cycles |
| `0x30`        | `wdt_val`           | Watchdog cycle counter                                     |
| `0x34`–`0x40` | `md5[0..3]`         | MD5 command and result (see `MD5`; currently unusable)     |

## Compile-time parameters
Apart from the build options, these are plain `#define`s: edit the file and rebuild. Only
`RAM_START`, `STRICT_ALIGNMENT`, `TIMING_CORTEX_M0` and `RSP_PORT` can also be set with `-D`
(the build options and `make board` do this for you).

### `sim_support.h`
**Memory map**

| Parameter                        | Default        | Meaning                                         |
|----------------------------------|----------------|-------------------------------------------------|
| `RAM_START`                      | `0x40000000`   | Base of RAM (`make board`: `0x20000000`)        |
| `RAM_SIZE`, `RAM_ADDRESS_MASK`   | 8 MB           | RAM size; the mask must match (`23` is log2 of the size) |
| `FLASH_START`                    | `0x0`          | Base of flash                                   |
| `FLASH_SIZE`, `FLASH_ADDRESS_MASK` | 8 MB         | Flash size and matching mask                    |
| `CPU_FREQ`                       | `24000000`     | Only sets the SysTick CALIB value (`CPU_FREQ/100`) |
| `MEMMAPIO_START`, `MEMMAPIO_SIZE`| `0x80000000`, 76 bytes | Control-register window                 |
| `WATCHPOINT_ADDR`                | `0x80000010`   | Address of the power-failure watchpoint         |

**Program output**

| Parameter                  | Default | Meaning                                                  |
|----------------------------|---------|----------------------------------------------------------|
| `DISABLE_PROGRAM_PRINTING` | `1`     | `1` discards stores to `0xE0000000`; `0` prints them to stdout |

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

**Checks**

| Parameter                | Default | Meaning                                                      |
|--------------------------|---------|--------------------------------------------------------------|
| `STRICT_ALIGNMENT`       | `0`     | Stop on unaligned word/halfword accesses (`make sim STRICT_ALIGN=1`) |
| `MEM_CHECKS`             | `0`     | Older, partial check: unaligned word accesses at the memory interface only |
| `VERIFY_BRANCHES_TAGGED` | `1`     | Error if the PC changes without the instruction marking a branch |
| `THUMB_CHECK`            | `1`     | Error if the PC leaves Thumb state                           |
| `HOOK_GPR_ACCESSES`      | `1`     | Warn "SP crosses heap" whenever LR is written (every BL/BLX call) while SP is below `RAM_START + 0x10000`. The check is `report_sp()` in `sim_support.c`, installed for LR (index 14) in the `gprWriteHooks` table there. |

**Intermittent-computing research** (Ratchet, Clank)

| Parameter            | Default      | Meaning                                                     |
|----------------------|--------------|-------------------------------------------------------------|
| `PRINT_MEM_OPS`      | `1`          | Log each program load and store to stdout: `cycle insn R addr value` or `cycle insn W addr old new` (values in decimal) |
| `MEM_COUNT_INST`     | `0`          | Count loads, stores and checkpoints; print the totals at exit |
| `PRINT_CHECKPOINTS`  | `0`          | Print a line (stderr) each time a checkpoint address is reached |
| `REPORT_IDEM_BREAKS` | `0`          | Clank idempotence analysis: CSV of read/write conflicts at each checkpoint (stderr) |
| `IGNORE_ADDRESS`     | `0x40000000` | Address excluded from the idempotence analysis (absolute: does not follow `RAM_START`) |

The checkpoint addresses used by `PRINT_CHECKPOINTS`, `MEM_COUNT_INST` and `REPORT_IDEM_BREAKS`
are hard-coded in `sim_main.c`, in the `switch (cp_addr)` in `main()`: `0xD8`, `0xF0`, `0x102`,
`0x116`, `0x12A`, `0x13E`, `0x152`, `0x168`, `0x180` and `0x19C`. They belong to one particular
program build, so change them for yours.

### `exmemwb.h`
| Parameter            | Default | Meaning                                                      |
|----------------------|---------|--------------------------------------------------------------|
| `TIMING_CORTEX_M0`   | `0`     | Select Cortex-M0 timings (`make sim CORTEX_M0=1`)            |
| `TIMING_BRANCH`      | 2 (M0: 3) | B, taken B\<cond\>, BX, BLX                                |
| `TIMING_BRANCH_LINK` | 3 (M0: 4) | BL                                                         |
| `TIMING_PC_UPDATE`   | 2 (M0: 3) | MOV/ADD PC; added to 1+N for POP {..., PC}                 |
| `TIMING_MEM`         | 2       | Single loads and stores                                      |

Every other instruction's cycle count is the return value of its handler in `exmemwb_*.c`, for
example `muls()` in `exmemwb_arith.c` returns 32.

### Other files
| Parameter      | Location                       | Meaning                                         |
|----------------|--------------------------------|-------------------------------------------------|
| `MD5`          | `sim_support.c` (undefined)    | Lets a debugger request an MD5 of RAM and flash through `md5[0]`. It currently does not compile when defined: the macro name clashes with OpenSSL's `MD5()` function. |
| `RSP_PORT`     | `rsp-server.h`                 | GDB server port, default 10583 (`make sim GDB_PORT=<port>`). Must be 1–65535; the build fails otherwise. |

## Timing model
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
