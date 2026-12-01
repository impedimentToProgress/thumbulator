// ARMv7-M (Thumb-2) support: IT blocks, CBZ/CBNZ, the 32-bit instructions, unaligned
// access, the exclusive monitor and Cortex-M3 timings. Built with `make sim CORTEX_M3=1`.
//
// Encodings follow the ARMv7-M Architecture Reference Manual (Arm DDI 0403E), section A5.
// ARMv7E-M additions (DSP instructions) and floating point are not implemented and stop
// the simulation as undefined instructions.
//
// Cycle counts are those of the Cortex-M3 r2p0 (Arm DDI 0337H, table 3.1 "Cortex-M3
// instruction set summary" and section "Load/store timings"):
//  - Single loads take 2 cycles, 1 when they follow a single load (without base update)
//    whose destination is not used to compute their address. Loads with base update take
//    2 cycles and are not pipelined.
//  - Stores with an immediate offset always take 1 cycle. Stores with a register offset
//    take 2 cycles, 1 when pipelined behind a load as above. Nothing pipelines behind a store.
//  - LDREX and STREX behave as loads. Unaligned loads add 1 cycle (halfword at an odd address,
//    word at a halfword boundary) or 2 (word at an odd address); stores do not, because of
//    the store buffer.
//  - LDRD and STRD take 3 cycles; LDM, STM, PUSH and POP take 1 + N; loads to the PC add
//    TIMING_M3_P_LOAD (3); LDR PC takes 2 + 3; TBB and TBH take 6.
//  - The TRM gives ranges for data-dependent operations without the rule behind them; their
//    upper bounds are used: SMULL/UMULL 5 (3 to 5), SMLAL/UMLAL 7 (4 to 7), SDIV/UDIV 12
//    (2 to 12).
//  - An IT instruction takes 0 cycles when it follows a 16-bit instruction (folding), else 1.
//    An instruction whose IT condition fails takes 1 cycle.
//  - MRS, MSR and CPS take 1 cycle (the TRM says 1 or 2); ISB 1 + P; DMB and DSB 1.

#include <stdlib.h>
#include "exmemwb.h"
#include "decode.h"
#include "except.h"

#if ARMV7M

extern u16 insn;                                // Current (first) halfword, set by exwbmem()
extern u32 (* executeJumpTable[64])(void);      // ARMv6-M 16-bit execute stage (exmemwb.c)

#define TIMING_M3_MULL  5   // SMULL, UMULL: 3 to 5
#define TIMING_M3_MLAL  7   // SMLAL, UMLAL: 4 to 7
#define TIMING_M3_DIV   12  // SDIV, UDIV: 2 to 12
#define TIMING_M3_TB    6   // TBB, TBH: 2 for the load, 1 for the add, 3 for the refill

#define BIT(x, n)       (((x) >> (n)) & 0x1)
#define BITS(x, hi, lo) (((x) >> (lo)) & ((1u << ((hi) - (lo) + 1)) - 1))

// Kinds of single load/store, for timing
#define LS_IMM      0x1     // Immediate offset (including literal and SP-relative)
#define LS_REG      0x2     // Register offset
#define LS_WBACK    0x4     // Base register update

// Load/store pipelining state: the previous instruction was a single load the next load
// or store can pipeline behind, and its destination register
static int pipePrevLoad, pipeNextLoad;
static u32 pipePrevRt, pipeNextRt;

// IT folding: the previous instruction was a 16-bit instruction that did not branch
static int prevFoldable;

// The local exclusive monitor (LDREX/STREX) is in struct CPU: cpu.exclusiveTagged, cpu.exclusiveAddress
void v7m_clear_exclusive(void)
{
    cpu.exclusiveTagged = 0;
}

// The watchdog exception rolls the CPU back to before the instruction that raised it, but not
// memory (sim_main.c). The rolled-back instruction runs again after the handler, so a store must
// not depend on state that the handler changes: a STREX that succeeded would then fail, because
// exception entry clears the exclusive monitor, after its data was already written. Such a store
// skips its memory write when this instruction, taking ticks cycles, will be rolled back.
static int will_roll_back(u32 ticks)
{
    return cpu_get_except() != 0 || (wdt_seed != 0 && wdt_val + ticks >= wdt_seed);
}

///--- Errors --------------------------------------------------------------///

static u32 v7m_stop(const char *what, u32 encoding)
{
    if(encoding > 0xFFFF)   // 32-bit: hw1 << 16 | hw2
        fprintf(stderr, "Error: %s instruction 0x%04X %04X at 0x%08X\n", what,
                encoding >> 16, encoding & 0xFFFF, cpu_get_pc() - 0x4);
    else
        fprintf(stderr, "Error: %s instruction 0x%04X at 0x%08X\n", what, encoding, cpu_get_pc() - 0x4);
    sim_exit(1);
    return 0;
}
#define UNDEFINED(e)        v7m_stop("Undefined", (e))
#define UNPREDICTABLE(e)    v7m_stop("Unpredictable", (e))

///--- Flags, conditions, shifts and immediates -----------------------------///

static void set_nz(u32 result)
{
    cpu.apsr = (cpu.apsr & ~(FLAG_N_MASK | FLAG_Z_MASK)) | (result & FLAG_N_MASK) | (result == 0 ? FLAG_Z_MASK : 0);
}

static u32 add_with_carry(u32 a, u32 b, u32 carryIn, u32 *carryOut, u32 *overflow)
{
    u64 sum = (u64)a + (u64)b + carryIn;
    u32 result = (u32)sum;
    *carryOut = (u32)(sum >> 32);
    *overflow = (~(a ^ b) & (a ^ result)) >> 31;
    return result;
}

static int condition_passed(u32 cond)
{
    int result;
    switch(cond >> 1)
    {
        case 0:  result = cpu_get_flag_z(); break;                                          // EQ / NE
        case 1:  result = cpu_get_flag_c(); break;                                          // CS / CC
        case 2:  result = cpu_get_flag_n(); break;                                          // MI / PL
        case 3:  result = cpu_get_flag_v(); break;                                          // VS / VC
        case 4:  result = cpu_get_flag_c() && !cpu_get_flag_z(); break;                     // HI / LS
        case 5:  result = cpu_get_flag_n() == cpu_get_flag_v(); break;                      // GE / LT
        case 6:  result = cpu_get_flag_n() == cpu_get_flag_v() && !cpu_get_flag_z(); break; // GT / LE
        default: return 1;                                                                  // AL
    }
    return (cond & 1) ? !result : result;
}

enum { SRT_LSL, SRT_LSR, SRT_ASR, SRT_ROR, SRT_RRX };

static void decode_imm_shift(u32 type, u32 imm5, u32 *srtype, u32 *amount)
{
    switch(type)
    {
        case 0:  *srtype = SRT_LSL; *amount = imm5; break;
        case 1:  *srtype = SRT_LSR; *amount = imm5 ? imm5 : 32; break;
        case 2:  *srtype = SRT_ASR; *amount = imm5 ? imm5 : 32; break;
        default:
            if(imm5 == 0) { *srtype = SRT_RRX; *amount = 1; }
            else          { *srtype = SRT_ROR; *amount = imm5; }
    }
}

// Shift_C() from the ARM ARM: the shifted value and the shifter's carry out
static u32 shift_c(u32 value, u32 srtype, u32 amount, u32 carryIn, u32 *carryOut)
{
    u32 result;

    if(amount == 0)
    {
        *carryOut = carryIn;
        return value;
    }

    switch(srtype)
    {
        case SRT_LSL:
            result = (amount < 32) ? value << amount : 0;
            *carryOut = (amount <= 32) ? (value >> (32 - amount)) & 1 : 0;
            break;
        case SRT_LSR:
            result = (amount < 32) ? value >> amount : 0;
            *carryOut = (amount <= 32) ? (value >> (amount - 1)) & 1 : 0;
            break;
        case SRT_ASR:
            if(amount < 32)
            {
                result = value >> amount;
                if(value & 0x80000000)
                    result |= ~(0xFFFFFFFFu >> amount);
                *carryOut = (value >> (amount - 1)) & 1;
            }
            else
            {
                result = (value & 0x80000000) ? 0xFFFFFFFF : 0;
                *carryOut = value >> 31;
            }
            break;
        case SRT_ROR:
            amount &= 31;
            result = amount ? (value >> amount) | (value << (32 - amount)) : value;
            *carryOut = result >> 31;
            break;
        default:    // RRX
            result = (carryIn << 31) | (value >> 1);
            *carryOut = value & 1;
    }
    return result;
}

// ThumbExpandImm_C(): the modified immediate constant and its carry out
static u32 thumb_expand_imm_c(u32 imm12, u32 carryIn, u32 *carryOut)
{
    u32 imm8 = imm12 & 0xFF;

    if((imm12 >> 10) == 0)
    {
        *carryOut = carryIn;
        switch((imm12 >> 8) & 0x3)
        {
            case 0:  return imm8;
            case 1:  return (imm8 << 16) | imm8;
            case 2:  return (imm8 << 24) | (imm8 << 8);
            default: return (imm8 << 24) | (imm8 << 16) | (imm8 << 8) | imm8;
        }
    }

    u32 unrotated = 0x80 | (imm12 & 0x7F);
    u32 rotation = imm12 >> 7;      // 8 to 31
    u32 result = (unrotated >> rotation) | (unrotated << (32 - rotation));
    *carryOut = result >> 31;
    return result;
}

static long long sign_extend_64(u32 value)
{
    return (value & 0x80000000) ? (long long)value - 0x100000000LL : (long long)value;
}

///--- PC writes -------------------------------------------------------------///

// BranchWritePC(): B.W, B<cond>.W, BL, CBZ, CBNZ, TBB, TBH. Bit 0 of the target is ignored.
// BXWritePC()/LoadWritePC() (LDR, LDM and POP to the PC) is bx_write_pc() in exmemwb_branch.c, as
// on ARMv6-M: an exception return in Handler mode, else bit 0 of the target sets EPSR.T.
static void branch_write_pc(u32 address)
{
    cpu_set_pc(address);
    takenBranch = 1;
}

///--- Memory access ---------------------------------------------------------///

static void check_alignment(u32 address, u32 size, int always, const char *what)
{
    // LDM, STM, LDRD, STRD and the exclusives always fault on an unaligned address; single
    // LDR/STR/LDRH/STRH only with CCR.UNALIGN_TRP set, which STRICT_ALIGNMENT models.
    if((address & (size - 1)) && (always || STRICT_ALIGNMENT))
    {
        fprintf(stderr, "Error: Unaligned %u-byte %s at 0x%8.8X, pc=0x%8.8X\n",
                size, what, address, cpu_get_pc() - 0x4);
        sim_exit(1);
    }
}

static u32 mem_read(u32 address, u32 size)
{
    if((address & (size - 1)) == 0)
    {
        u32 word = 0;
        simLoadData(address & ~0x3, &word);
        if(size == 4)
            return word;
        word >>= (address & 0x3) * 8;
        return (size == 2) ? (word & 0xFFFF) : (word & 0xFF);
    }

    // Unaligned word or halfword: little-endian bytes
    u32 value = 0;
    for(u32 i = 0; i < size; ++i)
        value |= mem_read(address + i, 1) << (8 * i);
    return value;
}

static void mem_write(u32 address, u32 size, u32 value)
{
    if(size == 4 && (address & 0x3) == 0)
    {
        simStoreData(address, value);
        #if PRINT_STORES_WITH_STATE
            printf("write: %08X %08X\n", address, value);
        #endif
        return;
    }

    if((address & (size - 1)) == 0)
    {
        // Byte or aligned halfword: read-modify-write the word
        u32 shift = (address & 0x3) * 8;
        u32 mask = ((size == 2) ? 0xFFFFu : 0xFFu) << shift;
        u32 word = 0;
        simLoadData_internal(address & ~0x3, &word, 1);
        word = (word & ~mask) | ((value << shift) & mask);
        simStoreData(address & ~0x3, word);
        #if PRINT_STORES_WITH_STATE
            printf("write: %08X %08X\n", address & ~0x3, word);
        #endif
        return;
    }

    for(u32 i = 0; i < size; ++i)
        mem_write(address + i, 1, value >> (8 * i));
}

// Cycles for a single load or store (see the timing notes at the top of this file)
static u32 ls_timing(int load, int kind, u32 rn, u32 rm, u32 rt, u32 address, u32 size)
{
    int pipelined = pipePrevLoad && rn != pipePrevRt && rm != pipePrevRt;

    if(!load)
        return (kind & LS_REG) && !pipelined ? 2 : 1;

    u32 penalty = 0;
    if(address & (size - 1))
        penalty = (size == 4 && (address & 0x1)) ? 2 : 1;

    if(kind & LS_WBACK)
        return 2 + penalty;

    if(rt != GPR_PC)
    {
        pipeNextLoad = 1;
        pipeNextRt = rt;
    }
    return (pipelined ? 1 : 2) + penalty;
}

// Single load or store, shared by the 16- and 32-bit encodings. rm is 16 when there is no
// offset register. With base update, offsetAddress is written back to rn.
static u32 ls_access(int load, u32 size, int sign, u32 rt, u32 rn, u32 rm,
                     u32 address, int wback, u32 offsetAddress, int kind, u32 encoding)
{
    if(!load && rt == GPR_PC)
        return UNPREDICTABLE(encoding);

    check_alignment(address, size, 0, load ? "load" : "store");
    u32 ticks = ls_timing(load, kind, rn, rm, rt, address, size);

    if(!load)
    {
        mem_write(address, size, cpu_get_gpr(rt));
        if(wback)
            cpu_set_gpr(rn, offsetAddress);
        return ticks;
    }

    u32 value = mem_read(address, size);
    if(sign)
        value = (size == 1) ? signExtend32(value, 8) : signExtend32(value, 16);
    if(wback)
        cpu_set_gpr(rn, offsetAddress);

    if(rt == GPR_PC)
    {
        // LDR PC: a blocking load, then a pipeline refill
        if(size != 4 || (address & 0x3))
            return UNPREDICTABLE(encoding);
        bx_write_pc(value);
        return 2 + TIMING_M3_P_LOAD;
    }

    cpu_set_gpr(rt, value);
    return ticks;
}

///--- 16-bit instructions new in ARMv7-M, and 16-bit loads and stores ------///

// CBZ, CBNZ: 1011_o0i1_iiii_iRRR
static u32 cbz(const u16 hw1)
{
    u32 rn = hw1 & 0x7;
    u32 nonzero = BIT(hw1, 11);
    u32 imm32 = (BIT(hw1, 9) << 6) | (BITS(hw1, 7, 3) << 1);

    if((cpu_get_gpr(rn) != 0) != nonzero)
        return 1;

    branch_write_pc(cpu_get_pc() + imm32);
    return TIMING_BRANCH;
}

// IT: 1011_1111_cccc_mmmm, mask non-zero
static u32 it(const u16 hw1)
{
    u32 firstcond = BITS(hw1, 7, 4);
    u32 mask = hw1 & 0xF;

    if(firstcond == 0xF || (firstcond == 0xE && __builtin_popcount(mask) != 1))
        return UNPREDICTABLE(hw1);

    cpu.itstate = hw1 & 0xFF;
    return prevFoldable ? 0 : 1;
}

// 16-bit loads and stores, so that they get unaligned access and Cortex-M3 timing.
// Returns 0 if hw1 is not one of them.
static u32 ls16(const u16 hw1)
{
    u32 rt = hw1 & 0x7, rn = BITS(hw1, 5, 3), rm = BITS(hw1, 8, 6);
    u32 imm5 = BITS(hw1, 10, 6);

    switch(hw1 >> 11)
    {
        case 0x09:      // LDR (literal)
            rt = BITS(hw1, 10, 8);
            return ls_access(1, 4, 0, rt, GPR_PC, 16, ((cpu_get_pc() & ~0x3) + ((hw1 & 0xFF) << 2)),
                             0, 0, LS_IMM, hw1);
        case 0x0A:
        case 0x0B:      // Register offset: STR STRH STRB LDRSB LDR LDRH LDRB LDRSH
        {
            static const u32 loads[8] = {0, 0, 0, 1, 1, 1, 1, 1};
            static const u32 sizes[8] = {4, 2, 1, 1, 4, 2, 1, 2};
            static const u32 signs[8] = {0, 0, 0, 1, 0, 0, 0, 1};
            u32 op = BITS(hw1, 11, 9);
            return ls_access(loads[op], sizes[op], signs[op], rt, rn, rm,
                             cpu_get_gpr(rn) + cpu_get_gpr(rm), 0, 0, LS_REG, hw1);
        }
        case 0x0C: return ls_access(0, 4, 0, rt, rn, 16, cpu_get_gpr(rn) + (imm5 << 2), 0, 0, LS_IMM, hw1);
        case 0x0D: return ls_access(1, 4, 0, rt, rn, 16, cpu_get_gpr(rn) + (imm5 << 2), 0, 0, LS_IMM, hw1);
        case 0x0E: return ls_access(0, 1, 0, rt, rn, 16, cpu_get_gpr(rn) + imm5, 0, 0, LS_IMM, hw1);
        case 0x0F: return ls_access(1, 1, 0, rt, rn, 16, cpu_get_gpr(rn) + imm5, 0, 0, LS_IMM, hw1);
        case 0x10: return ls_access(0, 2, 0, rt, rn, 16, cpu_get_gpr(rn) + (imm5 << 1), 0, 0, LS_IMM, hw1);
        case 0x11: return ls_access(1, 2, 0, rt, rn, 16, cpu_get_gpr(rn) + (imm5 << 1), 0, 0, LS_IMM, hw1);
        case 0x12:      // STR Rt, [SP, #imm8 << 2]
        case 0x13:      // LDR Rt, [SP, #imm8 << 2]
            rt = BITS(hw1, 10, 8);
            return ls_access(BIT(hw1, 11), 4, 0, rt, GPR_SP, 16, cpu_get_sp() + ((hw1 & 0xFF) << 2),
                             0, 0, LS_IMM, hw1);
        default:
            return 0;
    }
}

// 16-bit instructions that set the flags only outside an IT block (ARMv7-M A6.7)
static int sets_flags_outside_it(const u16 hw1)
{
    u32 top5 = hw1 >> 11;

    if(top5 <= 0x03)                                    // LSL, LSR, ASR (imm); ADD, SUB (reg, imm3)
        return 1;
    if(top5 == 0x04 || top5 == 0x06 || top5 == 0x07)    // MOV, ADD, SUB (imm8); not CMP (0x05)
        return 1;
    if((hw1 >> 10) == 0x10)                             // Data processing: all but TST, CMP, CMN
    {
        u32 op = BITS(hw1, 9, 6);
        return op != 0x8 && op != 0xA && op != 0xB;
    }
    return 0;
}

static u32 execute16(const u16 hw1, int inITBlock)
{
    if((hw1 & 0xF500) == 0xB100)
        return cbz(hw1);
    if((hw1 & 0xFF00) == 0xBF00 && (hw1 & 0xF) != 0)
        return it(hw1);

    u32 ticks = ls16(hw1);      // Every load or store takes at least 1 cycle
    if(ticks != 0)
        return ticks;

    if(inITBlock && sets_flags_outside_it(hw1))
    {
        // Inside an IT block these execute without setting the flags
        u32 flags = cpu.apsr & 0xF0000000;
        ticks = executeJumpTable[hw1 >> 10]();
        cpu.apsr = (cpu.apsr & ~0xF0000000) | flags;
        return ticks;
    }
    return executeJumpTable[hw1 >> 10]();
}

///--- 32-bit: data processing ----------------------------------------------///

// AND, BIC, ORR/MOV, ORN/MVN, EOR, ADD, ADC, SBC, SUB, RSB and the TST, TEQ, CMN, CMP
// forms (Rd = PC with S set), shared by the immediate and shifted-register encodings
static u32 dp_execute(u32 encoding, u32 op, u32 s, u32 rn, u32 rd, u32 operand2, u32 shifterCarry)
{
    u32 a = cpu_get_gpr(rn);
    u32 carry = cpu_get_flag_c(), overflow = cpu_get_flag_v();
    int arithmetic = 0, test = 0;
    u32 result = 0;

    switch(op)
    {
        case 0x0: result = a & operand2; test = (rd == GPR_PC); break;                       // AND, TST
        case 0x1: result = a & ~operand2; break;                                              // BIC
        case 0x2: result = (rn == GPR_PC) ? operand2 : (a | operand2); break;                 // MOV, ORR
        case 0x3: result = (rn == GPR_PC) ? ~operand2 : (a | ~operand2); break;               // MVN, ORN
        case 0x4: result = a ^ operand2; test = (rd == GPR_PC); break;                       // EOR, TEQ
        case 0x8: result = add_with_carry(a, operand2, 0, &carry, &overflow);                // ADD, CMN
                  arithmetic = 1; test = (rd == GPR_PC); break;
        case 0xA: result = add_with_carry(a, operand2, cpu_get_flag_c(), &carry, &overflow); // ADC
                  arithmetic = 1; break;
        case 0xB: result = add_with_carry(a, ~operand2, cpu_get_flag_c(), &carry, &overflow);// SBC
                  arithmetic = 1; break;
        case 0xD: result = add_with_carry(a, ~operand2, 1, &carry, &overflow);               // SUB, CMP
                  arithmetic = 1; test = (rd == GPR_PC); break;
        case 0xE: result = add_with_carry(~a, operand2, 1, &carry, &overflow);               // RSB
                  arithmetic = 1; break;
        default:  return UNDEFINED(encoding);
    }

    if(test)
    {
        if(!s)
            return UNPREDICTABLE(encoding);
    }
    else
    {
        if(rd == GPR_PC)
            return UNPREDICTABLE(encoding);
        cpu_set_gpr(rd, result);
    }

    if(s)
    {
        set_nz(result);
        cpu_set_flag_c(arithmetic ? carry : shifterCarry);
        if(arithmetic)
            cpu_set_flag_v(overflow);
    }
    return 1;
}

// Data processing (modified immediate), A5.3.1
static u32 t32_dp_modified_imm(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 imm12 = (BIT(hw1, 10) << 11) | (BITS(hw2, 14, 12) << 8) | BITS(hw2, 7, 0);
    u32 carry;
    u32 imm32 = thumb_expand_imm_c(imm12, cpu_get_flag_c(), &carry);
    return dp_execute(encoding, BITS(hw1, 8, 5), BIT(hw1, 4), BITS(hw1, 3, 0), BITS(hw2, 11, 8), imm32, carry);
}

// Data processing (shifted register), A5.3.11
static u32 t32_dp_shifted_reg(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 op = BITS(hw1, 8, 5);
    if(op == 0x6)
        return UNDEFINED(encoding);     // PKHBT, PKHTB: ARMv7E-M

    u32 srtype, amount, carry;
    decode_imm_shift(BITS(hw2, 5, 4), (BITS(hw2, 14, 12) << 2) | BITS(hw2, 7, 6), &srtype, &amount);
    u32 rm = BITS(hw2, 3, 0);
    u32 m = cpu_get_gpr(rm);
    u32 operand2 = shift_c(m, srtype, amount, cpu_get_flag_c(), &carry);
    return dp_execute(encoding, op, BIT(hw1, 4), BITS(hw1, 3, 0), BITS(hw2, 11, 8), operand2, carry);
}

// Data processing (plain binary immediate), A5.3.3
static u32 t32_dp_plain_imm(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 op = BITS(hw1, 8, 4), rn = BITS(hw1, 3, 0), rd = BITS(hw2, 11, 8);
    u32 i = BIT(hw1, 10), imm3 = BITS(hw2, 14, 12), imm8 = BITS(hw2, 7, 0);
    u32 lsb = (imm3 << 2) | BITS(hw2, 7, 6);
    u32 imm5 = BITS(hw2, 4, 0);

    if(rd == GPR_PC)
        return UNPREDICTABLE(encoding);

    switch(op)
    {
        case 0x00:      // ADDW, ADR (add)
        case 0x0A:      // SUBW, ADR (subtract)
        {
            u32 imm32 = (i << 11) | (imm3 << 8) | imm8;
            u32 base = (rn == GPR_PC) ? (cpu_get_pc() & ~0x3) : cpu_get_gpr(rn);
            cpu_set_gpr(rd, (op == 0x00) ? base + imm32 : base - imm32);
            return 1;
        }
        case 0x04:      // MOVW
        case 0x0C:      // MOVT
        {
            u32 imm16 = (rn << 12) | (i << 11) | (imm3 << 8) | imm8;
            cpu_set_gpr(rd, (op == 0x04) ? imm16 : ((cpu_get_gpr(rd) & 0xFFFF) | (imm16 << 16)));
            return 1;
        }
        case 0x10: case 0x12:   // SSAT
        case 0x18: case 0x1A:   // USAT
        {
            int asr = BIT(hw1, 5);
            if(asr && lsb == 0)
                return UNDEFINED(encoding);     // SSAT16, USAT16: ARMv7E-M
            u32 carry;
            long long value = sign_extend_64(shift_c(cpu_get_gpr(rn), asr ? SRT_ASR : SRT_LSL, lsb, 0, &carry));
            long long max, min;
            if(op & 0x08)   // USAT to imm5 bits
            {
                max = (1LL << imm5) - 1;
                min = 0;
            }
            else            // SSAT to imm5 + 1 bits
            {
                max = (1LL << imm5) - 1;
                min = -(1LL << imm5);
            }
            if(value > max || value < min)
            {
                value = (value > max) ? max : min;
                cpu.apsr |= FLAG_Q_MASK;
            }
            cpu_set_gpr(rd, (u32)value);
            return 1;
        }
        case 0x14:      // SBFX
        case 0x1C:      // UBFX
        {
            u32 widthm1 = imm5;
            if(lsb + widthm1 > 31)
                return UNPREDICTABLE(encoding);
            u32 mask = (widthm1 == 31) ? 0xFFFFFFFF : ((1u << (widthm1 + 1)) - 1);
            u32 value = (cpu_get_gpr(rn) >> lsb) & mask;
            if(op == 0x14 && BIT(value, widthm1))
                value |= ~mask;
            cpu_set_gpr(rd, value);
            return 1;
        }
        case 0x16:      // BFI, BFC (Rn = PC)
        {
            u32 msb = imm5;
            if(msb < lsb)
                return UNPREDICTABLE(encoding);
            u32 width = msb - lsb + 1;
            u32 mask = ((width == 32) ? 0xFFFFFFFF : ((1u << width) - 1)) << lsb;
            u32 source = (rn == GPR_PC) ? 0 : (cpu_get_gpr(rn) << lsb);
            cpu_set_gpr(rd, (cpu_get_gpr(rd) & ~mask) | (source & mask));
            return 1;
        }
        default:
            return UNDEFINED(encoding);
    }
}

// Data processing (register), A5.3.12, and miscellaneous operations, A5.3.15
static u32 t32_dp_register(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 op1 = BITS(hw1, 7, 4), op2 = BITS(hw2, 7, 4);
    u32 rn = BITS(hw1, 3, 0), rd = BITS(hw2, 11, 8), rm = BITS(hw2, 3, 0);

    if(BITS(hw2, 15, 12) != 0xF)
        return UNDEFINED(encoding);
    if(rd == GPR_PC)
        return UNPREDICTABLE(encoding);

    if(op1 < 0x8 && op2 == 0)
    {
        // LSL, LSR, ASR, ROR (register)
        u32 carry;
        u32 result = shift_c(cpu_get_gpr(rn), BITS(op1, 2, 1), cpu_get_gpr(rm) & 0xFF, cpu_get_flag_c(), &carry);
        cpu_set_gpr(rd, result);
        if(op1 & 0x1)
        {
            set_nz(result);
            cpu_set_flag_c(carry);
        }
        return 1;
    }

    if(op1 < 0x8 && (op2 & 0x8))
    {
        // SXTH, UXTH, SXTB, UXTB with rotation. Rn != PC (SXTAH etc.) and the B16 forms are ARMv7E-M.
        if(rn != GPR_PC || (op1 != 0x0 && op1 != 0x1 && op1 != 0x4 && op1 != 0x5))
            return UNDEFINED(encoding);
        u32 rotation = BITS(hw2, 5, 4) * 8;
        u32 value = cpu_get_gpr(rm);
        if(rotation)
            value = (value >> rotation) | (value << (32 - rotation));
        switch(op1)
        {
            case 0x0: value = signExtend32(value & 0xFFFF, 16); break;
            case 0x1: value &= 0xFFFF; break;
            case 0x4: value = signExtend32(value & 0xFF, 8); break;
            default:  value &= 0xFF;
        }
        cpu_set_gpr(rd, value);
        return 1;
    }

    if((op1 & 0xC) == 0x8 && (op2 & 0xC) == 0x8)
    {
        // REV, REV16, RBIT, REVSH, CLZ; Rm is encoded twice. QADD etc. and SEL are ARMv7E-M.
        if(rn != rm)
            return UNPREDICTABLE(encoding);
        u32 value = cpu_get_gpr(rm), result = 0;
        switch(((op1 & 0x3) << 2) | (op2 & 0x3))
        {
            case 0x4: result = __builtin_bswap32(value); break;                                // REV
            case 0x5: result = ((value & 0x00FF00FF) << 8) | ((value >> 8) & 0x00FF00FF); break; // REV16
            case 0x6: for(int b = 0; b < 32; ++b) result |= BIT(value, b) << (31 - b); break;   // RBIT
            case 0x7: result = signExtend32(value & 0xFF, 8) << 8 | ((value >> 8) & 0xFF); break; // REVSH
            case 0xC: result = value ? (u32)__builtin_clz(value) : 32; break;                  // CLZ
            default:  return UNDEFINED(encoding);
        }
        cpu_set_gpr(rd, result);
        return 1;
    }

    return UNDEFINED(encoding);     // Parallel add/subtract: ARMv7E-M
}

// Multiply, multiply accumulate, A5.3.16
static u32 t32_multiply(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 ra = BITS(hw2, 15, 12), rd = BITS(hw2, 11, 8), rn = BITS(hw1, 3, 0), rm = BITS(hw2, 3, 0);

    if(BITS(hw1, 6, 4) != 0 || BITS(hw2, 7, 6) != 0)
        return UNDEFINED(encoding);     // SMULxy, SMLAD, USAD8 etc.: ARMv7E-M

    u32 product = cpu_get_gpr(rn) * cpu_get_gpr(rm);
    switch(BITS(hw2, 5, 4))
    {
        case 0:
            if(ra == GPR_PC)
            {
                cpu_set_gpr(rd, product);                       // MUL
                return 1;
            }
            cpu_set_gpr(rd, cpu_get_gpr(ra) + product);         // MLA
            return 2;
        case 1:
            cpu_set_gpr(rd, cpu_get_gpr(ra) - product);         // MLS
            return 2;
        default:
            return UNDEFINED(encoding);
    }
}

// Long multiply, long multiply accumulate, divide, A5.3.17
static u32 t32_long_multiply(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 op1 = BITS(hw1, 6, 4), op2 = BITS(hw2, 7, 4);
    u32 rn = BITS(hw1, 3, 0), rm = BITS(hw2, 3, 0);
    u32 rdlo = BITS(hw2, 15, 12), rdhi = BITS(hw2, 11, 8);
    u32 n = cpu_get_gpr(rn), m = cpu_get_gpr(rm);

    if(op2 == 0xF && (op1 == 0x1 || op1 == 0x3))
    {
        // SDIV, UDIV. Division by zero gives 0 (CCR.DIV_0_TRP clear).
        u32 quotient;
        if(m == 0)
            quotient = 0;
        else if(op1 == 0x3)
            quotient = n / m;
        else if(n == 0x80000000 && m == 0xFFFFFFFF)
            quotient = 0x80000000;
        else
            quotient = (u32)(sign_extend_64(n) / sign_extend_64(m));
        cpu_set_gpr(rdhi, quotient);
        return TIMING_M3_DIV;
    }

    if(op2 != 0 || (op1 != 0x0 && op1 != 0x2 && op1 != 0x4 && op1 != 0x6))
        return UNDEFINED(encoding);     // SMLALxy, SMLALD, SMLSLD, UMAAL: ARMv7E-M
    if(rdlo == rdhi)
        return UNPREDICTABLE(encoding);

    u64 result = (op1 & 0x2) ? (u64)n * (u64)m                              // UMULL, UMLAL
                             : (u64)(sign_extend_64(n) * sign_extend_64(m));  // SMULL, SMLAL
    if(op1 & 0x4)
        result += ((u64)cpu_get_gpr(rdhi) << 32) | cpu_get_gpr(rdlo);       // SMLAL, UMLAL
    cpu_set_gpr(rdlo, (u32)result);
    cpu_set_gpr(rdhi, (u32)(result >> 32));
    return (op1 & 0x4) ? TIMING_M3_MLAL : TIMING_M3_MULL;
}

///--- 32-bit: loads and stores ---------------------------------------------///

// Load/store single data item, A5.3.7 to A5.3.10. hw1 = 1111_100S_Uzz_L_Rn.
static u32 t32_load_store_single(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 sign = BIT(hw1, 8), sz = BITS(hw1, 6, 5), load = BIT(hw1, 4);
    u32 rn = BITS(hw1, 3, 0), rt = BITS(hw2, 15, 12), rm = 16;
    u32 size = 1u << sz;
    u32 address, offsetAddress = 0;
    int wback = 0, kind;

    if(sz == 3 || (!load && sign))
        return UNDEFINED(encoding);

    if(rn == GPR_PC)
    {
        // Literal: PC-relative with a 12-bit offset, added (U=1) or subtracted
        if(!load)
            return UNDEFINED(encoding);
        u32 base = cpu_get_pc() & ~0x3;
        address = BIT(hw1, 7) ? base + BITS(hw2, 11, 0) : base - BITS(hw2, 11, 0);
        kind = LS_IMM;
    }
    else if(BIT(hw1, 7))
    {
        address = cpu_get_gpr(rn) + BITS(hw2, 11, 0);                   // Positive 12-bit offset
        kind = LS_IMM;
    }
    else if(BITS(hw2, 11, 6) == 0)
    {
        rm = BITS(hw2, 3, 0);                                           // Register offset, LSL #0-3
        address = cpu_get_gpr(rn) + (cpu_get_gpr(rm) << BITS(hw2, 5, 4));
        kind = LS_REG;
    }
    else if(BIT(hw2, 11))
    {
        // 8-bit offset: P (index), U (add), W (write back). P=1 U=1 W=0 are the unprivileged
        // forms (LDRT etc.), which behave as privileged accesses here.
        u32 p = BIT(hw2, 10), u = BIT(hw2, 9), w = BIT(hw2, 8), imm8 = BITS(hw2, 7, 0);
        if(!p && !w)
            return UNDEFINED(encoding);
        u32 base = cpu_get_gpr(rn);
        offsetAddress = u ? base + imm8 : base - imm8;
        address = p ? offsetAddress : base;
        wback = w;
        kind = LS_IMM | (w ? LS_WBACK : 0);
        if(wback && rt == rn)
            return UNPREDICTABLE(encoding);
    }
    else
        return UNDEFINED(encoding);

    // Byte and halfword loads to the PC are the memory hints (PLD, PLI): no-ops here
    if(load && rt == GPR_PC && size != 4)
        return 1;

    return ls_access(load, size, sign, rt, rn, rm, address, wback, offsetAddress, kind, encoding);
}

// LDM, STM, PUSH, POP (32-bit), A5.3.5
static u32 t32_load_store_multiple(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 op = BITS(hw1, 8, 7), w = BIT(hw1, 5), load = BIT(hw1, 4), rn = BITS(hw1, 3, 0);
    u32 list = hw2;     // P:M:(0):register_list
    u32 count = __builtin_popcount(list);

    if(op == 0 || op == 3)
        return UNDEFINED(encoding);     // SRS, RFE: not in ARMv7-M
    if(rn == GPR_PC || count < 2 || (list & 0x2000) || (!load && (list & 0x8000)) ||
       (load && (list & 0xC000) == 0xC000) || (w && (list & (1u << rn))))
        return UNPREDICTABLE(encoding);

    u32 base = cpu_get_gpr(rn);
    u32 address = (op == 1) ? base : base - 4 * count;      // IA, or DB
    check_alignment(address, 4, 1, load ? "ldm" : "stm");

    u32 pcValue = 0;
    for(u32 i = 0; i < 16; ++i)
    {
        if(!(list & (1u << i)))
            continue;
        if(load)
        {
            u32 value = mem_read(address, 4);
            if(i == GPR_PC)
                pcValue = value;
            else
                cpu_set_gpr(i, value);
        }
        else
            mem_write(address, 4, cpu_get_gpr(i));
        address += 4;
    }

    if(w)
        cpu_set_gpr(rn, (op == 1) ? base + 4 * count : base - 4 * count);

    if(load && (list & 0x8000))
    {
        bx_write_pc(pcValue);       // After the base update, so an exception return sees the new SP
        return 1 + count + TIMING_M3_P_LOAD;
    }
    return 1 + count;
}

// Load/store dual or exclusive, table branch, A5.3.6
static u32 t32_dual_exclusive_table(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 op1 = BITS(hw1, 8, 7), op2 = BITS(hw1, 5, 4), op3 = BITS(hw2, 7, 4);
    u32 rn = BITS(hw1, 3, 0), rt = BITS(hw2, 15, 12);

    if((op1 & 0x2) || (op2 & 0x2))
    {
        // LDRD, STRD: P (index) U (add) W (write back), offset imm8 << 2
        u32 p = BIT(hw1, 8), u = BIT(hw1, 7), w = BIT(hw1, 5), load = BIT(hw1, 4);
        u32 rt2 = BITS(hw2, 11, 8), imm32 = BITS(hw2, 7, 0) << 2;
        if((w && (rn == rt || rn == rt2)) || (load && rt == rt2) || (rn == GPR_PC && (!load || w)))
            return UNPREDICTABLE(encoding);
        u32 base = (rn == GPR_PC) ? (cpu_get_pc() & ~0x3) : cpu_get_gpr(rn);
        u32 offsetAddress = u ? base + imm32 : base - imm32;
        u32 address = p ? offsetAddress : base;
        check_alignment(address, 4, 1, load ? "ldrd" : "strd");
        if(load)
        {
            u32 first = mem_read(address, 4), second = mem_read(address + 4, 4);
            if(w)
                cpu_set_gpr(rn, offsetAddress);
            cpu_set_gpr(rt, first);
            cpu_set_gpr(rt2, second);
        }
        else
        {
            mem_write(address, 4, cpu_get_gpr(rt));
            mem_write(address + 4, 4, cpu_get_gpr(rt2));
            if(w)
                cpu_set_gpr(rn, offsetAddress);
        }
        return 3;
    }

    u32 size, load, rd = 16, address;
    if(op1 == 0)
    {
        // LDREX, STREX (word, imm8 << 2 offset; STREX status register in hw2[11:8])
        size = 4;
        load = (op2 == 1);
        if(!load)
            rd = BITS(hw2, 11, 8);
        address = cpu_get_gpr(rn) + (BITS(hw2, 7, 0) << 2);
    }
    else if(op2 == 1 && (op3 == 0x0 || op3 == 0x1))
    {
        // TBB, TBH: branch forward by twice the table entry
        u32 rm = BITS(hw2, 3, 0);
        u32 base = cpu_get_gpr(rn);
        u32 entry = (op3 == 0x0) ? mem_read(base + cpu_get_gpr(rm), 1)
                                 : mem_read(base + (cpu_get_gpr(rm) << 1), 2);
        branch_write_pc(cpu_get_pc() + 2 * entry);
        return TIMING_M3_TB;
    }
    else if(op3 == 0x4 || op3 == 0x5)
    {
        // LDREXB, LDREXH, STREXB, STREXH (no offset; STREXB/H status register in hw2[3:0])
        size = (op3 == 0x4) ? 1 : 2;
        load = (op2 == 1);
        if(!load)
            rd = BITS(hw2, 3, 0);
        address = cpu_get_gpr(rn);
    }
    else
        return UNDEFINED(encoding);

    if(rt == GPR_PC || rt == GPR_SP || rn == GPR_PC || (!load && (rd == GPR_PC || rd == GPR_SP || rd == rn || rd == rt)))
        return UNPREDICTABLE(encoding);
    check_alignment(address, size, 1, load ? "ldrex" : "strex");

    // Exclusives pipeline like LDR (TRM: "LDREX and STREX can be pipelined exactly as LDR")
    u32 ticks = ls_timing(1, LS_IMM, rn, 16, load ? rt : rd, address, size);
    if(load)
    {
        cpu.exclusiveTagged = 1;
        cpu.exclusiveAddress = address;
        cpu_set_gpr(rt, mem_read(address, size));
    }
    else
    {
        // The store succeeds (status 0) only if the address is still tagged. A STREX that will
        // be rolled back does not write memory (see will_roll_back()).
        if(cpu.exclusiveTagged && cpu.exclusiveAddress == address)
        {
            if(!will_roll_back(ticks))
                mem_write(address, size, cpu_get_gpr(rt));
            cpu_set_gpr(rd, 0);
        }
        else
            cpu_set_gpr(rd, 1);
        cpu.exclusiveTagged = 0;
    }
    return ticks;
}

///--- 32-bit: branches and miscellaneous control ---------------------------///

static u32 read_special_register(u32 sysm, u32 encoding)
{
    int processStack = cpu_mode_is_thread() && (cpu.control & 0x2);

    if(sysm <= 7)
    {
        // xPSR variants: APSR unless SYSm[2], IPSR if SYSm[0]; EPSR reads as zero
        u32 value = 0;
        if(!(sysm & 0x4))
            value |= cpu.apsr & 0xF8000000;
        if(sysm & 0x1)
            value |= cpu_get_ipsr() & 0x1FF;
        return value;
    }
    switch(sysm)
    {
        case 8:  return processStack ? cpu.sp_main : cpu_get_sp();      // MSP
        case 9:  return processStack ? cpu_get_sp() : cpu.sp_process;   // PSP
        case 16: return cpu.primask & 0x1;
        case 17:
        case 18: return cpu.basepri & 0xFF;                             // BASEPRI, BASEPRI_MAX
        case 19: return cpu.faultmask & 0x1;
        case 20: return cpu.control & 0x3;                              // nPRIV, SPSEL
        default: return UNPREDICTABLE(encoding);
    }
}

static u32 write_special_register(u32 sysm, u32 mask, u32 value, u32 encoding)
{
    int processStack = cpu_mode_is_thread() && (cpu.control & 0x2);

    // Without the DSP extension the mask must be '10' (APSR.NZCVQ for the xPSR forms)
    if(mask != 0x2)
        return UNPREDICTABLE(encoding);

    if(sysm <= 7)
    {
        // IPSR and EPSR ignore writes
        if(!(sysm & 0x4))
            cpu.apsr = (cpu.apsr & ~0xF8000000) | (value & 0xF8000000);
        return 1;
    }
    switch(sysm)
    {
        case 8:  if(processStack) cpu.sp_main = value & ~0x3; else cpu_set_sp(value & ~0x3); break;
        case 9:  if(processStack) cpu_set_sp(value & ~0x3); else cpu.sp_process = value & ~0x3; break;
        case 16: cpu.primask = value & 0x1; break;
        case 17: cpu.basepri = value & 0xFF; break;
        case 18: if((value & 0xFF) != 0 && ((value & 0xFF) < cpu.basepri || cpu.basepri == 0))
                     cpu.basepri = value & 0xFF;
                 break;
        case 19: cpu.faultmask = value & 0x1; break;
        case 20:
        {
            u32 control = (cpu.control & ~0x1) | (value & 0x1);
            if(cpu_mode_is_thread())
            {
                // SPSEL selects the stack pointer in Thread mode: swap the banked SPs on a change
                if((value & 0x2) && !processStack)
                {
                    cpu.sp_main = cpu_get_sp();
                    cpu_set_sp(cpu.sp_process);
                }
                else if(!(value & 0x2) && processStack)
                {
                    cpu.sp_process = cpu_get_sp();
                    cpu_set_sp(cpu.sp_main);
                }
                control = (control & ~0x2) | (value & 0x2);
            }
            cpu.control = control;
            break;
        }
        default: return UNPREDICTABLE(encoding);
    }
    return 1;
}

// Branches and miscellaneous control, A5.3.4
static u32 t32_branch_misc(const u16 hw1, const u16 hw2, u32 encoding)
{
    u32 op = BITS(hw1, 10, 4), op1 = BITS(hw2, 14, 12);
    u32 s = BIT(hw1, 10), j1 = BIT(hw2, 13), j2 = BIT(hw2, 11);

    if((op1 & 0x5) == 0x0)
    {
        if((op & 0x38) != 0x38)
        {
            // B<cond>.W: SignExtend(S:J2:J1:imm6:imm11:0)
            u32 imm32 = signExtend32((s << 20) | (j2 << 19) | (j1 << 18) | (BITS(hw1, 5, 0) << 12) |
                                     (BITS(hw2, 10, 0) << 1), 21);
            if(!condition_passed(BITS(hw1, 9, 6)))
                return 1;
            branch_write_pc(cpu_get_pc() + imm32);
            return TIMING_BRANCH;
        }
        if((op & 0x7E) == 0x38)     // MSR
            return write_special_register(BITS(hw2, 7, 0), BITS(hw2, 11, 10), cpu_get_gpr(BITS(hw1, 3, 0)), encoding);
        if((op & 0x7E) == 0x3E)     // MRS
        {
            u32 rd = BITS(hw2, 11, 8);
            if(rd == GPR_SP || rd == GPR_PC)
                return UNPREDICTABLE(encoding);
            cpu_set_gpr(rd, read_special_register(BITS(hw2, 7, 0), encoding));
            return 1;
        }
        if(op == 0x3A)              // Hints: NOP, YIELD, WFE, WFI, SEV, DBG (all no-ops)
            return (BITS(hw2, 10, 8) == 0) ? 1 : UNDEFINED(encoding);
        if(op == 0x3B)              // CLREX, DSB, DMB, ISB
        {
            switch(BITS(hw2, 7, 4))
            {
                case 0x2: v7m_clear_exclusive(); return 1;
                case 0x4:
                case 0x5: return 1;                         // DSB, DMB: 1 + B, B = 0
                case 0x6: return 1 + TIMING_M3_P;           // ISB: 1 + B, B = a pipeline refill
                default:  return UNDEFINED(encoding);
            }
        }
        return UNDEFINED(encoding);
    }

    if((op1 & 0x1) == 0)
        return UNDEFINED(encoding);     // UDF, BLX (immediate): undefined in ARMv7-M

    // B.W (op1 0x1) and BL (op1 1x1): SignExtend(S:I1:I2:imm10:imm11:0), I = NOT(J XOR S)
    u32 i1 = !(j1 ^ s), i2 = !(j2 ^ s);
    u32 imm32 = signExtend32((s << 24) | (i1 << 23) | (i2 << 22) | (BITS(hw1, 9, 0) << 12) |
                             (BITS(hw2, 10, 0) << 1), 25);
    if(op1 & 0x4)
        cpu_set_lr(cpu_get_pc() | 0x1);     // Next instruction's address with bit 0 set
    branch_write_pc(cpu_get_pc() + imm32);
    return (op1 & 0x4) ? TIMING_BRANCH_LINK : TIMING_BRANCH;
}

///--- 32-bit decode, A5.3 ---------------------------------------------------///

static u32 execute32(const u16 hw1, const u16 hw2)
{
    u32 op1 = BITS(hw1, 12, 11), op2 = BITS(hw1, 10, 4);
    u32 encoding = ((u32)hw1 << 16) | hw2;

    diss_printf("%04X %04X\n", hw1, hw2);

    if(op1 == 0x1)
    {
        if((op2 & 0x64) == 0x00) return t32_load_store_multiple(hw1, hw2, encoding);   // 00xx0xx
        if((op2 & 0x64) == 0x04) return t32_dual_exclusive_table(hw1, hw2, encoding);  // 00xx1xx
        if((op2 & 0x60) == 0x20) return t32_dp_shifted_reg(hw1, hw2, encoding);        // 01xxxxx
        return UNDEFINED(encoding);                                                     // Coprocessor
    }
    if(op1 == 0x2)
    {
        if(BIT(hw2, 15))          return t32_branch_misc(hw1, hw2, encoding);
        if((op2 & 0x20) == 0x00)  return t32_dp_modified_imm(hw1, hw2, encoding);       // x0xxxxx
        return t32_dp_plain_imm(hw1, hw2, encoding);                                    // x1xxxxx
    }
    if((op2 & 0x71) == 0x00)      return t32_load_store_single(hw1, hw2, encoding);     // Store, 000xxx0
    if((op2 & 0x61) == 0x01 && (op2 & 0x67) != 0x07)
                                  return t32_load_store_single(hw1, hw2, encoding);     // Load, 00xxzz1
    if((op2 & 0x70) == 0x20)      return t32_dp_register(hw1, hw2, encoding);           // 010xxxx
    if((op2 & 0x78) == 0x30)      return t32_multiply(hw1, hw2, encoding);              // 0110xxx
    if((op2 & 0x78) == 0x38)      return t32_long_multiply(hw1, hw2, encoding);         // 0111xxx
    return UNDEFINED(encoding);                                                         // Coprocessor
}

///--- Entry point -------------------------------------------------------------///

u32 v7m_execute(const u16 hw1)
{
    u16 hw2 = 0;
    int inITBlock = (cpu.itstate & 0xF) != 0;
    u32 ticks;

    // A load/store can only pipeline behind the instruction immediately before it
    pipePrevLoad = pipeNextLoad;
    pipePrevRt = pipeNextRt;
    pipeNextLoad = 0;

    u32 size = insn_size(hw1);
    if(size == 4)
        simLoadInsn(cpu_get_pc() - 0x2, &hw2);

    if(inITBlock)
    {
        // The condition comes from the IT state, which advances before the instruction runs
        // (an exception return inside the block restores its own IT state)
        u32 cond = cpu.itstate >> 4;
        if((cpu.itstate & 0x7) == 0)
            cpu.itstate = 0;
        else
            cpu.itstate = (cpu.itstate & 0xE0) | ((cpu.itstate << 1) & 0x1F);

        if(!condition_passed(cond))
        {
            prevFoldable = 0;
            return 1;
        }
    }

    ticks = (size == 4) ? execute32(hw1, hw2) : execute16(hw1, inITBlock);
    prevFoldable = (size == 2) && !takenBranch;
    return ticks;
}

#else
// ARMv6-M build: nothing here (ISO C does not allow an empty translation unit)
typedef int exmemwb_v7m_unused;
#endif
