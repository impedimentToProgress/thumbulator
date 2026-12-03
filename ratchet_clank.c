// Ratchet and Clank (intermittent-computing research) instrumentation; see ratchet_clank.h.
// Compiled in only when RATCHET_CLANK is 1.
#include <stdlib.h>
#include "exmemwb.h"

#if RATCHET_CLANK

#if MEM_COUNT_INST
  u32 store_count = 0;
  u32 load_count = 0;
  u32 cp_count = 0;
#endif

#if REPORT_IDEM_BREAKS
// Clank: the RAM addresses of the current idempotent section that were read before being
// written, written before being read, and written after being read (conflicts)
struct ADDRESS_LIST {
    u32 address;
    struct ADDRESS_LIST *next;
};
typedef struct ADDRESS_LIST ADDRESS_LIST;

static ADDRESS_LIST addressReadBeforeWriteList = {0, NULL};
static ADDRESS_LIST addressWriteBeforeReadList = {0, NULL};
static ADDRESS_LIST addressConflictList = {0, NULL};
static int addressConflicts = 0;
static int addressConflictsStack = 0;
static int addressWrites = 0;
static int addressReads = 0;
static int insnsPerConflict = 0;

// Returns 1 if the passed list of addresses contains the passed
// address, returns 0 otherwise
static char containsAddress(const ADDRESS_LIST *pList, const u32 pAddress)
{
  if(pList->address == pAddress)
    return 1;

  if(pList->next == NULL)
    return 0;

  // Tail recursion FTW
  return containsAddress(pList->next, pAddress);
}

// Adds the passed address to the end of the list
// Returns 0 if already present, 1 if added to end
static char addAddress(ADDRESS_LIST *pList, const u32 pAddress)
{
  ADDRESS_LIST *temp = pList;
  ADDRESS_LIST *temp_prev;

  // Go to the end of the list
  do
  {
    if(temp->address == pAddress)
      return 0;
    temp_prev = temp;
    temp = temp->next;
  } while(temp != NULL);

  // Create a new entry and link to it
  temp_prev->next = malloc(sizeof(ADDRESS_LIST));
  temp_prev->next->address = pAddress;
  temp_prev->next->next = NULL;

  return 1;
}

// Clears the list
static void clearList(ADDRESS_LIST *pList)
{
  if(pList->next == NULL)
    return;

  clearList(pList->next);

  free(pList->next);

  pList->next = NULL;
}

// Reports on the idempotent section that ends at a checkpoint (one CSV line on stderr), then
// clears its lists
static void reportAndReset(char pNumRegsPushed)
{
  insnsPerConflict = cycleCount - insnsPerConflict;
  fprintf(stderr, "%d,%d,%d,%d,%d,%d,%d\n", addressWrites, addressReads, addressConflicts, addressConflicts - addressConflictsStack, insnsPerConflict, pNumRegsPushed, cpu_get_pc());
  addressConflicts = 0;
  addressConflictsStack = 0;
  addressWrites = 0;
  addressReads = 0;
  insnsPerConflict = cycleCount;
  clearList(&addressConflictList);
  clearList(&addressReadBeforeWriteList);
  clearList(&addressWriteBeforeReadList);
}

// A RAM read: add the address to the read list if it wasn't written to first
void rc_track_read(u32 address)
{
  if(!containsAddress(&addressWriteBeforeReadList, address))
    addressReads += addAddress(&addressReadBeforeWriteList, address);
}

// A RAM write (not to IGNORE_ADDRESS)
void rc_track_write(u32 address)
{
  // Conflict if we are writting to an address that was read
  // from before being written to
  if(containsAddress(&addressReadBeforeWriteList, address))
  {
    fprintf(stderr, "Error: Idempotency violation: address=0x%8.8X, pc=0x%8.8X\n", address, cpu_get_pc());
    int addressConflictsOrig = addressConflicts;

    addressConflicts += addAddress(&addressConflictList, address);
    if(address >= (cpu_get_sp() - 0x20) && addressConflicts != addressConflictsOrig)
      ++addressConflictsStack;
  }
  // Only track new write addresses that were not read from first
  else
    addressWrites += addAddress(&addressWriteBeforeReadList, address);
}
#endif  // REPORT_IDEM_BREAKS

// Ratchet checkpoint tracking, run after every instruction once the PC has advanced. Reaching
// addrOfCP (the checkpoint routine) clears cyclesSinceCP; reaching addrOfRestoreCP (the restore
// routine) adds the cycles since the last checkpoint to wastedCycles. The case labels below are
// the checkpoint addresses of one particular program build: change them for yours.
void rc_after_instruction(const struct CPU *lastCPU)
{
  static bool addToWasted = 0;

  if(cpu_get_pc() - 6 == addrOfCP)
    cyclesSinceCP = 0;

  unsigned cp_addr = cpu_get_pc() - 4;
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
      #if REPORT_IDEM_BREAKS
        reportAndReset(0);
      #endif
      #if PRINT_CHECKPOINTS
        fprintf(stderr, "%08X: CP: %llu, Caller: %08X\n", cp_addr, (unsigned long long)cycleCount, lastCPU->gpr[15] - 4);
      #endif
      break;
    default:
      break;
  }
  (void)lastCPU;    // Used only by PRINT_CHECKPOINTS

  if(addToWasted)
  {
    addToWasted = 0;
    wastedCycles += cyclesSinceCP;
    cyclesSinceCP = 0;
  }

  if(cpu_get_pc() - 4 == addrOfRestoreCP)
    addToWasted = 1;
}

#else
// RATCHET_CLANK is 0: nothing here (ISO C does not allow an empty translation unit)
typedef int ratchet_clank_unused;
#endif
