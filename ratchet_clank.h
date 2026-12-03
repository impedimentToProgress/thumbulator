#ifndef RATCHET_CLANK_HEADER
#define RATCHET_CLANK_HEADER

// Ratchet and Clank (intermittent-computing research) instrumentation. RATCHET_CLANK is the
// master switch for everything in this file and in ratchet_clank.c: when it is 0,
// PRINT_CHECKPOINTS, MEM_COUNT_INST, PRINT_MEM_OPS and REPORT_IDEM_BREAKS are forced off whatever
// their settings below, and the per-instruction checkpoint tracking is not compiled in. Enable
// with `make sim RATCHET_CLANK=1`.
//
// Included at the end of sim_support.h. The RC_* hooks below are called from the memory access
// functions in sim_support.c, the main loop in sim_main.c and the program-exit path in exmemwb.c;
// each expands to nothing when its setting is off.
#ifndef RATCHET_CLANK
#define RATCHET_CLANK 0
#endif

// Macros for Ratchet (take effect only when RATCHET_CLANK is 1)
#define PRINT_CHECKPOINTS 0                 // Print checkpoint info
#define MEM_COUNT_INST 0                    // Track and report program loads, stores, and checkpoints
#define PRINT_MEM_OPS 1                     // Prints detailed info for each program-generated memory access (Clank)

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

// Clank idempotence analysis (REPORT_IDEM_BREAKS): reads and writes of RAM by the program
#if REPORT_IDEM_BREAKS
void rc_track_read(u32 address);
void rc_track_write(u32 address);
#define RC_TRACK_READ(address, falseRead)   do { if(!(falseRead)) rc_track_read(address); } while(0)
#define RC_TRACK_WRITE(address)             do { if((address) != IGNORE_ADDRESS) rc_track_write(address); } while(0)
#else
#define RC_TRACK_READ(address, falseRead)   do { (void)(falseRead); } while(0)
#define RC_TRACK_WRITE(address)             do { } while(0)
#endif

// One line on stdout per program load or store (PRINT_MEM_OPS)
#if PRINT_MEM_OPS
#define RC_PRINT_READ(address, value, falseRead) \
    do { if(!(falseRead)) printf("%llu\t%llu\tR\t%8.8X\t%d\n", (unsigned long long)cycleCount, \
                                 (unsigned long long)insnCount, (address), (value)); } while(0)
#define RC_PRINT_WRITE(address, oldValue, value) \
    printf("%llu\t%llu\tW\t%8.8X\t%d\t%d\n", (unsigned long long)cycleCount, \
           (unsigned long long)insnCount, (address), (oldValue), (value))
#else
#define RC_PRINT_READ(address, value, falseRead)  do { (void)(falseRead); } while(0)
#define RC_PRINT_WRITE(address, oldValue, value)  do { } while(0)
#endif

// Load, store and checkpoint counts, printed at program exit (MEM_COUNT_INST)
#if MEM_COUNT_INST
extern u32 store_count;
extern u32 load_count;
extern u32 cp_count;
#define RC_COUNT_LOAD()     (++load_count)
#define RC_COUNT_STORE()    (++store_count)
#define RC_REPORT_EXIT()    printf("Loads: %u\nStores: %u\nCheckpoints: %u\n", load_count, store_count, cp_count)
#else
#define RC_COUNT_LOAD()     do { } while(0)
#define RC_COUNT_STORE()    do { } while(0)
#define RC_REPORT_EXIT()    do { } while(0)
#endif

// Ratchet checkpoint tracking after every instruction: checkpoint and restore costs, and the
// hard-coded checkpoint addresses (see ratchet_clank.c)
#if RATCHET_CLANK
struct CPU;
void rc_after_instruction(const struct CPU *lastCPU);
#define RC_AFTER_INSTRUCTION(lastCPU)       rc_after_instruction(lastCPU)
#else
#define RC_AFTER_INSTRUCTION(lastCPU)       do { } while(0)
#endif

#endif
