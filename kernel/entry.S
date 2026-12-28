.code32
.section .text.entry,"ax"
.globl kernel_entry
.globl _kernel_entry
kernel_entry:
_kernel_entry:
    .byte 0xeb, 4
    .ascii "HOS1"
    cli
    cld
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $0x90000, %esp
    xorl %ebp, %ebp

    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    xorl %eax, %eax
    rep stosb
.ifdef HELLOS_ELF
    call kernel_main
.else
    call _kernel_main
.endif
    cli
1:  hlt
    jmp 1b
