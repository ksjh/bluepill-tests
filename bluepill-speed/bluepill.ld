/* Fits a genuine C8: 64 KiB flash, 20 KiB RAM. The last 4 KiB of the flash stay
   free for the flash test. */
MEMORY
{
  FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 60K
  RAM (rwx)  : ORIGIN = 0x20000000, LENGTH = 20K
}

ENTRY(Reset_Handler)
_stack_top = ORIGIN(RAM) + LENGTH(RAM);
/* CoreMark alone puts 2000 bytes of test data on the stack. */
_stack_size = 4K;

SECTIONS
{
  .vectors : { KEEP(*(.vectors)) } > FLASH

  /* The crash log. Not touched by the startup code. */
  .noinit (NOLOAD) : { *(.noinit) . = ALIGN(4); } > RAM

  /* Everything of the RAM copy, its constants included. */
  .data : {
    _data_start = .;
    bench_ram.o(.text* .rodata* .data*)
    *(.data*)
    . = ALIGN(4); _data_end = .;
  } > RAM AT > FLASH
  _data_load = LOADADDR(.data);

  .text : {
    *(.text*) *(.rodata*) . = ALIGN(4);
  } > FLASH

  .bss (NOLOAD) : {
    _bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); _bss_end = .;
  } > RAM
  ASSERT(_stack_top - _bss_end >= _stack_size, "Not enough RAM for the stack")

  /DISCARD/ : { *(.ARM.exidx*) }
}
