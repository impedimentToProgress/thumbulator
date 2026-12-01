COPS = -std=c99 -O3 -Wall -pedantic

# make sim STRICT_ALIGN=1: stop on unaligned halfword/word accesses (see STRICT_ALIGNMENT in sim_support.h)
ifeq ($(STRICT_ALIGN),1)
override COPS += -DSTRICT_ALIGNMENT=1
endif

# make sim CORTEX_M0=1: Cortex-M0 instruction timings instead of the default Cortex-M0+ (see exmemwb.h)
ifeq ($(CORTEX_M0),1)
override COPS += -DTIMING_CORTEX_M0=1
endif

sim: *.c *.h Makefile sim1 thumbulator
sim1:
	gcc $(COPS) -Wp,-w -D"RAM_START=0x40000000" -c sim_support.c


board: *.c *.h Makefile board1 thumbulator
board1:
	gcc $(COPS) -Wp,-w -D"RAM_START=0x20000000" -c sim_support.c

thumbulator:
	gcc $(COPS) -c sim_main.c
	gcc $(COPS) -c rsp-server.c
	gcc $(COPS) -c decode.c
	gcc $(COPS) -c exmemwb.c
	gcc $(COPS) -c exmemwb_arith.c
	gcc $(COPS) -c exmemwb_logic.c
	gcc $(COPS) -c exmemwb_mem.c
	gcc $(COPS) -c exmemwb_misc.c
	gcc $(COPS) -c exmemwb_branch.c
	gcc $(COPS) -c except.c
	gcc $(COPS) -o sim_main sim_support.o exmemwb_*.o exmemwb.o decode.o except.o rsp-server.o sim_main.o -lssl -lcrypto 
	rm -f *.o

clean :
	rm -f *.o
	rm -f sim_main
	rm -f *~
