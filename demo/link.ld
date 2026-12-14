ENTRY(_start)
SECTIONS {
  . = LOADADDR_BASE;
  .text : { *(.text.start) *(.text*) *(.rodata*) *(.data*) }
  . = ALIGN(4);
  __bss_start__ = .;
  .bss : { *(.bss*) *(COMMON) }
  . = ALIGN(4);
  __bss_end__ = .;
}
