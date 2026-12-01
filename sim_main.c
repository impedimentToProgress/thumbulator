#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "exmemwb.h"
#include "except.h"
#include "decode.h"
#include "rsp-server.h"

// Debug checks that read the CPU state from before the current instruction (lastCPU in main())
#define ALWAYS_SAVE_CPU (VERIFY_BRANCHES_TAGGED || PRINT_CHECKPOINTS)

// Load a program image into the simulator's flash
static void fillState(const char *pFileName)
{
    FILE *fd;

    fd = fopen(pFileName, "r");

    // Check that the file opened correctly
    if(fd == NULL)
    {
        fprintf(stderr, "Error: Could not open file %s\n", pFileName);
        sim_exit(1);
    }

    size_t words = fread(&flash, sizeof(u32), sizeof(flash)/sizeof(u32), fd);

    if(ferror(fd))
    {
        fprintf(stderr, "Error: Could not read file %s\n", pFileName);
        sim_exit(1);
    }

    // Flash is full: anything left over would be silently dropped
    if(words == sizeof(flash)/sizeof(u32) && fgetc(fd) != EOF)
    {
        fprintf(stderr, "Error: %s is larger than flash (%u bytes)\n", pFileName, (unsigned)sizeof(flash));
        sim_exit(1);
    }

    fclose(fd);
}

struct CPU cpu;
struct SYSTICK systick;

void printStateDiff(const struct CPU * pState1, const struct CPU * pState2)
{
    int reg;
    for (reg = 0; reg < 13; ++reg)
    {
        if(pState1->gpr[reg] != pState2->gpr[reg])
            diff_printf("r%d:\t%8.8X to %8.8X\n", reg, pState1->gpr[reg], pState2->gpr[reg]);
    }
    
    if(pState1->gpr[13] != pState2->gpr[13])
        diff_printf("SP:\t%8.8X to %8.8X\n", pState1->gpr[13], pState2->gpr[13]);
    
    if(pState1->gpr[14] != pState2->gpr[14])
        diff_printf("LR:\t%8.8X to %8.8X\n", pState1->gpr[14], pState2->gpr[14]);
    
    if(pState1->gpr[15] != pState2->gpr[15])
        diff_printf("PC:\t%8.8X to %8.8X\n", pState1->gpr[15], pState2->gpr[15]);

    if((pState1->apsr & FLAG_Z_MASK) != (pState2->apsr & FLAG_Z_MASK))
        diff_printf("Z:\t%d\n", cpu_get_flag_z());
    if((pState1->apsr & FLAG_N_MASK) != (pState2->apsr & FLAG_N_MASK))
        diff_printf("N:\t%d\n", cpu_get_flag_n());
    if((pState1->apsr & FLAG_C_MASK) != (pState2->apsr & FLAG_C_MASK))
        diff_printf("C:\t%d\n", cpu_get_flag_c());
    if((pState1->apsr & FLAG_V_MASK) != (pState2->apsr & FLAG_V_MASK))
        diff_printf("V:\t%d\n", cpu_get_flag_v());

}

void printState(void)
{
    int reg;
    
    for(reg = 0; reg < 13; ++reg)
        printf("R%d:\t%08X\n", reg, cpu.gpr[reg]);

    printf("R%d:\t%08X\n", 13, cpu.gpr[13] & 0xFFFFFFFC);
    printf("R%d:\t%08X\n", 14, cpu.gpr[14] & 0xFFFFFFFC);
    printf("Z:\t%d\n", cpu_get_flag_z());
    printf("N:\t%d\n", cpu_get_flag_n());
    printf("C:\t%d\n", cpu_get_flag_c());
    printf("V:\t%d\n", cpu_get_flag_v());
}

void sim_exit(int i)
{
  if(cpu.debug)
  {
    rsp.stalled = cpu.debug;
    rsp_trap(); 

    if(i != 0)
      fprintf(stderr, "Simulator exiting due to error...\n");
    
    while(rsp.stalled)
      handle_rsp();
  }

  exit(i);
}


int main(int argc, char *argv[])
{
    char *file = 0;
    int debug = 0;
    
    if(argc < 2)
    {
        fprintf(stderr, "Usage: %s [-g] memory_file\n", argv[0]);
        return 1;
    }

    if(argc == 2)
      file = argv[1];
    else if(0 == strncmp("-g", argv[1], strlen("-g")))
    {
      file = argv[2];
      debug = 1;
    }


    fprintf(stderr, "Simulating file %s\n", file);
    fprintf(stderr, "Flash start:\t0x%8.8X\n", FLASH_START);
    fprintf(stderr, "Flash end:\t0x%8.8X\n", (FLASH_START + FLASH_SIZE));
    fprintf(stderr, "Ram start:\t0x%8.8X\n", RAM_START);
    fprintf(stderr, "Ram end:\t0x%8.8X\n", (RAM_START + RAM_SIZE));

    // Reset memory, then load program to memory
    memset(ram, 0, sizeof(ram));
    memset(flash, 0, sizeof(flash));
    fillState(file);
    
    // Initialize CPU state
    cpu_reset();
    cpu.debug = debug;
    
    // PC seen is PC + 4
    cpu_set_pc(cpu_get_pc() + 0x4);

    if(cpu.debug){
    rsp_init();
    while(rsp.stalled)
      handle_rsp();
    }

    // Execute the program
    // Simulation will terminate when it executes insn == 0xBFAA
#if RATCHET_CLANK
    bool addToWasted = 0;
#endif
    // CPU state from before the current instruction, valid only when savedCPU is set
    struct CPU lastCPU = {0};
    while(1)
    {
        u16 insn;
        takenBranch = 0;
        
        if(PRINT_ALL_STATE)
        {
            printf("%08X\n", cpu_get_pc() - 0x3);
            printState();
        }

 
        // Back up the CPU state, but only when something below can read it: the state diff, the
        // rollback for a watchdog exception (armed watchdog, or an exception still pending) or a
        // debug check. Copying it before every instruction is a large part of the per-instruction cost.
        const bool savedCPU = ALWAYS_SAVE_CPU || PRINT_STATE_DIFF || wdt_seed || cpu_get_except();
        if(savedCPU)
            memcpy(&lastCPU, &cpu, sizeof(struct CPU));
        
        #if THUMB_CHECK
          if((cpu_get_pc() & 0x1) == 0)
          {
              fprintf(stderr, "ERROR: PC moved out of thumb mode: %08X\n", (cpu_get_pc() - 0x4));
              sim_exit(1);
          }
        #endif
        
        simLoadInsn(cpu_get_pc() - 0x4, &insn);
        diss_printf("%04X\n", insn);
        
        decode(insn);
        exwbmem(insn);

        // Print any differences caused by the last instruction (none for the instruction that
        // turned PRINT_STATE_DIFF on: there is no saved state to compare against)
        if(PRINT_STATE_DIFF && savedCPU)
            printStateDiff(&lastCPU, &cpu);

        // An exception (only the watchdog raises one) is taken by rolling the CPU back to before
        // this instruction, which runs again when the handler returns. If this instruction armed
        // the watchdog and reached its count, there is no saved state: the exception stays pending
        // and is taken after the next instruction, which is rolled back instead.
        if (savedCPU && cpu_get_except() != 0)
        {
          lastCPU.exceptmask = cpu.exceptmask;
          memcpy(&cpu, &lastCPU, sizeof(struct CPU));
          check_except();
        }
       
        // Hacky way to advance PC if no jumps: past this instruction, 2 or 4 bytes
        if(!takenBranch)
        {
          #if VERIFY_BRANCHES_TAGGED
            if(cpu_get_pc() != lastCPU.gpr[15])
            {
                fprintf(stderr, "Error: Break in control flow not accounted for\n");
                sim_exit(1);
            }
          #endif
          cpu_set_pc(cpu_get_pc() + insn_size(insn));
        }
        else
            cpu_set_pc(cpu_get_pc() + 0x4);

#if RATCHET_CLANK
        // Ratchet checkpoint tracking: checkpoint and restore costs, hard-coded checkpoint addresses
        if(((cpu_get_pc() - 6)&0xfffffffe) == addrOfCP)
          cyclesSinceCP = 0;

        unsigned cp_addr = (cpu.gpr[15] - 4) & (~0x1);
        switch(cp_addr) {
          case 0x000000d8:
          case 0x000000f0:
          case 0x00000102:
          case 0x00000116:
          case 0x0000012a:
          case 0x0000013e:
          case 0x00000152:
          case 0x00000168:
          case 0x00000180:
          case 0x0000019c:
            #if MEM_COUNT_INST
              cp_count++;
            #endif
            reportAndReset(0);
            #if PRINT_CHECKPOINTS
              fprintf(stderr, "%08X: CP: %llu, Caller: %08X\n", cp_addr, (unsigned long long)cycleCount, (lastCPU.gpr[15] - 4) & ~0x1);
            #endif
            break;
          default:
            break;
        }

        if(addToWasted)
        {
          addToWasted = 0;
          wastedCycles += cyclesSinceCP; 
          cyclesSinceCP = 0;
        }

        if(((cpu_get_pc() - 4)&0xfffffffe) == addrOfRestoreCP)
          addToWasted = 1;
#endif  // RATCHET_CLANK

      // Wait for commands from GDB
      if(debug){
      rsp_check_stall();

      while(rsp.stalled)
        handle_rsp();
      }
    }

    return 0;
}
