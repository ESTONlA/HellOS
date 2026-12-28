.code16
.section .text
.globl hellos_boot
.set BOOT, 0x7c00
.set MAP_COUNT, 0x5000
.set MAP_ENTRIES, 0x5004
.set SMAP, 0x534d4150

hellos_boot:
    ljmp $0, $(BOOT + normalized - hellos_boot)
normalized:
    cli
    xorw %ax, %ax
    movw %ax, %ss
    movw $BOOT, %sp
    movw %ax, %ds
    movw %ax, %es
    cld
    movb %dl, BOOT + drive - hellos_boot
    sti

    movw $0x0003, %ax
    int $0x10
    movb BOOT + drive - hellos_boot, %dl
    movw $0x55aa, %bx
    movb $0x41, %ah
    int $0x13
    jc no_lba
    cmpw $0xaa55, %bx
    jne no_lba
    testw $1, %cx
    jz no_lba

read_sector:
    movb $3, BOOT + tries - hellos_boot
retry_read:
    movw $1, BOOT + dap_count - hellos_boot
    movw $(BOOT + dap - hellos_boot), %si
    movb BOOT + drive - hellos_boot, %dl
    movb $0x42, %ah
    int $0x13
    jc failed_read
    cmpw $1, BOOT + dap_count - hellos_boot
    je sector_ok
failed_read:
    xorb %ah, %ah
    movb BOOT + drive - hellos_boot, %dl
    int $0x13
    decb BOOT + tries - hellos_boot
    jnz retry_read
    movw $(BOOT + disk_msg - hellos_boot), %si
    jmp fail
sector_ok:
    addw $0x20, BOOT + dap_segment - hellos_boot
    incw BOOT + dap_lba - hellos_boot
    cmpw $128, BOOT + dap_lba - hellos_boot
    jb read_sector

    movw $0x1000, %ax
    movw %ax, %es
    cmpl $0x31534f48, %es:2
    jne bad_kernel

    xorw %ax, %ax
    movw %ax, %es
    movl $0, MAP_COUNT
    xorl %ebx, %ebx
    movw $MAP_ENTRIES, %di
    movw $128, %bp
map_next:
    movl $1, %es:20(%di)
    movl $0xe820, %eax
    movl $SMAP, %edx
    movl $24, %ecx
    pushw %di
    pushw %bp
    int $0x15
    popw %bp
    popw %di
    jc map_done
    cmpl $SMAP, %eax
    jne map_invalid
    cmpl $20, %ecx
    jb map_invalid
    cmpl $24, %ecx
    jb map_legacy
    testl $1, %es:20(%di)
    jz map_skip
    jmp map_length
map_legacy:
    movl $1, %es:20(%di)
map_length:
    movl %es:8(%di), %eax
    orl %es:12(%di), %eax
    jz map_skip
    incl MAP_COUNT
    addw $24, %di
    cmpl $32, MAP_COUNT
    jb map_skip
    testl %ebx, %ebx
    jnz map_invalid
    jmp map_done
map_skip:
    testl %ebx, %ebx
    jz map_done
    decw %bp
    jnz map_next
map_invalid:
    movl $0, MAP_COUNT
map_done:
    movw $0x2401, %ax
    int $0x15
    cli
    inb $0x92, %al
    orb $2, %al
    andb $0xfe, %al
    outb %al, $0x92
    lgdtl BOOT + gdtr - hellos_boot
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    ljmpl $0x08, $0x10000

no_lba:
    movw $(BOOT + lba_msg - hellos_boot), %si
    jmp fail
bad_kernel:
    movw $(BOOT + kernel_msg - hellos_boot), %si
fail:
    cld
    lodsb
    testb %al, %al
    jz stopped
    movb $0x0e, %ah
    movw $7, %bx
    int $0x10
    jmp fail
stopped:
    cli
1:  hlt
    jmp 1b

.balign 8, 0
gdt:
    .quad 0
    .quad 0x00cf9a000000ffff
    .quad 0x00cf92000000ffff
gdtr:
    .word gdtr - gdt - 1
    .long BOOT + gdt - hellos_boot

.balign 4, 0
dap:
    .byte 0x10, 0
dap_count:
    .word 1
    .word 0
dap_segment:
    .word 0x1000
dap_lba:
    .quad 1
drive:      .byte 0
tries:      .byte 0
lba_msg:    .asciz "HellOS: BIOS LBA unavailable"
disk_msg:   .asciz "HellOS: disk read failed"
kernel_msg: .asciz "HellOS: invalid kernel"

.org 510, 0
.word 0xaa55
