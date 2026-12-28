.code16
.section .text
.globl hellos_boot
.set BOOT, 0x7c00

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
    cmpw $9, BOOT + dap_lba - hellos_boot
    jb read_sector

    movw $0x0800, %ax
    movw %ax, %es
    cmpl $0x534f3248, %es:2
    jne bad_stage2
    movb BOOT + drive - hellos_boot, %dl
    ljmp $0, $0x8000

no_lba:
    movw $(BOOT + lba_msg - hellos_boot), %si
    jmp fail
bad_stage2:
    movw $(BOOT + stage2_msg - hellos_boot), %si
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

.balign 4, 0
dap:
    .byte 0x10, 0
dap_count:
    .word 1
    .word 0
dap_segment:
    .word 0x0800
dap_lba:
    .quad 1
drive:      .byte 0
tries:      .byte 0
lba_msg:    .asciz "HellOS: BIOS LBA unavailable"
disk_msg:   .asciz "HellOS: stage2 read failed"
stage2_msg: .asciz "HellOS: invalid stage2"

.org 510, 0
.word 0xaa55
