ENTRY(_start)

SECTIONS {

  . = 0x400000; /* the entry for the excutable in the virtual addr */

  /* page align all sections */
  .text   : ALIGN(4096) { *(.text*) } 

  .rodata : ALIGN(4096) { *(.rodata*) }

  .data   : ALIGN(4096) { *(.data*) }

  .bss    : ALIGN(4096) { *(COMMON) *(.bss*) }

  /DISCARD/ : { *(.note*) *(.comment) *(.eh_frame) }
}
