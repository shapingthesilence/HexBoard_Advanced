ENTRY(loader_start)
SECTIONS {
  . = 0x20060000;
  .text : { KEEP(*(.entry)) *(.text*) *(.rodata*) *(.time_critical*) }
  .data : { *(.data*) }
  .bss : { *(.bss*) *(COMMON) }
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment*) }
  ASSERT(SIZEOF(.bss) == 0, "Loader must initialize all state on the stack")
  ASSERT(. <= 0x20068000, "Loader exceeds its reserved SRAM window")
}
