# Test programs for thumbulator. They need an arm-none-eabi toolchain and a simulator built with
# `make sim` in the directory above.
#
#   make -C tests check                 # build the tests and run them on ../sim_main
#   make -C tests check CROSS=/opt/arm/bin/arm-none-eabi-
#   make -C tests check RAM_START=0x20000000   # for a simulator built with `make board`
#
# sysreg_wdt: MRS, MSR, CPS and the barriers, under the watchdog (see sysreg_wdt.s)
# except_frame: exception entry and return, including a nested exception (see except_frame.s)
# pc_write: reading and writing the PC (see pc_write.s)
# faults: PC writes that must stop the simulator with an error (see faults.s)
# reset: resets through the do_reset control register (see reset.s)
# All pass on the default (Cortex-M0+) and the `make sim CORTEX_M0=1` simulator.

CROSS     ?= arm-none-eabi-
SIM       ?= ../sim_main
RAM_START ?= 0x40000000

TESTS = sysreg_wdt except_frame pc_write reset

# The cases of faults.s, each with the text its error message must contain ('_' for spaces)
FAULTS = bx:EPSR.T_is_clear blx:EPSR.T_is_clear pop:EPSR.T_is_clear bx_pc:EPSR.T_is_clear \
         reset:EPSR.T_is_clear vector:EPSR.T_is_clear excret_t:EPSR.T_is_clear \
         excret_pc:has_bit_0_set excret_bad:Invalid_exception_return
FAULT_CASES = $(foreach f,$(FAULTS),$(firstword $(subst :, ,$(f))))

all: $(TESTS:=.bin) $(FAULT_CASES:%=fault_%.bin)

ASFLAGS = -mcpu=cortex-m0 -mthumb -nostdlib -Wa,--defsym,RAM_START=$(RAM_START) \
          -Wl,-Ttext=0 -Wl,--build-id=none

# Rebuilt every time, so that a different RAM_START takes effect
%.bin: %.s FORCE
	$(CROSS)gcc $(ASFLAGS) $< -o $*.elf
	$(CROSS)objcopy -O binary $*.elf $@

fault_%.bin: faults.s FORCE
	$(CROSS)gcc $(ASFLAGS) -Wa,--defsym,CASE_$*=1 $< -o fault_$*.elf
	$(CROSS)objcopy -O binary fault_$*.elf $@

# Each test prints PASS and exits with status 0, or prints FAIL and the failed check's number
# and exits with status 1. Each fault case must exit with status 1 and an error message that
# contains its text and the address of its fault_at label.
check: all
	@for t in $(TESTS); do $(SIM) $$t.bin 2>/dev/null || exit 1; done
	@for f in $(FAULTS); do \
	    c=$${f%%:*}; want=$$(echo "$${f#*:}" | tr _ ' '); \
	    at=$$($(CROSS)nm fault_$$c.elf | awk '$$3 == "fault_at" { print toupper($$1) }'); \
	    $(SIM) fault_$$c.bin >/dev/null 2>fault_$$c.err; rc=$$?; \
	    if [ $$rc -ne 1 ] || ! grep "$$want" fault_$$c.err | grep -q "at 0x$$at"; then \
	        echo "fault_$$c: FAIL (exit status $$rc, expected \"$$want\" at 0x$$at)"; cat fault_$$c.err; exit 1; \
	    fi; \
	    echo "fault_$$c: PASS"; \
	done

clean:
	rm -f *.elf *.bin *.err

FORCE:
.PHONY: all check clean FORCE
