/* Uses only 32 KiB flash and 4 KiB RAM, so that it also starts on low-density
   parts (32 KiB / 10 KiB) sold as C8. */
MEMORY
{
  FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 32K
  RAM (rwx)  : ORIGIN = 0x20000000, LENGTH = 4K
}

ENTRY(Reset_Handler)
_stack_top = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
  .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH

  /* The first 16 bytes stay unused: if a chip mirrors its RAM, the RAM size
     probe may briefly overwrite the word at the start. */
  .reserved (NOLOAD) : { . += 16; } > RAM

  .data : {
    _data_start = .; *(.ramcode*) *(.data*) . = ALIGN(4); _data_end = .;
  } > RAM AT > FLASH
  _data_load = LOADADDR(.data);

  .bss (NOLOAD) : {
    _bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); _bss_end = .;
  } > RAM

  /* Survives a reset: not touched by the startup code. */
  .noinit (NOLOAD) : { *(.noinit) . = ALIGN(4); } > RAM

  /DISCARD/ : { *(.ARM.exidx*) }
}
