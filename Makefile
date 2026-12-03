COPS = -std=c99 -O3 -Wall -pedantic

# GCC 14 and later treat these as errors by default; do the same on older compilers so the
# code keeps building everywhere. Applied even when COPS is overridden.
override COPS += -Werror=implicit-function-declaration -Werror=incompatible-pointer-types \
                 -Werror=int-conversion -Werror=implicit-int

# make sim STRICT_ALIGN=1: stop on unaligned halfword/word accesses (see STRICT_ALIGNMENT in sim_support.h)
ifeq ($(STRICT_ALIGN),1)
override COPS += -DSTRICT_ALIGNMENT=1
endif

# make sim CORTEX_M0=1: Cortex-M0 instruction timings instead of the default Cortex-M0+ (see exmemwb.h)
ifeq ($(CORTEX_M0),1)
override COPS += -DTIMING_CORTEX_M0=1
endif

# make sim CORTEX_M3=1: ARMv7-M (Thumb-2) with Cortex-M3 instruction timings (see exmemwb_v7m.c)
ifeq ($(CORTEX_M3),1)
ifeq ($(CORTEX_M0),1)
$(error CORTEX_M3=1 and CORTEX_M0=1 select different processors; use one)
endif
override COPS += -DARMV7M=1
endif

# make sim CORTEX_M23=1: ARMv8-M Baseline with Cortex-M23 instruction timings (see exmemwb_v8mb.c)
ifeq ($(CORTEX_M23),1)
ifeq ($(CORTEX_M0),1)
$(error CORTEX_M23=1 and CORTEX_M0=1 select different processors; use one)
endif
ifeq ($(CORTEX_M3),1)
$(error CORTEX_M23=1 and CORTEX_M3=1 select different processors; use one)
endif
override COPS += -DARMV8M_BASE=1
endif

# make sim RATCHET_CLANK=1: enable the Ratchet/Clank research instrumentation (see sim_support.h)
ifeq ($(RATCHET_CLANK),1)
override COPS += -DRATCHET_CLANK=1
endif

# make sim GDB_PORT=<port>: TCP port for the GDB server (default 10583, see RSP_PORT in rsp-server.h)
ifdef GDB_PORT
override COPS += -DRSP_PORT=$(GDB_PORT)
endif

# make sim: RAM at 0x40000000 (RAM_START in sim_support.h)
sim: *.c *.h Makefile thumbulator

# make board: RAM at 0x20000000, the usual Cortex-M SRAM base. Applies to every file, so the
# memory map, the startup banner and the stack check all agree.
board: override COPS += -DRAM_START=0x20000000
board: *.c *.h Makefile thumbulator

thumbulator:
	gcc $(COPS) -c sim_support.c
	gcc $(COPS) -c sim_main.c
	gcc $(COPS) -c rsp-server.c
	gcc $(COPS) -c decode.c
	gcc $(COPS) -c exmemwb.c
	gcc $(COPS) -c exmemwb_arith.c
	gcc $(COPS) -c exmemwb_logic.c
	gcc $(COPS) -c exmemwb_mem.c
	gcc $(COPS) -c exmemwb_misc.c
	gcc $(COPS) -c exmemwb_branch.c
	gcc $(COPS) -c exmemwb_v7m.c
	gcc $(COPS) -c exmemwb_v8mb.c
	gcc $(COPS) -c except.c
	gcc $(COPS) -c ratchet_clank.c
	gcc $(COPS) -o sim_main sim_support.o exmemwb_*.o exmemwb.o decode.o except.o rsp-server.o ratchet_clank.o sim_main.o -lssl -lcrypto
	rm -f *.o

clean :
	rm -f *.o
	rm -f sim_main
	rm -f *~
