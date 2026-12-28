ENTRY(kernel_entry)
SECTIONS {
    . = 0x10000;
    .text : { KEEP(*(.text.entry)) *(.text*) }
    .rodata : { *(.rdata*) *(.rodata*) }
    .data : { *(.data*) }
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss*) *(COMMON)
        __bss_end = .;
    }
    /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.drectve*) *(.debug*) *(.note*) }
}
ASSERT(ADDR(.text) == 0x10000, "Invalid kernel entry address")
ASSERT(__bss_end < 0x80000, "Kernel static data overlaps boot stack")

