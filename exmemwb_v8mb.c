// ARMv8-M Baseline support: CBZ/CBNZ and the 32-bit instructions the Baseline adds to ARMv6-M,
// the local exclusive monitor, and Cortex-M23 timings. Built with `make sim CORTEX_M23=1`.
//
// Encodings and behavior follow the Armv8-M Architecture Reference Manual (Arm DDI 0553B.z) for
// a PE without the Main Extension and without the Security Extension (a Cortex-M23 built without
// TrustZone). Such a PE is always in Non-secure state:
//  - SG executes as a NOP; BXNS, BLXNS, TTA and TTAT are UNDEFINED.
//  - MSPLIM, PSPLIM, BASEPRI and FAULTMASK do not exist: MRS and MSR of them are UNPREDICTABLE.
//  - There is no MPU, so TT and TTT report no MPU region and read/write access for privileged
//    code, and nothing (0) for unprivileged code.
// Privilege (CONTROL.nPRIV in Thread mode) applies to MRS, MSR, CPS and TT as the manual says;
// memory accesses are not checked. Main Extension instructions (the rest of Thumb-2) are
// UNDEFINED. UNDEFINED and UNPREDICTABLE instructions stop the simulation with an error.
//
// Cycle counts are those of the Cortex-M23 (Arm DDI 0550D, table 4-1) with zero wait states and
// no single-cycle I/O port:
//  - MOVW, MOVT: 3; B.W, BL: 3; CBZ, CBNZ: 2 taken, 1 not taken; SDIV, UDIV: TIMING_DIV
//  - LDREX(B/H), STREX(B/H), LDAEX(B/H), STLEX(B/H): 4; LDA(B/H), STL(B/H): 3; CLREX: 1
//  - MRS, MSR, ISB, DMB, DSB (and SSBB, PSSBB, which are DSB encodings): 3; SG, TT: 3
// The ARMv6-M instructions keep the counts in exmemwb.h.

#include <stdlib.h>
#include "exmemwb.h"
#include "decode.h"
#include "except.h"

#if ARMV8M_BASE

extern u32 (* executeJumpTable[64])(void);      // ARMv6-M 16-bit execute stage (exmemwb.c)
u32 cps(void);                                  // exmemwb_misc.c

#define TIMING_MOVW_MOVT    3
#define TIMING_BRANCH_W     3   // B.W
#define TIMING_EXCLUSIVE    4   // LDREX, STREX, LDAEX, STLEX (all sizes)
#define TIMING_ACQ_REL      3   // LDA, STL (all sizes)
#define TIMING_CLREX        1
// TIMING_SYSTEM (exmemwb.h, 3 on the Cortex-M0+ and the Cortex-M23): MRS, MSR, ISB, DMB, DSB, SG, TT

#define BIT(x, n)       (((x) >> (n)) & 0x1)
#define BITS(x, hi, lo) (((x) >> (lo)) & ((1u << ((hi) - (lo) + 1)) - 1))

void v8mb_clear_exclusive(void)
{
    cpu.exclusiveTagged = 0;
}

///--- Errors --------------------------------------------------------------///

static u32 v8mb_stop(const char *what, u32 encoding)
{
    if(encoding > 0xFFFF)   // 32-bit: hw1 << 16 | hw2
        fprintf(stderr, "Error: %s instruction 0x%04X %04X at 0x%08X\n", what,
                encoding >> 16, encoding & 0xFFFF, cpu_get_pc() - 0x4);
    else
        fprintf(stderr, "Error: %s instruction 0x%04X at 0x%08X\n", what, encoding, cpu_get_pc() - 0x4);
    sim_exit(1);
    return 0;
}
#define UNDEFINED(e)        v8mb_stop("Undefined", (e))
#define UNPREDICTABLE(e)    v8mb_stop("Unpredictable", (e))

///--- Helpers ---------------------------------------------------------------///

// CurrentModeIsPrivileged(): Handler mode, or Thread mode with CONTROL.nPRIV clear
static int privileged(void)
{
    return cpu_mode_is_handler() || !(cpu.control & 0x1);
}

static int using_process_stack(void)
{
    return cpu_mode_is_thread() && (cpu.control & 0x2);
}

// B.W, BL, CBZ, CBNZ: the target is PC-relative, so its bit 0 is already 0
static void branch_write_pc(u32 address)
{
    cpu_set_pc(address);
    takenBranch = 1;
}

// The watchdog exception rolls the CPU back to before the instruction that raised it, but not
// memory (sim_main.c). The rolled-back instruction runs again after the handler, so a store must
// not depend on state that the handler changes: a STREX that succeeded would then fail, because
// exception entry clears the exclusive monitor, after its data was already written. Such a store
// skips its memory write when this instruction will be rolled back.
static int will_roll_back(u32 ticks)
{
    return cpu_get_except() != 0 || (wdt_seed != 0 && wdt_val + ticks >= wdt_seed);
}

// Exclusive and acquire/release accesses must be aligned (an UNALIGNED fault, HardFault on a
// PE without the Main Extension)
static void check_alignment(u32 address, u32 size, const char *what)
{
    if(address & (size - 1))
    {
        fprintf(stderr, "Error: Unaligned %u-byte %s at 0x%8.8X, pc=0x%8.8X\n",
                size, what, address, cpu_get_pc() - 0x4);
        sim_exit(1);
    }
}

// Aligned byte, halfword or word access
static u32 mem_read(u32 address, u32 size)
{
    u32 word = 0;
    simLoadData(address & ~0x3, &word);
    if(size == 4)
        return word;
    word >>= (address & 0x3) * 8;
    return (size == 2) ? (word & 0xFFFF) : (word & 0xFF);
}

static void mem_write(u32 address, u32 size, u32 value)
{
    if(size != 4)
    {
        // Read-modify-write the word
        u32 shift = (address & 0x3) * 8;
        u32 mask = ((size == 2) ? 0xFFFFu : 0xFFu) << shift;
        u32 word = 0;
        simLoadData_internal(address & ~0x3, &word, 1);
        value = (word & ~mask) | ((value << shift) & mask);
        address &= ~0x3;
    }
    simStoreData(address, value);
    #if PRINT_STORES_WITH_STATE
        printf("write: %08X %08X\n", address, value);
    #endif
}

///--- 16-bit instructions ---------------------------------------------------///

// CBZ, CBNZ: 1011_o0i1_iiii_iRRR, branch forward by i:imm5:0 if Rn is (not) zero
static u32 cbz(const u16 hw1)
{
    u32 rn = hw1 & 0x7;
    u32 nonzero = BIT(hw1, 11);
    u32 imm32 = (BIT(hw1, 9) << 6) | (BITS(hw1, 7, 3) << 1);

    diss_printf("cb%sz r%u, #0x%X\n", nonzero ? "n" : "", rn, imm32);

    if((cpu_get_gpr(rn) != 0) != nonzero)
        return 1;
    branch_write_pc(cpu_get_pc() + imm32);
    return TIMING_BRANCH;
}

static u32 execute16(const u16 hw1)
{
    if((hw1 & 0xF500) == 0xB100)
        return cbz(hw1);

    // BXNS, BLXNS (BX, BLX with NS set) are UNDEFINED in Non-secure state. BX and BLX are the
    // ARMv6-M ones: bx_write_pc() recognizes ARMv8-M's EXC_RETURN values (is_exc_return()).
    if((hw1 & 0xFF04) == 0x4704)
        return UNDEFINED(hw1);

    // CPS: without the Main Extension only CPSIE i and CPSID i exist, and they do nothing in
    // unprivileged code
    if((hw1 & 0xFFE8) == 0xB660)
    {
        if(!(hw1 & 0x2) || (hw1 & 0x1))
            return UNPREDICTABLE(hw1);
        return privileged() ? cps() : 1;
    }

    return executeJumpTable[hw1 >> 10]();
}

///--- 32-bit: MOVW, MOVT, SDIV, UDIV --------------------------------------///

// MOVW (MOV (immediate) T3), MOVT: 1111_0i10_x100_imm4 0iii_dddd_iiii_iiii
static u32 t32_movw_movt(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 rd = BITS(hw2, 11, 8);
    u32 imm16 = (BITS(hw1, 3, 0) << 12) | (BIT(hw1, 10) << 11) | (BITS(hw2, 14, 12) << 8) | BITS(hw2, 7, 0);
    u32 top = BIT(hw1, 7);

    if((hw1 & 0xFB70) != 0xF240)
        return UNDEFINED(encoding);
    if(rd == GPR_SP || rd == GPR_PC)
        return UNPREDICTABLE(encoding);

    diss_printf("mov%s r%u, #0x%04X\n", top ? "t" : "w", rd, imm16);

    if(top)
        cpu_set_gpr(rd, (cpu_get_gpr(rd) & 0xFFFF) | (imm16 << 16));
    else
        cpu_set_gpr(rd, imm16);
    return TIMING_MOVW_MOVT;
}

// SDIV, UDIV: 1111_1011_1u01_nnnn (1111)_dddd_1111_mmmm. Division by zero gives 0 (there is no
// DIV_0_TRP without the Main Extension); SDIV rounds toward zero and 0x80000000 / -1 overflows
// to 0x80000000.
static u32 t32_divide(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 rn = BITS(hw1, 3, 0), rd = BITS(hw2, 11, 8), rm = BITS(hw2, 3, 0);
    u32 isUnsigned = BIT(hw1, 5);

    if(BITS(hw2, 15, 12) != 0xF)
        return UNPREDICTABLE(encoding);
    if(rd == GPR_SP || rd == GPR_PC || rn == GPR_SP || rn == GPR_PC || rm == GPR_SP || rm == GPR_PC)
        return UNPREDICTABLE(encoding);

    diss_printf("%cdiv r%u, r%u, r%u\n", isUnsigned ? 'u' : 's', rd, rn, rm);

    u32 n = cpu_get_gpr(rn), m = cpu_get_gpr(rm), result;
    if(m == 0)
        result = 0;
    else if(isUnsigned)
        result = n / m;
    else if(n == 0x80000000 && m == 0xFFFFFFFF)
        result = 0x80000000;
    else
        result = (u32)((i32)n / (i32)m);
    cpu_set_gpr(rd, result);
    return TIMING_DIV;
}

///--- 32-bit: exclusives, acquire/release, TT ------------------------------///

static u32 load_exclusive(u32 rt, u32 rn, u32 address, u32 size, u32 encoding)
{
    if(rt == GPR_SP || rt == GPR_PC || rn == GPR_PC)
        return UNPREDICTABLE(encoding);
    check_alignment(address, size, "load-exclusive");

    cpu.exclusiveTagged = 1;
    cpu.exclusiveAddress = address;
    cpu_set_gpr(rt, mem_read(address, size));
    return TIMING_EXCLUSIVE;
}

// The store succeeds (status 0 in Rd) only if the monitor still tags the address; either way the
// monitor is cleared
static u32 store_exclusive(u32 rd, u32 rt, u32 rn, u32 address, u32 size, u32 encoding)
{
    if(rd == GPR_SP || rd == GPR_PC || rt == GPR_SP || rt == GPR_PC || rn == GPR_PC || rd == rn || rd == rt)
        return UNPREDICTABLE(encoding);
    check_alignment(address, size, "store-exclusive");

    if(cpu.exclusiveTagged && cpu.exclusiveAddress == address)
    {
        if(!will_roll_back(TIMING_EXCLUSIVE))
            mem_write(address, size, cpu_get_gpr(rt));
        cpu_set_gpr(rd, 0);
    }
    else
        cpu_set_gpr(rd, 1);
    cpu.exclusiveTagged = 0;
    return TIMING_EXCLUSIVE;
}

// TT, TTT (TTA, TTAT need Secure state): 1110_1000_0100_nnnn 1111_dddd_AT00_0000.
// TTResp() without the Security Extension and without an MPU reports no region and the default
// memory map's permissions, read and write (R and RW, bits 18 and 19), but only to privileged code.
static u32 t32_tt(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 rn = BITS(hw1, 3, 0), rd = BITS(hw2, 11, 8);

    if(BIT(hw2, 7))
        return UNDEFINED(encoding);
    if(BITS(hw2, 5, 0) != 0 || rd == GPR_SP || rd == GPR_PC || rn == GPR_PC)
        return UNPREDICTABLE(encoding);

    diss_printf("tt%s r%u, r%u\n", BIT(hw2, 6) ? "t" : "", rd, rn);

    cpu_set_gpr(rd, privileged() ? 0x000C0000 : 0);
    return TIMING_SYSTEM;
}

// LDREX, STREX (word, imm8 << 2 offset) and TT: 1110_1000_010L_nnnn
static u32 t32_exclusive_word_tt(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 rn = BITS(hw1, 3, 0), rt = BITS(hw2, 15, 12);
    u32 address = cpu_get_gpr(rn) + (BITS(hw2, 7, 0) << 2);

    if(BIT(hw1, 4))
    {
        if(BITS(hw2, 11, 8) != 0xF)
            return UNPREDICTABLE(encoding);
        diss_printf("ldrex r%u, [r%u, #0x%X]\n", rt, rn, BITS(hw2, 7, 0) << 2);
        return load_exclusive(rt, rn, address, 4, encoding);
    }
    if(rt == 0xF)
        return t32_tt(hw1, hw2, encoding);
    diss_printf("strex r%u, r%u, [r%u, #0x%X]\n", BITS(hw2, 11, 8), rt, rn, BITS(hw2, 7, 0) << 2);
    return store_exclusive(BITS(hw2, 11, 8), rt, rn, address, 4, encoding);
}

// LDREXB/H, STREXB/H, LDA(B/H), STL(B/H), LDAEX(B/H), STLEX(B/H):
// 1110_1000_110L_nnnn tttt_(1111)_oooo_dddd. op[1:0] is the size (byte, halfword, word); op 01xx
// is LDREX/STREX, 10xx LDA/STL and 11xx LDAEX/STLEX. The store-exclusives' status register is
// in [3:0], which is (1111) for the others.
static u32 t32_exclusive_acq_rel(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 load = BIT(hw1, 4), rn = BITS(hw1, 3, 0), rt = BITS(hw2, 15, 12);
    u32 op = BITS(hw2, 7, 4), rd = BITS(hw2, 3, 0);
    u32 size = 1u << (op & 0x3);
    u32 address = cpu_get_gpr(rn);

    if(op != 0x4 && op != 0x5 && op != 0x8 && op != 0x9 && op != 0xA && op != 0xC && op != 0xD && op != 0xE)
        return UNDEFINED(encoding);     // TBB, TBH, LDREXD, STREXD: Main Extension
    if(BITS(hw2, 11, 8) != 0xF)
        return UNPREDICTABLE(encoding);

    diss_printf("%s%s%s r%u, [r%u] (op %X)\n", load ? "ld" : "st", (op & 0x8) ? (load ? "a" : "l") : "r",
                (op & 0x4) ? "ex" : "", rt, rn, op);

    if(op & 0x4)
    {
        if(load)
            return (rd != 0xF) ? UNPREDICTABLE(encoding) : load_exclusive(rt, rn, address, size, encoding);
        return store_exclusive(rd, rt, rn, address, size, encoding);
    }

    // LDA, STL: ordered single accesses
    if(rd != 0xF || rt == GPR_SP || rt == GPR_PC || rn == GPR_PC)
        return UNPREDICTABLE(encoding);
    check_alignment(address, size, load ? "load-acquire" : "store-release");
    if(load)
        cpu_set_gpr(rt, mem_read(address, size));
    else
        mem_write(address, size, cpu_get_gpr(rt));
    return TIMING_ACQ_REL;
}

///--- 32-bit: branches and miscellaneous control ---------------------------///

// MRS: the xPSR views (APSR, IPSR; EPSR reads as zero), MSP, PSP, PRIMASK and CONTROL. The
// exception number, the stack pointers and PRIMASK read as zero in unprivileged code.
static u32 mrs(u32 rd, u32 sysm, u32 encoding)
{
    u32 value = 0;

    if(rd == GPR_SP || rd == GPR_PC)
        return UNPREDICTABLE(encoding);

    switch(sysm)
    {
        case 0: case 1: case 2: case 3: case 5: case 6: case 7:
            if(!(sysm & 0x4))
                value |= cpu_get_apsr() & 0xF8000000;
            if((sysm & 0x1) && privileged())
                value |= cpu_get_ipsr() & 0x1FF;
            break;
        case 8:     // MSP
            if(privileged())
                value = using_process_stack() ? cpu.sp_main : cpu_get_sp();
            break;
        case 9:     // PSP
            if(privileged())
                value = using_process_stack() ? cpu_get_sp() : cpu.sp_process;
            break;
        case 16:    // PRIMASK
            if(privileged())
                value = cpu.primask & 0x1;
            break;
        case 20:    // CONTROL: nPRIV, SPSEL
            value = cpu.control & 0x3;
            break;
        default:
            return UNPREDICTABLE(encoding);
    }

    diss_printf("mrs r%u, #%u\n", rd, sysm);
    cpu_set_gpr(rd, value);
    return TIMING_SYSTEM;
}

// CONTROL: nPRIV and SPSEL. In Thread mode SPSEL selects the stack pointer, so a change swaps the
// active one with its banked copy; in Handler mode (always the main stack) only the bit changes.
static void write_control(u32 value)
{
    int wasProcess = using_process_stack();
    int isProcess = cpu_mode_is_thread() && (value & 0x2);

    if(isProcess && !wasProcess)
    {
        cpu.sp_main = cpu_get_sp();
        cpu_set_sp(cpu.sp_process);
    }
    else if(!isProcess && wasProcess)
    {
        cpu.sp_process = cpu_get_sp();
        cpu_set_sp(cpu.sp_main);
    }
    cpu.control = value & 0x3;
}

// MSR: APSR (N, Z, C, V, Q), MSP, PSP, PRIMASK and CONTROL. Only the APSR is writable in
// unprivileged code; other writes are ignored there. The mask must be '10'.
static u32 msr(u32 rn, u32 mask, u32 sysm, u32 encoding)
{
    if(mask != 0x2 || rn == GPR_SP || rn == GPR_PC)
        return UNPREDICTABLE(encoding);

    u32 value = cpu_get_gpr(rn);
    int priv = privileged();

    switch(sysm)
    {
        case 0: case 1: case 2: case 3:
            cpu_set_apsr((cpu_get_apsr() & ~0xF8000000) | (value & 0xF8000000));
            break;
        case 5: case 6: case 7:     // IPSR and EPSR ignore writes
            break;
        case 8:     // MSP
            if(priv)
            {
                if(using_process_stack())
                    cpu.sp_main = value & ~0x3;
                else
                    cpu_set_sp(value & ~0x3);
            }
            break;
        case 9:     // PSP
            if(priv)
            {
                if(using_process_stack())
                    cpu_set_sp(value & ~0x3);
                else
                    cpu.sp_process = value & ~0x3;
            }
            break;
        case 16:    // PRIMASK
            if(priv)
                cpu.primask = value & 0x1;
            break;
        case 20:    // CONTROL
            if(priv)
                write_control(value);
            break;
        default:
            return UNPREDICTABLE(encoding);
    }

    diss_printf("msr #%u, r%u\n", sysm, rn);
    return TIMING_SYSTEM;
}

// Branches and miscellaneous control (hw1 1111_0xxx_xxxx_xxxx, hw2 1xxx_xxxx_xxxx_xxxx):
// B.W, BL, MSR, MRS, CLREX, DSB, DMB, ISB and UDF. Conditional B.W, the 32-bit hints and BLX
// (immediate) are not in the Baseline.
static u32 t32_branch_misc(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 op1 = BITS(hw2, 14, 12);

    if((op1 & 0x5) == 0x1 || (op1 & 0x5) == 0x5)
    {
        // B.W (hw2 10j1_j...) and BL (11j1_j...): SignExtend(S:I1:I2:imm10:imm11:0), I = NOT(J XOR S)
        u32 s = BIT(hw1, 10), j1 = BIT(hw2, 13), j2 = BIT(hw2, 11);
        u32 i1 = !(j1 ^ s), i2 = !(j2 ^ s);
        u32 imm32 = signExtend32((s << 24) | (i1 << 23) | (i2 << 22) | (BITS(hw1, 9, 0) << 12) |
                                 (BITS(hw2, 10, 0) << 1), 25);
        u32 target = cpu_get_pc() + imm32;

        if(op1 & 0x4)
        {
            diss_printf("bl 0x%08X\n", target);
            cpu_set_lr(cpu_get_pc() | 0x1);     // Next instruction's address with bit 0 set
            branch_write_pc(target);
            return TIMING_BRANCH_LINK;
        }
        diss_printf("b.w 0x%08X\n", target);
        branch_write_pc(target);
        return TIMING_BRANCH_W;
    }

    if((hw1 & 0xFFF0) == 0xF7F0 && (hw2 & 0xF000) == 0xA000)
        return v8mb_stop("Permanently undefined (UDF)", encoding);

    if(op1 == 0x0)
    {
        // MSR: 1111_0011_100(0)_nnnn 10(0)0_mm(0)(0)_ssss_ssss
        if((hw1 & 0xFFF0) == 0xF380 && (hw2 & 0x2300) == 0)
            return msr(BITS(hw1, 3, 0), BITS(hw2, 11, 10), BITS(hw2, 7, 0), encoding);
        // MRS: 1111_0011_111(0)_(1111) 10(0)0_dddd_ssss_ssss
        if(hw1 == 0xF3EF && (hw2 & 0x2000) == 0)
            return mrs(BITS(hw2, 11, 8), BITS(hw2, 7, 0), encoding);
        // CLREX, DSB, DMB, ISB: 1111_0011_1011_(1111) 10(0)0_(1111)_oooo_option
        if(hw1 == 0xF3BF && (hw2 & 0x2F00) == 0x0F00)
        {
            switch(BITS(hw2, 7, 4))
            {
                case 0x2:
                    if(BITS(hw2, 3, 0) != 0xF)
                        return UNPREDICTABLE(encoding);
                    diss_printf("%s\n", "clrex");
                    v8mb_clear_exclusive();
                    return TIMING_CLREX;
                case 0x4:   // DSB (option 0000 is SSBB, 0100 PSSBB)
                case 0x5:   // DMB
                case 0x6:   // ISB
                    diss_printf("%s\n", (BITS(hw2, 7, 4) == 0x6) ? "isb" : (BITS(hw2, 7, 4) == 0x5) ? "dmb" : "dsb");
                    return TIMING_SYSTEM;
                default:
                    break;
            }
        }
    }
    return UNDEFINED(encoding);
}

///--- 32-bit decode ----------------------------------------------------------///

static u32 execute32(const u16 hw1, const u16 hw2)
{
    u32 encoding = ((u32)hw1 << 16) | hw2;

    diss_printf("%04X %04X\n", hw1, hw2);

    switch(BITS(hw1, 12, 11))
    {
        case 0x1:   // 1110_1
            if(encoding == 0xE97FE97F)
            {
                diss_printf("%s\n", "sg");
                return TIMING_SYSTEM;   // SG: a NOP in Non-secure state
            }
            if((hw1 & 0xFFE0) == 0xE840)
                return t32_exclusive_word_tt(hw1, hw2, encoding);
            if((hw1 & 0xFFE0) == 0xE8C0)
                return t32_exclusive_acq_rel(hw1, hw2, encoding);
            return UNDEFINED(encoding);
        case 0x2:   // 1111_0
            if(!BIT(hw2, 15))
                return t32_movw_movt(hw1, hw2, encoding);
            return t32_branch_misc(hw1, hw2, encoding);
        default:    // 1111_1
            if((hw1 & 0xFFD0) == 0xFB90 && BITS(hw2, 7, 4) == 0xF)
                return t32_divide(hw1, hw2, encoding);
            return UNDEFINED(encoding);
    }
}

///--- Entry point -------------------------------------------------------------///

// Executes the instruction whose first halfword is hw1 (the PC register holds its address + 4)
// and returns its cycle count. sim_main.c advances the PC past an instruction that does not branch
// by insn_size(hw1).
u32 v8mb_execute(const u16 hw1)
{
    if(insn_size(hw1) == 4)
    {
        u16 hw2 = 0;
        simLoadInsn(cpu_get_pc() - 0x2, &hw2);
        return execute32(hw1, hw2);
    }
    return execute16(hw1);
}

#else
// Other builds: nothing here (ISO C does not allow an empty translation unit)
typedef int exmemwb_v8mb_unused;
#endif
