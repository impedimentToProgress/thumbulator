#ifndef SIMSUPPORT_HEADER
#define SIMSUPPORT_HEADER

#include <stdio.h>

// Base of RAM. `make board` builds with RAM_START=0x20000000, the usual Cortex-M SRAM base.
#ifndef RAM_START
#define RAM_START           0x40000000
#endif
#define RAM_SIZE           (1 << 23) // 8 MB
#define RAM_ADDRESS_MASK    (RAM_SIZE - 1)      // RAM_SIZE must be a power of two
#define FLASH_START         0x0
#define FLASH_SIZE          (1 << 23) // 8 MB
#define FLASH_ADDRESS_MASK  (FLASH_SIZE - 1)    // FLASH_SIZE must be a power of two
#define CPU_FREQ            24000000
#define MEMMAPIO_START      0x80000000
#define MEMMAPIO_SIZE       (4*18)   // 18 control registers (see mmio[] in sim_support.c)
#define WATCHPOINT_ADDR     0x80000010

typedef __uint32_t u32;
typedef __uint64_t u64;
typedef __int32_t i32;
typedef __int64_t i64;
typedef __uint8_t u8;
typedef __uint16_t u16;
typedef char bool;

// Core CPU compenents
extern u32 ram[RAM_SIZE >> 2];
extern u32 flash[FLASH_SIZE >> 2];
extern bool takenBranch;    // Informs fetch that previous instruction caused a control flow change
extern void sim_exit(int);  // All sim ends lead through here
void cpu_reset(void);           // Resets the CPU according to the specification
char simLoadInsn(u32 address, u16 *value);  // All memory accesses one simulation starts should be through these interfaces
char simFetchInsn(u32 address, u16 *value); // The CPU's instruction fetch: simLoadInsn(), but stops if EPSR.T is clear
char simLoadData(u32 address, u32 *value);
char simLoadData_internal(u32 address, u32 *value, u32 falseRead); // falseRead says whether this is a read due to anything other than the program
char simStoreData(u32 address, u32 value);

// Controls whether the program output prints to the simulator's console or is not printed at all
#define DISABLE_PROGRAM_PRINTING 0

// Simulator debugging
#define PRINT_INST 0                                    // diss_printf(): disassembly printing?
#define PRINT_ALL_STATE 0                               // Print all registers after each instruction? Used for comparing to original Thumbulator.
#define PRINT_STATE_DIFF_INIT (0 & (PRINT_ALL_STATE))   // Print changed registers after each instruction?
#define PRINT_STORES_WITH_STATE (0 & (PRINT_ALL_STATE)) // Print memory written with state updates?
#define PRINT_ALL_MEM 0                                 // Print all memory accesses?
#define PRINT_FLASH_WRITES 0                            // Print all writes to flash?
#define PRINT_RAM_WRITES 0                              // Print all writes to ram?

// Simulator correctness checks: tradeoff speed for safety
#define MEM_CHECKS 0                                    // Check memory access alignment

// ARMv6-M has no unaligned access support: every word access must be 4-byte
// aligned and every halfword access 2-byte aligned, or the core takes a
// HardFault. With STRICT_ALIGNMENT the simulator reports any such access and
// stops; without it, an unaligned access silently uses the aligned-down
// address. Enable with `make sim STRICT_ALIGN=1`.
#ifndef STRICT_ALIGNMENT
#define STRICT_ALIGNMENT 0
#endif

#define VERIFY_BRANCHES_TAGGED 0                        // Make sure that all control flow changes come from known paths

#define diff_printf(format, ...) do{ fprintf(stderr, "%08X:\t", cpu_get_pc() - 0x4); fprintf(stderr, format, __VA_ARGS__); } while(0)
#define diss_printf(format, ...) do{ if (PRINT_INST) { fprintf(stderr, "%08X:\t", cpu_get_pc() - 0x4); fprintf(stderr, format, __VA_ARGS__); } } while(0)

// Hooks to run code every time a GPR is accessed
#define HOOK_GPR_ACCESSES 0         // Currently set to see if stack crosses heap

// Ratchet and Clank (intermittent-computing research) instrumentation. RATCHET_CLANK is the
// master switch for this section and for the per-instruction checkpoint tracking in sim_main.c:
// when it is 0, PRINT_CHECKPOINTS, MEM_COUNT_INST, PRINT_MEM_OPS and REPORT_IDEM_BREAKS are
// forced off whatever their settings below. Enable with `make sim RATCHET_CLANK=1`.
#ifndef RATCHET_CLANK
#define RATCHET_CLANK 0
#endif

// Macros for Ratchet (take effect only when RATCHET_CLANK is 1)
#define PRINT_CHECKPOINTS 0                 // Print checkpoint info
#define MEM_COUNT_INST 0                    // Track and report program loads, stores, and checkpoints
#define PRINT_MEM_OPS 1                     // Prints detailed info for each program-generated memory access (Clank)
#define INCREMENT_CYCLES(x) {\
  cycleCount += x;           \
  cyclesSinceReset += x;     \
  cyclesSinceCP += x;        \
  if(wdt_seed != 0) {        \
    wdt_val +=x;             \
    if(wdt_val >= wdt_seed) {\
      wdt_val = 0;           \
      cpu_set_except(16);    \
    }                        \
  }                          \
}

// Macros for Clank (take effect only when RATCHET_CLANK is 1)
#define REPORT_IDEM_BREAKS 0
#define IGNORE_ADDRESS 0x40000000

// RATCHET_CLANK dominates the individual Ratchet and Clank settings above
#if !RATCHET_CLANK
  #undef PRINT_CHECKPOINTS
  #define PRINT_CHECKPOINTS 0
  #undef MEM_COUNT_INST
  #define MEM_COUNT_INST 0
  #undef PRINT_MEM_OPS
  #define PRINT_MEM_OPS 0
  #undef REPORT_IDEM_BREAKS
  #define REPORT_IDEM_BREAKS 0
#endif
void reportAndReset(char pNumRegsPushed);   // Reports on status of current idempotent section, then clears buffers
struct ADDRESS_LIST {
    u32 address;
    struct ADDRESS_LIST *next;
};
typedef struct ADDRESS_LIST ADDRESS_LIST;


extern u64 cycleCount;
extern u64 insnCount;
extern u32 cyclesSinceReset;
extern u32 resetAfterCycles;
extern u64 wastedCycles;
extern u32 cyclesSinceCP;
extern u32 addrOfCP;
extern u32 addrOfRestoreCP;
extern u32 do_reset;
extern u32 wdt_val;
extern u32 wdt_seed;
extern u32 PRINT_STATE_DIFF;
#if MEM_COUNT_INST
  extern u32 store_count;
  extern u32 load_count;
  extern u32 cp_count;
#endif
#if HOOK_GPR_ACCESSES
    void do_nothing(void);
    void report_sp(void);
    extern void (* gprReadHooks[16])(void);
    extern void (* gprWriteHooks[16])(void);
#endif
char simValidMem(u32 address); // Interface for rsp (GDB) server
char simDebugRead(u32 address, unsigned char *value);
char simDebugWrite(u32 address, unsigned char value);


//struct MEMMAPIO {
//  u32 *cycleCountLSB;
//  u32 *cycleCountMSB;
//  u32 *cyclesSince;
//  u32 *resetAfter;
//
//  u32 *do_reset;
//  u32 *do_logging;
//};
//typedef struct MEMMAPIO MEMMAPIO;

#endif
