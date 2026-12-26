SECTIONS { . = 0x19f800; .text : { *(.entry) *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) } /DISCARD/ : { *(.ARM.*) *(.comment) } }
