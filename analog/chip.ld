SECTIONS { . = 0x19f800; .text : { *(.entry) *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) } /DISCARD/ : { *(.ARM.*) *(.comment) } } /* same as chip/chip.ld: the reasons are there */
ASSERT(SIZEOF(.text) <= 0x1000, "program reaches into the data at 0x1a0800")
