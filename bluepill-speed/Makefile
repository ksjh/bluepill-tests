CROSS   ?= arm-none-eabi-
SWEEP   := bluepill-speed
LONGRUN := bluepill-longrun
FLASHTEST := bluepill-flash
OPENOCD ?= openocd

# Shown in the reports. "-dirty" means: built with changes that are not committed.
COMMIT  := $(shell git describe --always --dirty --abbrev=7 --exclude '*' \
             2>/dev/null || echo unknown)

# Clock at OSC_IN. For a 10 MHz OCXO: make clean all HSE_HZ=10000000 EXTERNAL=1
HSE_HZ   ?= 8000000
EXTERNAL ?= 0
# Clock of the long run. Default: 256 MHz on the MH2103A family, 72 MHz on other chips.
LONGRUN_HZ ?=

CFLAGS  := -mcpu=cortex-m3 -mthumb -O2 -g -std=c11 -Wall -Wextra \
           -ffreestanding -ffunction-sections -fdata-sections \
           -fno-tree-loop-distribute-patterns -I. -Icoremark \
           -DCOMMIT='"$(COMMIT)"' -DHSE_HZ=$(HSE_HZ)u -DHSE_IS_EXTERNAL_CLOCK=$(EXTERNAL) \
           $(if $(LONGRUN_HZ),-DLONGRUN_HZ=$(LONGRUN_HZ)u)
LDFLAGS := -nostdlib -T bluepill.ld -Wl,--gc-sections

COREMARK := core_list_join core_main core_matrix core_state core_util
BENCH_OBJECTS := bench.o $(COREMARK:%=coremark/%.o)

all: $(foreach n,$(SWEEP) $(LONGRUN) $(FLASHTEST),$(n).elf $(n).bin $(n).hex)

bench.o board.o sweep.o longrun.o flash.o: %.o: %.c bench.h board.h hw.h core_portme.h Makefile
	$(CROSS)gcc $(CFLAGS) -c $< -o $@

# The files that print a report.
sweep.o longrun.o flash.o: commit.txt

# Changes only when the commit changes, so that only then the files are rebuilt.
commit.txt: FORCE
	@echo '$(COMMIT)' | cmp -s - $@ || echo '$(COMMIT)' > $@

FORCE:

# "main" is renamed on the command line: the CoreMark files stay unmodified.
coremark/%.o: coremark/%.c coremark/coremark.h core_portme.h Makefile
	$(CROSS)gcc $(CFLAGS) -Wno-unused-parameter -Dmain=coremark_main -c $< -o $@

# The benchmark twice, with prefixed names, so that both copies can coexist.
bench_%.o: $(BENCH_OBJECTS)
	$(CROSS)ld -r $^ -o $@
	@test -z "$$($(CROSS)nm -u $@)" || \
	  { echo "bench must not call outside code:"; $(CROSS)nm -u $@; rm $@; exit 1; }
	$(CROSS)objcopy --prefix-symbols=$*_ $@

$(SWEEP).elf: sweep.o
$(LONGRUN).elf: longrun.o
$(FLASHTEST).elf: flash.o
%.elf: board.o bench_flash.o bench_ram.o bluepill.ld
	$(CROSS)gcc $(CFLAGS) $(LDFLAGS) $(filter %.o,$^) -lgcc -o $@
	$(CROSS)size $@

%.bin: %.elf
	$(CROSS)objcopy -O binary $< $@

%.hex: %.elf
	$(CROSS)objcopy -O ihex $< $@

# Needs: pip install unicorn
test: $(SWEEP).bin $(LONGRUN).bin $(FLASHTEST).bin
	python3 test_firmware.py

# CPUTAPID 0 accepts every debug ID, also those of clones.
FLASH = $(OPENOCD) -f interface/stlink.cfg -c "set CPUTAPID 0" \
  -f target/stm32f1x.cfg -c "program $< verify reset exit"

flash: $(SWEEP).elf
	$(FLASH)

flash-longrun: $(LONGRUN).elf
	$(FLASH)

flash-flashtest: $(FLASHTEST).elf
	$(FLASH)

clean:
	rm -f *.o coremark/*.o *.elf *.bin *.hex commit.txt

.PHONY: all test flash flash-longrun flash-flashtest clean FORCE
.SECONDARY:
