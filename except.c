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

// Exception entry (ARMv6-M ARM PushStack() and ExceptionTaken()). The 8-word frame goes on the
// active stack, 8-byte aligned: when SP is 4 modulo 8, the frame starts 4 bytes lower and bit 9 of
// the stacked xPSR (SPREALIGN) records it. The stacked xPSR also holds the flags, EPSR.T and the
// interrupted code's IPSR (0 in Thread mode). LR gets EXC_RETURN, and the handler runs in Handler
// mode on the main stack with IPSR = exceptID.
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
    simStoreData(frame + 0x18, (cpu_get_pc() - 0x4) & ~0x1);   // Return address, bit 0 clear
    simStoreData(frame + 0x1C, (cpu_get_apsr() & 0xF0000000) | (cpu.espr & ESPR_T) |
                               (frameAlign << 9) | (cpu_get_ipsr() & 0x3F));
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

    // The vector sets EPSR.T: hardware faults on the handler's first instruction if it is clear
    u32 handlerAddress = 0;
    simLoadData(exceptID << 2, &handlerAddress);
    if((handlerAddress & 0x1) == 0)
    {
        fprintf(stderr, "Error: Vector of exception %u is not a Thumb address: 0x%08X\n", exceptID, handlerAddress);
        sim_exit(1);
    }

    // Put the cpu in exception handling mode
    cpu_mode_handler();
    cpu_set_ipsr(exceptID);
    cpu_stack_use_main();
    cpu.espr = ESPR_T;
    cpu_set_pc(handlerAddress);
    
    // This counts as a branch
    takenBranch = 1;
}

// Exception return (ExceptionReturn() and PopStack()): BX or POP {..., PC} of an EXC_RETURN value
// in Handler mode. EXC_RETURN 0xFFFFFFF1 returns to Handler mode, 0xFFFFFFF9 to Thread mode on the
// main stack and 0xFFFFFFFD to Thread mode on the process stack; the frame is popped from that
// stack, undoing SPREALIGN, and the flags, IPSR and EPSR.T come from its xPSR. What the manual calls
// UNPREDICTABLE stops the simulation: any other EXC_RETURN value, and a return to Thread mode with a
// non-zero IPSR or to Handler mode with IPSR 0. So does a stacked EPSR.T of 0, which on hardware
// faults on the first instruction after the return.
void except_exit(const u32 pType)
{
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
            fprintf(stderr, "Error: Invalid exception return 0x%08X\n", pType);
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
    cpu_set_pc(value | 0x1);    // The PC register keeps the Thumb bit; EPSR.T is checked below
    
    // Special-purpose registers from the stacked xPSR
    u32 psr;
    simLoadData(frame + 0x1C, &psr);
    cpu_set_sp((frame + 0x20) | ((psr >> 7) & 0x4));  // Undo SPREALIGN (bit 9)
    cpu_set_apsr(psr & 0xF0000000);
    cpu_set_ipsr(psr);
    cpu.espr = psr & ESPR_T;

    if(cpu.espr == 0)
    {
        fprintf(stderr, "Error: Exception return with EPSR.T clear (stacked xPSR 0x%08X)\n", psr);
        sim_exit(1);
    }
    if(cpu_mode_is_thread() != (cpu_get_ipsr() == 0))
    {
        fprintf(stderr, "Error: Exception return to %s mode with IPSR %u (EXC_RETURN 0x%08X)\n",
                cpu_mode_is_thread() ? "Thread" : "Handler", cpu_get_ipsr(), pType);
        sim_exit(1);
    }

    takenBranch = 1;
}
