#include <stdlib.h>
#include "exmemwb.h"

// Clear pending exception after handled
// Used for watchdog timer exception
void check_except(void)
{
  int i;

  for(i=0; i<32; i++)
  {
    if(((cpu_get_except() >> i)&1) == 1)
    {
      except_enter(i);
      cpu_clear_except(i);
    }
  }
}

#if ARMV8M_BASE
// ARMv8-M exception entry without the Security Extension or floating point (Arm DDI 0553B.z,
// PushStack() and ExceptionTaken()): the 8-word frame goes on the current stack, aligned to 8
// bytes (RETPSR.SPREALIGN records the adjustment), and LR gets EXC_RETURN 0xFFFFFFB0 with
// Mode (bit 3, 1 = Thread) and SPSEL (bit 2, 1 = process stack). The handler runs in Handler mode
// on the main stack. Entry clears the local exclusive monitor. Bit 0 of the vector sets EPSR.T: if it
// is 0, the handler's first instruction faults (simFetchInsn() in sim_support.c).
void except_enter(const u32 exceptID)
{
    int fromThread = cpu_mode_is_thread();
    int fromProcess = fromThread && (cpu.control & 0x2);
    u32 sp = cpu_get_sp();
    u32 frameAlign = (sp & 0x4) >> 2;
    u32 frame = (sp - 0x20) & ~0x4;

    simStoreData(frame + 0x00, cpu_get_gpr(0));
    simStoreData(frame + 0x04, cpu_get_gpr(1));
    simStoreData(frame + 0x08, cpu_get_gpr(2));
    simStoreData(frame + 0x0C, cpu_get_gpr(3));
    simStoreData(frame + 0x10, cpu_get_gpr(12));
    simStoreData(frame + 0x14, cpu_get_lr());
    simStoreData(frame + 0x18, cpu_get_pc() - 0x4);    // Return address
    // RETPSR: the flags, SPREALIGN, the Thumb bit and the interrupted exception number
    simStoreData(frame + 0x1C, (cpu_get_apsr() & 0xF8000000) | (cpu.espr & ESPR_T) | (frameAlign << 9) |
                               (cpu_get_ipsr() & 0x1FF));
    cpu_set_sp(frame);

    cpu_set_lr(0xFFFFFFB0 | (fromThread << 3) | (fromProcess << 2));

    // The handler uses the main stack: bank the process stack pointer
    if(fromProcess)
    {
        cpu.sp_process = cpu_get_sp();
        cpu_set_sp(cpu.sp_main);
    }
    cpu_mode_handler();
    cpu_set_ipsr(exceptID);
    cpu_stack_use_main();
    v8mb_clear_exclusive();

    u32 handlerAddress = 0;
    simLoadData(exceptID << 2, &handlerAddress);
    cpu.espr = (handlerAddress & 0x1) ? ESPR_T : 0;
    cpu_set_pc(handlerAddress);
    takenBranch = 1;
}

// Exception return (ExceptionReturn() and PopStack()): EXC_RETURN must be 0xFFFFFFB0 with any Mode
// and SPSEL, except Handler mode with the process stack. The return address's bit 0 is ignored
// (BranchTo()), and EPSR.T comes from RETPSR: if it is 0, the next instruction faults.
void except_exit(const u32 pType)
{
    if((pType & 0xFFFFFFF3) != 0xFFFFFFB0 || (pType & 0xC) == 0x4)
    {
        fprintf(stderr, "Error: Invalid exception return 0x%08X at 0x%08X\n", pType, cpu_get_pc() - 0x4);
        sim_exit(1);
    }

    if(pType & 0x8)
        cpu_mode_thread();
    else
        cpu_mode_handler();
    if(pType & 0x4)
    {
        // Return to the process stack: bank the main stack pointer
        cpu.sp_main = cpu_get_sp();
        cpu_set_sp(cpu.sp_process);
        cpu_stack_use_process();
    }
    else
        cpu_stack_use_main();

    u32 frame = cpu_get_sp();
    u32 value;
    simLoadData(frame + 0x00, &value); cpu_set_gpr(0, value);
    simLoadData(frame + 0x04, &value); cpu_set_gpr(1, value);
    simLoadData(frame + 0x08, &value); cpu_set_gpr(2, value);
    simLoadData(frame + 0x0C, &value); cpu_set_gpr(3, value);
    simLoadData(frame + 0x10, &value); cpu_set_gpr(12, value);
    simLoadData(frame + 0x14, &value); cpu_set_lr(value);
    simLoadData(frame + 0x18, &value); cpu_set_pc(value);
    simLoadData(frame + 0x1C, &value);
    cpu_set_sp((frame + 0x20) | ((value >> 7) & 0x4));        // Undo SPREALIGN
    cpu_set_apsr(value & 0xF8000000);
    cpu_set_ipsr(value & 0x1FF);
    cpu.espr = value & ESPR_T;
    v8mb_clear_exclusive();
    takenBranch = 1;
}

#else
// Exception entry (ARMv6-M ARM PushStack() and ExceptionTaken()). The 8-word frame goes on the
// active stack, 8-byte aligned: when SP is 4 modulo 8, the frame starts 4 bytes lower and bit 9 of
// the stacked xPSR (SPREALIGN) records it. The stacked xPSR also holds the flags, EPSR.T and the
// interrupted code's IPSR (0 in Thread mode); on ARMv7-M also Q and the IT state, which the
// handler starts without, and entry and return clear the exclusive monitor. LR gets EXC_RETURN, and
// the handler runs in Handler mode on the main stack with IPSR = exceptID. Bit 0 of the vector sets EPSR.T: if it is 0, the
// handler's first instruction faults (simFetchInsn() in sim_support.c).
void except_enter(const u32 exceptID)
{
    u32 sp = cpu_get_sp();
    u32 frameAlign = (sp >> 2) & 0x1;
    u32 frame = (sp - 0x20) & ~0x4;     // Simulated address of the 8-word exception frame

    simStoreData(frame + 0x00, cpu_get_gpr(0));
    simStoreData(frame + 0x04, cpu_get_gpr(1));
    simStoreData(frame + 0x08, cpu_get_gpr(2));
    simStoreData(frame + 0x0C, cpu_get_gpr(3));
    simStoreData(frame + 0x10, cpu_get_gpr(12));
    simStoreData(frame + 0x14, cpu_get_lr());
    simStoreData(frame + 0x18, cpu_get_pc() - 0x4);    // Return address
#if ARMV7M
    // xPSR: the flags (with Q), EPSR.T and the IT state (EPSR[26:25] and [15:10]), SPREALIGN, IPSR
    simStoreData(frame + 0x1C, (cpu_get_apsr() & 0xF8000000) | (cpu.espr & ESPR_T) |
                               ((cpu.itstate & 0x3) << 25) | ((cpu.itstate & 0xFC) << 8) |
                               (frameAlign << 9) | (cpu_get_ipsr() & 0x1FF));
    cpu.itstate = 0;            // The handler starts outside an IT block
    v7m_clear_exclusive();      // An exception removes the exclusive access tag
#else
    simStoreData(frame + 0x1C, (cpu_get_apsr() & 0xF0000000) | (cpu.espr & ESPR_T) |
                               (frameAlign << 9) | (cpu_get_ipsr() & 0x3F));
#endif
    cpu_set_sp(frame);

    // EXC_RETURN encodes the mode and stack to return to
    if(cpu_mode_is_handler())
        cpu_set_lr(0xFFFFFFF1);
    else if(cpu_stack_is_main())
        cpu_set_lr(0xFFFFFFF9);
    else
    {
        cpu_set_lr(0xFFFFFFFD);
        // The frame went on the process stack; the handler uses the main stack
        cpu.sp_process = cpu_get_sp();
        cpu_set_sp(cpu.sp_main);
    }

    // Put the cpu in exception handling mode
    u32 handlerAddress = 0;
    simLoadData(exceptID << 2, &handlerAddress);
    cpu_mode_handler();
    cpu_set_ipsr(exceptID);
    cpu_stack_use_main();
    cpu.espr = (handlerAddress & 0x1) ? ESPR_T : 0;
    cpu_set_pc(handlerAddress);
    
    // This counts as a branch
    takenBranch = 1;
}

// Exception return (ExceptionReturn() and PopStack()): BX or POP {..., PC} of an EXC_RETURN value
// in Handler mode. EXC_RETURN 0xFFFFFFF1 returns to Handler mode, 0xFFFFFFF9 to Thread mode on the
// main stack and 0xFFFFFFFD to Thread mode on the process stack; the frame is popped from that
// stack, undoing SPREALIGN, and the flags, IPSR and EPSR.T come from its xPSR (an EPSR.T of 0 makes
// the next instruction fault, simFetchInsn()). What the manual calls UNPREDICTABLE stops the simulation:
// any other EXC_RETURN value, a stacked return address with bit 0 set, and a return to Thread mode
// with a non-zero IPSR or to Handler mode with IPSR 0.
void except_exit(const u32 pType)
{
    u32 returningInsn = cpu_get_pc() - 0x4;     // The BX or POP that returns

    switch(pType)
    {
        case 0xFFFFFFF1:
            cpu_mode_handler();
            cpu_stack_use_main();
            break;
        case 0xFFFFFFF9:
            cpu_mode_thread();
            cpu_stack_use_main();
            break;
        case 0xFFFFFFFD:
            cpu_mode_thread();
            cpu_stack_use_process();
            // The frame is on the process stack: bank the main stack pointer
            cpu.sp_main = cpu_get_sp();
            cpu_set_sp(cpu.sp_process);
            break;
        default:
            fprintf(stderr, "Error: Invalid exception return 0x%08X at 0x%08X\n", pType, returningInsn);
            sim_exit(1);
    }

    // Restore registers
    u32 frame = cpu_get_sp();   // Simulated address of the 8-word exception frame
    u32 value;
    
    simLoadData(frame + 0x00, &value);
    cpu_set_gpr(0, value);
    
    simLoadData(frame + 0x04, &value);
    cpu_set_gpr(1, value);
    
    simLoadData(frame + 0x08, &value);
    cpu_set_gpr(2, value);
    
    simLoadData(frame + 0x0C, &value);
    cpu_set_gpr(3, value);
    
    simLoadData(frame + 0x10, &value);
    cpu_set_gpr(12, value);
    
    simLoadData(frame + 0x14, &value);
    cpu_set_lr(value);
    
    simLoadData(frame + 0x18, &value);
    if(value & 0x1)
    {
        fprintf(stderr, "Error: Stacked return address 0x%08X has bit 0 set, in the exception return at 0x%08X\n",
                value, returningInsn);
        sim_exit(1);
    }
    cpu_set_pc(value);
    
    // Special-purpose registers from the stacked xPSR
    u32 psr;
    simLoadData(frame + 0x1C, &psr);
    cpu_set_sp((frame + 0x20) | ((psr >> 7) & 0x4));  // Undo SPREALIGN (bit 9)
#if ARMV7M
    cpu_set_apsr(psr & 0xF8000000);                            // The flags, with Q
    cpu.itstate = ((psr >> 25) & 0x3) | ((psr >> 8) & 0xFC);   // EPSR.IT
    v7m_clear_exclusive();
#else
    cpu_set_apsr(psr & 0xF0000000);
#endif
    cpu_set_ipsr(psr);
    cpu.espr = psr & ESPR_T;

    if(cpu_mode_is_thread() != (cpu_get_ipsr() == 0))
    {
        fprintf(stderr, "Error: Exception return to %s mode with IPSR %u (EXC_RETURN 0x%08X) at 0x%08X\n",
                cpu_mode_is_thread() ? "Thread" : "Handler", cpu_get_ipsr(), pType, returningInsn);
        sim_exit(1);
    }

    takenBranch = 1;
}
#endif
