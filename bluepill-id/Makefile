CROSS   ?= arm-none-eabi-
NAME    := bluepill-id
OPENOCD ?= openocd

# Shown in the reports. "-dirty" means: built with changes that are not committed.
COMMIT  := $(shell git describe --always --dirty --abbrev=7 --exclude '*' \
             2>/dev/null || echo unknown)

CFLAGS  := -mcpu=cortex-m3 -mthumb -Os -g -std=c11 -Wall -Wextra \
           -ffreestanding -ffunction-sections -fdata-sections \
           -DCOMMIT='"$(COMMIT)"'
LDFLAGS := -nostdlib -T bluepill.ld -Wl,--gc-sections

HEADERS := identify.h clock.h flash_check.h flash_timing.h bluepill.ld commit.txt

all: $(NAME).elf $(NAME).bin $(NAME).hex $(NAME)-hil.elf $(NAME)-hil.bin

$(NAME).elf: main.c identify.c flash_timing.c $(HEADERS)
	$(CROSS)gcc $(CFLAGS) $(LDFLAGS) main.c identify.c flash_timing.c -lgcc -o $@
	$(CROSS)size $@

# For an automated test bench, see README.
$(NAME)-hil.elf: main.c identify.c clock.c flash_check.c flash_timing.c $(HEADERS)
	$(CROSS)gcc $(CFLAGS) -DHIL $(LDFLAGS) main.c identify.c clock.c flash_check.c \
	  flash_timing.c -lgcc -o $@
	$(CROSS)size $@

# Changes only when the commit changes, so that only then the files are rebuilt.
commit.txt: FORCE
	@echo '$(COMMIT)' | cmp -s - $@ || echo '$(COMMIT)' > $@

FORCE:

%.bin: %.elf
	$(CROSS)objcopy -O binary $< $@

%.hex: %.elf
	$(CROSS)objcopy -O ihex $< $@

test: test_identify.c identify.c identify.h
	$(CC) -std=c11 -Wall -Wextra test_identify.c identify.c -o test_identify
	./test_identify

# Needs: pip install unicorn
test-firmware: $(NAME).bin $(NAME)-hil.elf $(NAME)-hil.bin
	python3 test_firmware.py

# CPUTAPID 0 accepts every debug ID, also those of clones.
flash: $(NAME).elf
	$(OPENOCD) -f interface/stlink.cfg -c "set CPUTAPID 0" \
	  -f target/stm32f1x.cfg -c "program $(NAME).elf verify reset exit"

clean:
	rm -f $(NAME).elf $(NAME).bin $(NAME).hex $(NAME)-hil.elf $(NAME)-hil.bin \
	  test_identify commit.txt

.PHONY: all test test-firmware flash clean FORCE
