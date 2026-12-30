# Reading the original flash of a Blue Pill

Do this **before** flashing anything: every test firmware overwrites part of the
original code. Tried on two boards with an STM32F103C8T6.

## 1. Flash, 128 KiB

```
st-flash --flash=128k read dump-1.bin 0x08000000 0x20000
st-flash --flash=128k read dump-2.bin 0x08000000 0x20000
cmp dump-1.bin dump-2.bin
```

`cmp` prints nothing if both are the same. STM32CubeProgrammer also works: address
`0x08000000`, size `0x20000`.

## 2. More flash and the ROM, with OpenOCD

Mainly useful for the MH2103A family ("El CheapoPill"). One command per dump, because a read error
ends the command.

Is there more than 128 KiB? The upper half may be an error, all FF, a copy of the
lower half, or real flash.

```
openocd -f interface/stlink.cfg -c "set CPUTAPID 0" -f target/stm32f1x.cfg -c "init; reset halt; dump_image flash-256k.bin 0x08000000 0x40000; exit"
```

ROM with the hidden clock routine. Other chips have nothing at this address: the command
fails and leaves an empty file.

```
openocd -f interface/stlink.cfg -c "set CPUTAPID 0" -f target/stm32f1x.cfg -c "init; reset halt; dump_image rom-1.bin 0x1FFFD000 0x2000; exit"
```

Boot loader, flash size, chip ID and option bytes:

```
openocd -f interface/stlink.cfg -c "set CPUTAPID 0" -f target/stm32f1x.cfg -c "init; reset halt; dump_image rom-2.bin 0x1FFFF000 0x810; exit"
```

## With a J-Link instead

Replace `-f interface/stlink.cfg` with
`-f interface/jlink.cfg -c "transport select swd"`. Connect 3.3 V of the board to
VTref, and power the board separately.

## If reading fails

The chip may be read-protected. Do not let any tool remove the protection: on an
STM32, this erases the whole flash.

## Order for a new board

1. Note the markings on the chip and the board.
2. Read the flash as above.
3. bluepill-id, then bluepill-speed, then bluepill-flash.
