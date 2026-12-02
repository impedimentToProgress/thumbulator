#include <stdlib.h>
#include "exmemwb.h"
#include "decode.h"
#include "except.h"

u16 insn;

#if HOOK_GPR_ACCESSES
    u32 cpu_get_gpr(u32 gpr)
    {
        gprReadHooks[gpr]();
        return cpu.gpr[gpr];
    }

    void cpu_set_gpr(u32 gpr, u32 value)
    {
        gprWriteHooks[gpr]();
        cpu.gpr[gpr] = value;
    }
#endif

void do_cflag(u32 a, u32 b, u32 carry)
{
	u32 result;
    
	result = (a & 0x7FFFFFFF) + (b & 0x7FFFFFFF) + carry;  //carry in
	result  = (result >> 31) + (a >> 31) + (b >> 31);   //carry out
	cpu_set_flag_c(result >> 1);
}

u32 adcs(void);
u32 adds_i3(void);
u32 adds_i8(void);
u32 adds_r(void);
u32 add_r(void);
u32 add_sp(void);
u32 adr(void);
u32 subs_i3(void);
u32 subs_i8(void);
u32 subs(void);
u32 sub_sp(void);
u32 sbcs(void);
u32 rsbs(void);
u32 muls(void);
u32 cmn(void);
u32 cmp_i(void);
u32 cmp_r(void);
u32 tst(void);
u32 b(void);
u32 b_c(void);
u32 blx(void);
u32 bx(void);
u32 bl(void);
u32 ands(void);
u32 bics(void);
u32 eors(void);
u32 orrs(void);
u32 mvns(void);
u32 asrs_i(void);
u32 asrs_r(void);
u32 lsls_i(void);
u32 lsrs_i(void);
u32 lsls_r(void);
u32 lsrs_r(void);
u32 rors(void);
u32 ldm(void);
u32 stm(void);
u32 pop(void);
u32 push(void);
u32 ldr_i(void);
u32 ldr_sp(void);
u32 ldr_lit(void);
u32 ldr_r(void);
u32 ldrb_i(void);
u32 ldrb_r(void);
u32 ldrh_i(void);
u32 ldrh_r(void);
u32 ldrsb_r(void);
u32 ldrsh_r(void);
u32 str_i(void);
u32 str_sp(void);
u32 str_r(void);
u32 strb_i(void);
u32 strb_r(void);
u32 strh_i(void);
u32 strh_r(void);
u32 movs_i(void);
u32 mov_r(void);
u32 movs_r(void);
u32 sxtb(void);
u32 sxth(void);
u32 uxtb(void);
u32 uxth(void);
u32 rev(void);
u32 rev16(void);
u32 revsh(void);
u32 breakpoint(void);
u32 cps(void);
u32 mrs(void);
u32 msr(void);
u32 barrier(void);

u32 exmemwb_error(void)
{
    if(insn_size(insn) == 4)
        fprintf(stderr, "Error: Unsupported instruction 0x%04X %04X at 0x%08X: Unable to execute\n", insn, decoded.insn2, cpu_get_pc() - 0x4);
    else
        fprintf(stderr, "Error: Unsupported instruction 0x%04X at 0x%08X: Unable to execute\n", insn, cpu_get_pc() - 0x4);
    sim_exit(1);
    return 0;
}

// Execute functions that require more opcode bits than the first 6
u32 (* executeJumpTable6[2])(void) = { \
    adds_r, /* 060 - 067 */            \
    subs    /* 068 - 06F */            \
};

u32 entry6(void)
{
    return executeJumpTable6[(insn >> 9) & 0x1]();
}

u32 (* executeJumpTable7[2])(void) = { \
    adds_i3, /* (070 - 077) */         \
    subs_i3  /* (078 - 07F) */         \
};

u32 entry7(void)
{
    return executeJumpTable7[(insn >> 9) & 0x1]();
}

u32 (* executeJumpTable16[16])(void) = { \
    ands,                                \
    eors,                                \
    lsls_r,                              \
    lsrs_r,                              \
    asrs_r,                              \
    adcs,                                \
    sbcs,                                \
    rors,                                \
    tst,                                 \
    rsbs,                                \
    cmp_r,                               \
    cmn,                                 \
    orrs,                                \
    muls,                                \
    bics,                                \
    mvns                                 \
};

u32 entry16(void)
{
    return executeJumpTable16[(insn >> 6) & 0xF]();
}

u32 (* executeJumpTable17[8])(void) = { \
    add_r, /* (110 - 113) */            \
    add_r,                              \
    cmp_r, /* (114 - 117) */            \
    cmp_r,                              \
    mov_r, /* (118 - 11B) */            \
    mov_r,                              \
    bx,    /* (11C - 11D) */            \
    blx    /* (11E - 11F) */            \
};

u32 entry17(void)
{
    return executeJumpTable17[(insn >> 7) & 0x7]();
}

u32 (* executeJumpTable20[2])(void) = { \
    str_r, /* (140 - 147) */            \
    strh_r /* (148 - 14F) */            \
};

u32 entry20(void)
{
    return executeJumpTable20[(insn >> 9) & 0x1]();
}

u32 (* executeJumpTable21[2])(void) = { \
    strb_r, /* (150 - 157) */           \
    ldrsb_r /* (158 - 15F) */           \
};

u32 entry21(void)
{
    return executeJumpTable21[(insn >> 9) & 0x1]();
}

u32 (* executeJumpTable22[2])(void) = { \
    ldr_r, /* (160 - 167) */            \
    ldrh_r /* (168 - 16F) */            \
};

u32 entry22(void)
{
    return executeJumpTable22[(insn >> 9) & 0x1]();
}

u32 (* executeJumpTable23[2])(void) = { \
    ldrb_r, /* (170 - 177) */           \
    ldrsh_r /* (178 - 17F) */           \
};

u32 entry23(void)
{
    return executeJumpTable23[(insn >> 9) & 0x1]();
}

u32 (* executeJumpTable44[16])(void) = { \
    add_sp, /* (2C0 - 2C1) */            \
    add_sp,                              \
    sub_sp, /* (2C2 - 2C3) */            \
    sub_sp,                              \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    sxth,                                \
    sxtb,                                \
    uxth,                                \
    uxtb,                                \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error                        \
};

u32 entry44(void)
{
    return executeJumpTable44[(insn >> 6) & 0xF]();
}

// 1011_010x is PUSH; 1011_0110_011x is CPS; the rest of 1011_01 is undefined
u32 entry45(void)
{
    if((insn & 0x0600) == 0x0400)
        return push();
    if((insn & 0xFFE8) == 0xB660)
        return cps();
    return exmemwb_error();
}

u32 (* executeJumpTable46[16])(void) = { \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    rev,                                 \
    rev16,                               \
    exmemwb_error,                       \
    revsh,                               \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error,                       \
    exmemwb_error                        \
};

u32 entry46(void)
{
    return executeJumpTable46[(insn >> 6) & 0xF]();
}

u32 (* executeJumpTable47[2])(void) = { \
    pop,       /* (2F0 - 2F7) */        \
    breakpoint /* (2F8 - 2FB) */        \
};

u32 entry47(void)
{
    return executeJumpTable47[(insn >> 9) & 0x1]();
}

u32 entry55(void)
{
    if((insn & 0x0300) != 0x0300)
        return b_c();
    
    if(insn == 0xDF01)
    {
        printf("Program exit after\n\t%llu ticks\n\t%llu instructions\n", (unsigned long long)cycleCount, (unsigned long long)insnCount);
        #if MEM_COUNT_INST
            printf("Loads: %u\nStores: %u\nCheckpoints: %u\n", load_count, store_count, cp_count);
        #endif
        sim_exit(0);
    }
    
    return exmemwb_error();
}

// 32-bit instructions whose first halfword is 1111_0xxx_xxxx_xxxx (table entries 60 and 61): the
// branch and miscellaneous control group (ARMv6-M ARM A5.3). decode_t32() has loaded the
// second halfword. ARMv6-M has BL, MSR, MRS, DSB, DMB and ISB here; everything else is undefined.
u32 entry60(void)
{
    const u16 insn2 = decoded.insn2;

    if((insn2 & 0xD000) == 0xD000)
        return bl();
    if((insn & 0xFFF0) == 0xF380 && (insn2 & 0xF300) == 0x8000)
        return msr();
    if(insn == 0xF3EF && (insn2 & 0xF000) == 0x8000)
        return mrs();
    if(insn == 0xF3BF && (insn2 & 0xFF00) == 0x8F00)
    {
        switch((insn2 >> 4) & 0xF)
        {
            case 0x4:   // DSB
            case 0x5:   // DMB
            case 0x6:   // ISB
                return barrier();
            default:
                break;
        }
    }
    return exmemwb_error();
}

u32 (* executeJumpTable[64])(void) = { \
    lsls_i,\
    lsls_i,\
    lsrs_i,\
    lsrs_i,\
    asrs_i,\
    asrs_i,\
    entry6, /* 6 */ \
    entry7, /* 7 */ \
    movs_i,\
    movs_i,\
    cmp_i,\
    cmp_i,\
    adds_i8,\
    adds_i8,\
    subs_i8,\
    subs_i8,\
    entry16, /* 16 */ \
    entry17, /* 17 */ \
    ldr_lit,\
    ldr_lit,\
    entry20, /* 20 */ \
    entry21, /* 21 */ \
    entry22, /* 22 */ \
    entry23, /* 23 */ \
    str_i,\
    str_i,\
    ldr_i,\
    ldr_i,\
    strb_i,\
    strb_i,\
    ldrb_i,\
    ldrb_i,\
    strh_i,\
    strh_i,\
    ldrh_i,\
    ldrh_i,\
    str_sp,\
    str_sp,\
    ldr_sp,\
    ldr_sp,\
    adr,\
    adr,\
    add_sp,\
    add_sp,\
    entry44, /* 44 */ \
    entry45, /* 45 */ \
    entry46, /* 46 */ \
    entry47, /* 47 */ \
    stm,\
    stm,\
    ldm,\
    ldm,\
    b_c,\
    b_c,\
    b_c,\
    entry55, /* 55 */ \
    b,\
    b,\
    exmemwb_error,\
    exmemwb_error,\
    entry60, /* 60: BL, MSR, MRS, DSB, DMB, ISB */ \
    entry60, /* 61 */ \
    exmemwb_error,\
    exmemwb_error\
};

void exwbmem(const u16 pInsn)
{
    ++insnCount;
    insn = pInsn;
    
#if ARMV7M
    unsigned int insnTicks = v7m_execute(pInsn);
#elif ARMV8M_BASE
    unsigned int insnTicks = v8mb_execute(pInsn);
#else
    unsigned int insnTicks = executeJumpTable[pInsn >> 10]();
#endif
    INCREMENT_CYCLES(insnTicks);
    
    // Update the systick unit and look for resets
    if(systick.control & 0x1)
    {
        if(insnTicks >= systick.value)
        {
            // Ignore resets due to reads
            if(systick.value > 0)
                systick.control |= 0x00010000;
            
            systick.value = systick.reload - insnTicks + systick.value;
        }
        else
            systick.value -= insnTicks;
    }
}
