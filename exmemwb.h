#ifndef EXWBMEM_HEADER
#define EXWBMEM_HEADER

#include "sim_support.h"
#include "except.h"

// ARMv8-M Baseline (`make sim CORTEX_M23=1`): the 32-bit instructions and CBZ/CBNZ of
// exmemwb_v8mb.c, the ARMv8-M exception model and Cortex-M23 timings
#ifndef ARMV8M_BASE
#define ARMV8M_BASE 0
#endif

// Cortex-M0 rather than Cortex-M0+ (`make sim CORTEX_M0=1`): instruction timings (see the timing
// model below) and the CONTROL register (see CONTROL_NPRIV)
#ifndef TIMING_CORTEX_M0
#define TIMING_CORTEX_M0 0
#endif
#if ARMV8M_BASE && TIMING_CORTEX_M0
#error "ARMV8M_BASE (Cortex-M23) and TIMING_CORTEX_M0 select different processors"
#endif

// ARMv7-M (Thumb-2) support, Cortex-M3 timing: `make sim CORTEX_M3=1`. Otherwise ARMv6-M.
#ifndef ARMV7M
#define ARMV7M 0
#endif
#if ARMV7M && TIMING_CORTEX_M0
#error "CORTEX_M3=1 and CORTEX_M0=1 select different processors; use one"
#endif
#if ARMV7M && ARMV8M_BASE
#error "CORTEX_M3=1 and CORTEX_M23=1 select different processors; use one"
#endif

#define ESPR_T (1 << 24)   // EPSR.T: the Thumb state (see the PC writes below)

struct CPU {
    u32 gpr[16];    // General-purpose register plus FP, SP, LR, and PC
    u32 apsr;       // Application program status reg: flags
    u32 ipsr;       // Interrupt program status reg: except number
    u32 espr;       // Execution program status reg: not SW readable. Only T (ESPR_T) exists.
    u32 primask;
    u32 control;
    u32 sp_main;
    u32 sp_process;
    u32 debug;
    u32 mode;
    u32 exceptmask; // Bit mask of pending exceptions
#if ARMV7M
    u32 itstate;    // EPSR.IT: base condition in [7:5], [4:0] the rest; 0 outside an IT block
    u32 basepri;
    u32 faultmask;
#endif
#if ARMV7M || ARMV8M_BASE
    // Local exclusive monitor (LDREX/STREX). It is CPU state so that the watchdog's rollback
    // of an instruction (sim_main.c) also restores it.
    u32 exclusiveTagged;
    u32 exclusiveAddress;
#endif
};

extern struct CPU cpu;

struct SYSTICK {
    u32 control;
    u32 reload;
    u32 value;
    u32 calib;
};

extern struct SYSTICK systick;

// Define bit fields of APSR
#define FLAG_N_INDEX 31
#define FLAG_Z_INDEX 30
#define FLAG_C_INDEX 29
#define FLAG_V_INDEX 28
#define FLAG_N_MASK (1 << FLAG_N_INDEX)
#define FLAG_Z_MASK (1 << FLAG_Z_INDEX)
#define FLAG_C_MASK (1 << FLAG_C_INDEX)
#define FLAG_V_MASK (1 << FLAG_V_INDEX)
#define FLAG_Q_INDEX 27     // Saturation flag, ARMv7-M only (SSAT, USAT, MSR)
#define FLAG_Q_MASK (1 << FLAG_Q_INDEX)

// GPR setters and getters
#if HOOK_GPR_ACCESSES
    u32 cpu_get_gpr(u32 gpr);
    void cpu_set_gpr(u32 gpr, u32 value);
#else
    #define cpu_get_gpr(x) cpu.gpr[x]
    #define cpu_set_gpr(x, y) cpu.gpr[x] = y
#endif

// GPRs with special functions
#define GPR_SP 13
#define GPR_LR 14
#define GPR_PC 15
#define cpu_get_sp() cpu_get_gpr(GPR_SP)
#define cpu_set_sp(x) (cpu_set_gpr(GPR_SP, (x)))
#define cpu_get_lr() cpu_get_gpr(GPR_LR)
#define cpu_set_lr(x) cpu_set_gpr(GPR_LR, (x))
// The PC register holds the address of the executing instruction + 4, which is what an instruction
// that reads the PC sees. Its bit 0 is always 0 (cpu_set_pc() clears it, as BranchTo() does): the
// Thumb state is EPSR.T, in cpu.espr.
#define cpu_get_pc() cpu_get_gpr(GPR_PC)
#define cpu_set_pc(x) cpu_set_gpr(GPR_PC, (x) & ~0x1)

// Get, set, and compute the CPU flags
#define cpu_get_flag_z() ((cpu.apsr & FLAG_Z_MASK) >> FLAG_Z_INDEX)
#define cpu_get_flag_n() ((cpu.apsr & FLAG_N_MASK) >> FLAG_N_INDEX)
#define cpu_get_flag_c() ((cpu.apsr & FLAG_C_MASK) >> FLAG_C_INDEX)
#define cpu_get_flag_v() ((cpu.apsr & FLAG_V_MASK) >> FLAG_V_INDEX)
#define cpu_set_flag_z(x) cpu.apsr = ((((x) & 0x1) << FLAG_Z_INDEX) | (cpu.apsr & ~FLAG_Z_MASK))
#define cpu_set_flag_n(x) cpu.apsr = ((((x) & 0x1) << FLAG_N_INDEX) | (cpu.apsr & ~FLAG_N_MASK))
#define cpu_set_flag_c(x) cpu.apsr = ((((x) & 0x1) << FLAG_C_INDEX) | (cpu.apsr & ~FLAG_C_MASK))
#define cpu_set_flag_v(x) cpu.apsr = ((((x) & 0x1) << FLAG_V_INDEX) | (cpu.apsr & ~FLAG_V_MASK))

#define do_zflag(x) cpu_set_flag_z(((x) == 0) ? 1 : 0)
#define do_nflag(x) cpu_set_flag_n((x) >> 31)
#define do_vflag(a, b, r) cpu_set_flag_v((((a) >> 31) & ((b) >> 31) & ~((r) >> 31)) | (~((a) >> 31) & ~((b) >> 31) & ((r) >> 31)))
void do_cflag(u32 a, u32 b, u32 carry);
#define cpu_get_apsr()  (cpu.apsr)
#define cpu_set_apsr(x) cpu.apsr = (x)

// Other SPR
#define CPU_MODE_HANDLER    0
#define CPU_MODE_THREAD     1
#define cpu_mode_is_handler()       (cpu.mode == 0x0)
#define cpu_mode_is_thread()        (cpu.mode == 0x1)
#define cpu_mode_handler()          cpu.mode = (0x0)
#define cpu_mode_thread()           cpu.mode = (0x1)
#define cpu_get_ipsr()              (cpu.ipsr)
#if ARMV7M || ARMV8M_BASE
#define cpu_set_ipsr(x)             cpu.ipsr = ((x) & 0x1FF)  // IPSR<8:0>: exception number
#else
#define cpu_set_ipsr(x)             cpu.ipsr = ((x) & 0x3F)   // IPSR<5:0>: exception number
#endif

// CONTROL register. SPSEL selects the process stack in Thread mode (Handler mode always uses the
// main stack). nPRIV makes Thread mode unprivileged; it exists on the Cortex-M0+, whose
// unprivileged/privileged support is a configuration option (modeled as present), but not on the
// Cortex-M0, where the bit is reserved and reads as zero (CONTROL_NPRIV 0 with TIMING_CORTEX_M0).
// gpr[13] is the active stack pointer; sp_main or sp_process holds the inactive one.
#define CONTROL_SPSEL       0x2
#if TIMING_CORTEX_M0
#define CONTROL_NPRIV       0x0
#else
#define CONTROL_NPRIV       0x1
#endif
#define CPU_STACK_MAIN      0
#define CPU_STACK_PROCESS   1
#define cpu_stack_is_main()         ((cpu.control & CONTROL_SPSEL) == 0x0)
#define cpu_stack_is_process()      (!cpu_stack_is_main())
#define cpu_stack_use_main()        cpu.control = (cpu.control & ~CONTROL_SPSEL)
#define cpu_stack_use_process()     cpu.control = (cpu.control | CONTROL_SPSEL)
// CurrentModeIsPrivileged(): Handler mode, or Thread mode with CONTROL.nPRIV clear
#define cpu_is_privileged()         (cpu_mode_is_handler() || (cpu.control & CONTROL_NPRIV) == 0x0)
#define cpu_get_except()            (cpu.exceptmask)
#define cpu_set_except(x)           cpu.exceptmask |= (1 << x)
#define cpu_clear_except(x)         cpu.exceptmask &= ~(1 << x)

// Sign extension
#define zeroExtend32(x) (x)
#define signExtend32(x, n) (((((x) >> ((n)-1)) & 0x1) != 0) ? (~((unsigned int)0) << (n)) | (x) : (x))

// Writes to the PC (ARMv6-M ARM pseudocode). B, B<cond> and BL branch with cpu_set_pc(), as
// BranchWritePC() does: bit 0 of the target is ignored.
// ALUWritePC(): ADD PC and MOV PC. On ARMv6-M this is BranchWritePC(): bit 0 is ignored.
#define alu_write_pc(x) do{takenBranch = 1; cpu_set_pc(x);} while(0)
// BXWritePC() (BX, and POP {..., PC} through LoadWritePC()) and BLXWritePC() (BLX): bit 0 of the
// target sets EPSR.T. If it is 0, the next instruction faults (simFetchInsn()). In Handler mode,
// bx_write_pc() of an EXC_RETURN value returns from the exception instead: 0xFxxxxxxx on ARMv6-M,
// 0xFFxxxxxx on ARMv8-M (IsReturn()).
void bx_write_pc(u32 address);
void blx_write_pc(u32 address);
#if ARMV8M_BASE
#define is_exc_return(x) (((x) >> 24) == 0xFF)
#else
#define is_exc_return(x) (((x) >> 28) == 0xF)
#endif

void exwbmem(const u16 pInsn);

// Size in bytes of the instruction whose first halfword is x: hw1[15:11] of a 32-bit instruction
// is 0b11101, 0b11110 or 0b11111 (ARMv6-M ARM A5.1; the same in ARMv7-M and ARMv8-M)
#define insn_size(x) (((x) >= 0xE800) ? 4 : 2)

#if ARMV7M
u32 v7m_execute(const u16 hw1);     // Executes one instruction (16- or 32-bit), handling IT blocks
void v7m_clear_exclusive(void);     // Clears the local exclusive monitor (exception entry and return)
#endif
#if ARMV8M_BASE
u32 v8mb_execute(const u16 hw1);    // Executes one instruction (exmemwb_v8mb.c)
void v8mb_clear_exclusive(void);    // Clears the local exclusive monitor
#endif

// Timing model
// Cycle counts follow the Cortex-M0+ (ARM DDI 0484B, table 3-1) by default.
// Build with TIMING_CORTEX_M0 (`make sim CORTEX_M0=1`) for the Cortex-M0
// (ARM DDI 0432C, table 3-1), whose longer pipeline makes every instruction
// that writes the PC one cycle slower. MRS, MSR and the barriers are also one
// cycle slower on the Cortex-M0. All other cycle counts are the same.
//
// ARMv7-M builds use Cortex-M3 r2p0 timings (Arm DDI 0337H, table 3.1 and section
// "Load/store timings"); see exmemwb_v7m.c for loads, stores, multiplies and divides.
#if ARMV7M
#define TIMING_M3_P         2   // Pipeline refill P after a branch: 1 to 3 in the TRM
#define TIMING_M3_P_LOAD    3   // Refill after a load to the PC: "three cycles for the pipeline reload"
#define TIMING_BRANCH       (1 + TIMING_M3_P)   // B, B<cond> taken, BX, BLX
#define TIMING_BRANCH_LINK  (1 + TIMING_M3_P)   // BL
#define TIMING_PC_UPDATE    (1 + TIMING_M3_P)   // MOV PC / ADD PC
#define TIMING_POP_PC       TIMING_M3_P_LOAD    // Added to 1+N for POP {..., PC}
#define TIMING_MULS         1                   // Single-cycle multiplier
#define TIMING_WFX          1                   // WFE, WFI: 1 + W, no waiting modelled
#define TIMING_SYSTEM       1   // MRS, MSR, DMB, DSB (exmemwb_v7m.c times these itself; ISB is 1 + P)
#elif TIMING_CORTEX_M0
#define TIMING_BRANCH       3   // B, B<cond> taken, BX, BLX
#define TIMING_BRANCH_LINK  4   // BL
#define TIMING_PC_UPDATE    3   // MOV PC / ADD PC; added to 1+N for POP {..., PC}
#define TIMING_POP_PC       TIMING_PC_UPDATE
#define TIMING_MULS         32  // Small multiplier
#define TIMING_WFX          2   // WFE, WFI
#define TIMING_SYSTEM       4   // MRS, MSR, DSB, DMB, ISB
#else
#define TIMING_BRANCH       2   // B, B<cond> taken, BX, BLX
#define TIMING_BRANCH_LINK  3   // BL
#define TIMING_PC_UPDATE    2   // MOV PC / ADD PC; added to 1+N for POP {..., PC}
#define TIMING_POP_PC       TIMING_PC_UPDATE
#define TIMING_MULS         32  // Small multiplier
#define TIMING_WFX          2   // WFE, WFI
#define TIMING_SYSTEM       3   // MRS, MSR, DSB, DMB, ISB
#endif
#define TIMING_MEM          2   // Single loads and stores (no single-cycle I/O port)

// The Cortex-M23 (ARMV8M_BASE; Arm DDI 0550D, table 4-1) has the Cortex-M0+ cycle counts above for
// the ARMv6-M instructions, except that an LDM whose register list includes the base register (no
// write-back) takes 3 + N instead of 1 + N. Its divider is a build option of the processor: the TRM
// gives 21 (fast) or 37 (small) cycles in "Configurable options" and 17 or 34 in table 4-1.
// thumbulator charges MULS the small multiplier's 32 cycles, so SDIV/UDIV get the small divider's 37.
#if ARMV8M_BASE
#define TIMING_LDM_BASE_IN_LIST 2   // Added to 1+N for LDM with the base register in the list
#define TIMING_DIV          37  // SDIV, UDIV
#else
#define TIMING_LDM_BASE_IN_LIST 0
#endif

#endif
