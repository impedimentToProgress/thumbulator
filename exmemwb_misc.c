#include <stdlib.h>
#include "exmemwb.h"
#include "decode.h"

extern u16 insn;   // Current instruction, set by exwbmem()

// BKPT (0xBExx) and the hints (0xBFxx): NOP, YIELD, WFE, WFI, SEV.
// All execute as no-ops: GDB breakpoints use RSP matchpoints rather than BKPT,
// and there are no events or interrupts to wait for. Cycle counts are the same
// on Cortex-M0 and M0+ (table 3-1): 2 for WFE and WFI, excluding time spent
// waiting, and 1 for the others. BKPT's cost on hardware depends on the debug
// configuration (it halts or escalates to HardFault), so it is charged as a NOP.
u32 breakpoint(void)
{
    switch(insn)
    {
        case 0xBF20:    // WFE
        case 0xBF30:    // WFI
            return 2;
        default:        // BKPT, NOP, YIELD, SEV
            return 1;
    }
}

/*
int handle_bkpt(unsigned int bp, unsigned int arg)
{
	int r = 1;
	FILE *f;
	int s, e, n;
	unsigned int sp;

	sp = read_register(13);
	switch (arg) {
		case 0x18:
			fprintf(stderr, "Exiting.\n");
			break;
		case 0x80:
			s = read32(sp + 8);
			e = read32(sp + 4);
			fprintf(stderr, "Dumping from %08X to %08X...\n",
					s, e);
			f = fopen(output_file_name, "wb");
			while (s != e) {
				n = read32(s);
				fwrite(&n, 4, 1, f);
				s += 4;
			}
			fclose(f);
			write_register(13, sp + 12);
			r = 0;
			break;
		default:
			fprintf(stderr, "bkpt 0x%02X %08X\n", bp, arg);
			break;
	}
	return r;
}*/

// CPSIE/CPSID i: clear/set PRIMASK. Neither masks thumbulator's only exception
// (the watchdog), so this only changes what MRS PRIMASK reads. Unprivileged code
// cannot change PRIMASK: CPS then does nothing.
u32 cps(void)
{
    u32 disable = (insn >> 4) & 0x1;

    diss_printf("cps%s %s%s\n", disable ? "id" : "ie", (insn & 0x2) ? "i" : "", (insn & 0x1) ? "f" : "");

    if(!cpu_is_privileged())
        return 1;
    if(insn & 0x2)
        cpu.primask = disable;
#if ARMV7M
    if(insn & 0x1)
        cpu.faultmask = disable;
#endif

    return 1;
}

///--- Special registers and barriers (32-bit) ---------------------------///

u32 exmemwb_error(void);    // exmemwb.c: stops on an unsupported instruction

// MRS Rd, <spec_reg>: SYSm 0-3 and 5-7 read the xPSR views (APSR, IAPSR, EAPSR, XPSR, IPSR, EPSR,
// IEPSR; the EPSR reads as zero), 8 MSP, 9 PSP, 16 PRIMASK and 20 CONTROL. Unprivileged code reads
// the stack pointers and PRIMASK as zero. Rd = SP or PC, or any other SYSm, is UNPREDICTABLE and
// stops the simulation.
u32 mrs(void)
{
    u32 sysm = decoded.imm;
    u32 value = 0;

    if(decoded.rD == GPR_SP || decoded.rD == GPR_PC)
        return exmemwb_error();

    switch(sysm)
    {
        case 0: case 1: case 2: case 3:     // APSR, IAPSR, EAPSR, XPSR
        case 5: case 6: case 7:             // IPSR, EPSR, IEPSR
            if(sysm & 0x1)
                value |= cpu_get_ipsr() & 0x3F;
            if(!(sysm & 0x4))
                value |= cpu_get_apsr() & 0xF0000000;
            break;
        case 8:     // MSP
            if(cpu_is_privileged())
                value = cpu_stack_is_process() ? cpu.sp_main : cpu_get_sp();
            break;
        case 9:     // PSP
            if(cpu_is_privileged())
                value = cpu_stack_is_process() ? cpu_get_sp() : cpu.sp_process;
            break;
        case 16:    // PRIMASK
            if(cpu_is_privileged())
                value = cpu.primask & 0x1;
            break;
        case 20:    // CONTROL
            value = cpu.control & (CONTROL_SPSEL | CONTROL_NPRIV);
            break;
        default:
            return exmemwb_error();
    }

    diss_printf("mrs r%u, #%u\n", decoded.rD, sysm);

    cpu_set_gpr(decoded.rD, value);
    return TIMING_SYSTEM;
}

// CONTROL: nPRIV, and SPSEL in Thread mode only (Handler mode always uses the main stack). Changing
// SPSEL swaps the active stack pointer with its banked copy.
static void write_control(u32 value)
{
    u32 control = (cpu.control & ~CONTROL_NPRIV) | (value & CONTROL_NPRIV);

    if(cpu_mode_is_thread())
    {
        if((value & CONTROL_SPSEL) && cpu_stack_is_main())
        {
            cpu.sp_main = cpu_get_sp();
            cpu_set_sp(cpu.sp_process);
        }
        else if(!(value & CONTROL_SPSEL) && cpu_stack_is_process())
        {
            cpu.sp_process = cpu_get_sp();
            cpu_set_sp(cpu.sp_main);
        }
        control = (control & ~CONTROL_SPSEL) | (value & CONTROL_SPSEL);
    }
    cpu.control = control;
}

// MSR <spec_reg>, Rn: SYSm 0-3 write the APSR flags (N, Z, C, V), 5-7 (IPSR, EPSR) ignore the
// write, 8 MSP, 9 PSP, 16 PRIMASK, 20 CONTROL. Unprivileged code can write only the flags; its
// other writes are ignored. A mask other than '10', Rn = SP or PC, or any other SYSm, is
// UNPREDICTABLE and stops the simulation.
u32 msr(void)
{
    u32 sysm = decoded.imm;

    if(((decoded.insn2 >> 10) & 0x3) != 0x2 || decoded.rN == GPR_SP || decoded.rN == GPR_PC)
        return exmemwb_error();

    u32 value = cpu_get_gpr(decoded.rN);
    int privileged = cpu_is_privileged();

    switch(sysm)
    {
        case 0: case 1: case 2: case 3:     // APSR, IAPSR, EAPSR, XPSR
            cpu_set_apsr((cpu_get_apsr() & ~0xF0000000) | (value & 0xF0000000));
            break;
        case 5: case 6: case 7:             // IPSR, EPSR, IEPSR
            break;
        case 8:     // MSP
            if(privileged)
            {
                if(cpu_stack_is_process())
                    cpu.sp_main = value & ~0x3;
                else
                    cpu_set_sp(value & ~0x3);
            }
            break;
        case 9:     // PSP
            if(privileged)
            {
                if(cpu_stack_is_process())
                    cpu_set_sp(value & ~0x3);
                else
                    cpu.sp_process = value & ~0x3;
            }
            break;
        case 16:    // PRIMASK
            if(privileged)
                cpu.primask = value & 0x1;
            break;
        case 20:    // CONTROL
            if(privileged)
                write_control(value);
            break;
        default:
            return exmemwb_error();
    }

    diss_printf("msr #%u, r%u\n", sysm, decoded.rN);

    return TIMING_SYSTEM;
}

// DSB, DMB, ISB (any option). The simulator completes every memory access in program order and
// does not prefetch, so the barriers only take time.
u32 barrier(void)
{
    static const char *const names[] = { "dsb", "dmb", "isb" };

    diss_printf("%s #%u\n", names[((decoded.insn2 >> 4) & 0xF) - 0x4], decoded.insn2 & 0xF);

    return TIMING_SYSTEM;
}

///--- Move operations -------------------------------------------///

// MOVS - write an immediate to the destination register
u32 movs_i(void)
{
    diss_printf("movs r%u, #0x%02X\n", decoded.rD, decoded.imm);

    u32 opA = zeroExtend32(decoded.imm);
    cpu_set_gpr(decoded.rD, opA);

    do_nflag(opA);
    do_zflag(opA);

    return 1;
}

// MOV - copy the source register value to the destination register
u32 mov_r(void)
{
    diss_printf("mov r%u, r%u\n", decoded.rD, decoded.rM);

    u32 opA = (decoded.rM == GPR_PC) ? (cpu_get_pc() & ~0x1) : cpu_get_gpr(decoded.rM);

    if(decoded.rD == GPR_PC)
    {
        alu_write_pc(opA);
        return TIMING_PC_UPDATE;    // Writing the PC refills the pipeline
    }

    cpu_set_gpr(decoded.rD, opA);
    return 1;
}

// MOVS - copy the low source register value to the destination low register
u32 movs_r(void)
{
    diss_printf("movs r%u, r%u\n", decoded.rD, decoded.rM);
    
    u32 opA = cpu_get_gpr(decoded.rM);
    cpu_set_gpr(decoded.rD, opA);
    
    do_nflag(opA);
    do_zflag(opA);
    
    return 1;
}

///--- Bit twiddling operations -------------------------------------------///

// SXTB - Sign extend a byte to a word
u32 sxtb(void)
{
    diss_printf("sxtb r%u, r%u\n", decoded.rD, decoded.rM);

    u32 result = 0xFF & cpu_get_gpr(decoded.rM);
    result = (result & 0x80) != 0 ? (result | 0xFFFFFF00) : result;
    
    cpu_set_gpr(decoded.rD, result);
    
    return 1;
}

// SXTH - Sign extend a halfword to a word
u32 sxth(void)
{
    diss_printf("sxth r%u, r%u\n", decoded.rD, decoded.rM);
    
    u32 result = 0xFFFF & cpu_get_gpr(decoded.rM);
    result = (result & 0x8000) != 0 ? (result | 0xFFFF0000) : result;
    
    cpu_set_gpr(decoded.rD, result);
    
    return 1;
}

// UXTB - Extend a byte to a word
u32 uxtb(void)
{
    diss_printf("uxtb r%u, r%u\n", decoded.rD, decoded.rM);
    
    u32 result = 0xFF & cpu_get_gpr(decoded.rM);  
    cpu_set_gpr(decoded.rD, result);
    
    return 1;
}

// UXTH - Extend a halfword to a word
u32 uxth(void)
{
    diss_printf("uxth r%u, r%u\n", decoded.rD, decoded.rM);
    
    u32 result = 0xFFFF & cpu_get_gpr(decoded.rM);
    cpu_set_gpr(decoded.rD, result);
    
    return 1;
}

// REV - Reverse ordering of bytes in a word
u32 rev(void)
{
    diss_printf("rev r%u, r%u\n", decoded.rD, decoded.rM);

    u32 opA = cpu_get_gpr(decoded.rM);
    u32 result  = opA << 24;
	result |= (opA << 8) & 0xFF0000;
    result |= (opA >> 8) & 0xFF00;
	result |= (opA >> 24);

    cpu_set_gpr(decoded.rD, result);
    
    return 1;
}

// REV16 - Reverse ordering of bytes in a packed halfword
u32 rev16(void)
{
    diss_printf("rev16 r%u, r%u\n", decoded.rD, decoded.rM);
    
    u32 opA = cpu_get_gpr(decoded.rM);
    u32 result  = (opA << 8) & 0xFF000000;
	result |= (opA >> 8) & 0xFF0000;
    result |= (opA << 8) & 0xFF00;
	result |= (opA >> 8) & 0xFF;
    
    cpu_set_gpr(decoded.rD, result);
    
    return 1;
}

// REVSH - Reverse ordering of bytes in a signed halfword
u32 revsh(void)
{
    diss_printf("revsh r%u, r%u\n", decoded.rD, decoded.rM);
    
    u32 opA = cpu_get_gpr(decoded.rM);
    u32 result  = (opA & 0x80) != 0 ? (0xFFFFFF00 | opA) : (0xFF & opA);
    result <<= 8;
    result |= (opA >> 8) & 0xFF;
    
    cpu_set_gpr(decoded.rD, result);
    
    return 1;
}
