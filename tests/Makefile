# Test programs for thumbulator. They need an arm-none-eabi toolchain and a simulator built with
# `make sim` in the directory above.
#
#   make -C tests check                 # build the tests and run them on ../sim_main
#   make -C tests check CROSS=/opt/arm/bin/arm-none-eabi-
#   make -C tests check RAM_START=0x20000000   # for a simulator built with `make board`
#
# sysreg_wdt: MRS, MSR, CPS and the barriers, under the watchdog (see sysreg_wdt.s)
# except_frame: exception entry and return, including a nested exception (see except_frame.s)
# Both pass on the default (Cortex-M0+) and the `make sim CORTEX_M0=1` simulator.

CROSS     ?= arm-none-eabi-
SIM       ?= ../sim_main
RAM_START ?= 0x40000000

TESTS = sysreg_wdt except_frame

all: $(TESTS:=.bin)

# Rebuilt every time, so that a different RAM_START takes effect
%.bin: %.s FORCE
	$(CROSS)gcc -mcpu=cortex-m0 -mthumb -nostdlib -Wa,--defsym,RAM_START=$(RAM_START) \
	    -Wl,-Ttext=0 -Wl,--build-id=none $< -o $*.elf
	$(CROSS)objcopy -O binary $*.elf $@

# Each test prints PASS and exits with status 0, or prints FAIL and the failed check's number
# and exits with status 1
check: all
	@for t in $(TESTS); do $(SIM) $$t.bin 2>/dev/null || exit 1; done

clean:
	rm -f *.elf *.bin

FORCE:
.PHONY: all check clean FORCE
