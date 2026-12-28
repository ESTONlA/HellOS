.code16
.section .text
.globl stage2_entry
.set STAGE2, 0x8000
.set MAP_COUNT, 0x5000
.set MAP_ENTRIES, 0x5004
.set SMAP, 0x534d4150
.set FONT, 0x3000
.set FB, 0x6000
.set MODE, 0x6100
.set CTRL, 0x6200

stage2_entry:
    .byte 0xeb, 4
    .ascii "H2OS"
    cli
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7c00, %sp
    movw %ax, %ds
    movw %ax, %es
    cld
    movb %dl, STAGE2 + drive - stage2_entry
    sti

read_sector:
    movb $3, STAGE2 + tries - stage2_entry
retry_read:
    movw $1, STAGE2 + dap_count - stage2_entry
    movw $(STAGE2 + dap - stage2_entry), %si
    movb STAGE2 + drive - stage2_entry, %dl
    movb $0x42, %ah
    int $0x13
    jc failed_read
    cmpw $1, STAGE2 + dap_count - stage2_entry
    je sector_ok
failed_read:
    xorb %ah, %ah
    movb STAGE2 + drive - stage2_entry, %dl
    int $0x13
    decb STAGE2 + tries - stage2_entry
    jnz retry_read
    movw $(STAGE2 + disk_msg - stage2_entry), %si
    jmp fail
sector_ok:
    addw $0x20, STAGE2 + dap_segment - stage2_entry
    incw STAGE2 + dap_lba - stage2_entry
    cmpw $136, STAGE2 + dap_lba - stage2_entry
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
    xorw %ax, %ax
    movw %ax, %es
    movw $FB, %di
    movw $26, %cx
    cld
    rep stosw
    call copy_font
    call select_video

    movw $0x2401, %ax
    int $0x15
    cli
    xorw %ax, %ax
    movw %ax, %ds
    inb $0x92, %al
    orb $2, %al
    andb $0xfe, %al
    outb %al, $0x92
    lgdtl STAGE2 + gdtr - stage2_entry
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    ljmpl $0x08, $0x10000

copy_font:
    xorw %ax, %ax
    movw %ax, %es
    xorw %bp, %bp
    xorw %cx, %cx
    movw $0x1130, %ax
    movw $0x0600, %bx
    pushw %ds
    int $0x10
    popw %ds
    cmpw $16, %cx
    jne font_done
    cmpw $0xf000, %bp
    ja font_done
    movw %es, %ax
    testw %ax, %ax
    jz font_done
    movzwl %ax, %eax
    shll $4, %eax
    movzwl %bp, %ecx
    addl %ecx, %eax
    cmpl $0xff000, %eax
    ja font_done
    pushw %ds
    pushw %es
    popw %ds
    movw %bp, %si
    xorw %ax, %ax
    movw %ax, %es
    movw $FONT, %di
    movw $2048, %cx
    cld
    rep movsw
    popw %ds
    movl $1, FB + 48
font_done:
    xorw %ax, %ax
    movw %ax, %es
    ret

select_video:
    xorw %ax, %ax
    movw %ax, %es
    movw $CTRL, %di
    movw $256, %cx
    cld
    rep stosw
    movl $0x32454256, CTRL
    movw $CTRL, %di
    movw $0x4f00, %ax
    pushw %ds
    int $0x10
    popw %ds
    cmpw $0x004f, %ax
    jne video_fallback
    cmpl $0x41534556, CTRL
    jne video_fallback
    cmpw $0x0200, CTRL + 4
    jb video_fallback

    movzwl CTRL + 16, %eax
    shll $4, %eax
    movzwl CTRL + 14, %ecx
    addl %ecx, %eax
    testl %eax, %eax
    jz video_fallback
    movl %eax, STAGE2 + mode_ptr - stage2_entry
    movw $256, STAGE2 + scan_left - stage2_entry
mode_scan:
    movl STAGE2 + mode_ptr - stage2_entry, %eax
    cmpl $0xffffe, %eax
    ja try_candidates
    movw %ax, %bx
    andw $15, %bx
    shrl $4, %eax
    pushw %ds
    movw %ax, %ds
    movw (%bx), %cx
    popw %ds
    addl $2, STAGE2 + mode_ptr - stage2_entry
    cmpw $0xffff, %cx
    je try_candidates
    cmpw $0x4000, %cx
    jae mode_next
    movw %cx, STAGE2 + current_mode - stage2_entry
    call query_mode
    jc mode_next
    call validate_mode
    jc mode_next
    cmpw $0xffff, STAGE2 + candidates - stage2_entry(%bx)
    jne mode_next
    movw STAGE2 + current_mode - stage2_entry, %ax
    movw %ax, STAGE2 + candidates - stage2_entry(%bx)
mode_next:
    decw STAGE2 + scan_left - stage2_entry
    jnz mode_scan

try_candidates:
    movw $0, STAGE2 + choice - stage2_entry
candidate_loop:
    movw STAGE2 + choice - stage2_entry, %bx
    movw STAGE2 + candidates - stage2_entry(%bx), %cx
    cmpw $0xffff, %cx
    je next_candidate
    movw %cx, STAGE2 + current_mode - stage2_entry
    call query_mode
    jc next_candidate
    call validate_mode
    jc next_candidate
    call prepare_handoff
    movw STAGE2 + current_mode - stage2_entry, %bx
    orw $0x4000, %bx
    movw $0x4f02, %ax
    pushw %ds
    int $0x10
    popw %ds
    cmpw $0x004f, %ax
    jne next_candidate
    movl $0x31424648, FB
    xorw %ax, %ax
    movw %ax, %es
    ret
next_candidate:
    addw $2, STAGE2 + choice - stage2_entry
    cmpw $16, STAGE2 + choice - stage2_entry
    jb candidate_loop

video_fallback:
    xorw %ax, %ax
    movw %ax, %es
    movw $FB, %di
    movw $24, %cx
    cld
    rep stosw
    movw $0x0003, %ax
    int $0x10
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    ret

query_mode:
    pushw %cx
    xorw %ax, %ax
    movw %ax, %es
    movw $MODE, %di
    movw $128, %cx
    cld
    rep stosw
    popw %cx
    movw $MODE, %di
    movw $0x4f01, %ax
    pushw %ds
    int $0x10
    popw %ds
    cmpw $0x004f, %ax
    jne mode_bad
    clc
    ret

validate_mode:
    movw MODE, %ax
    andw $0x0091, %ax
    cmpw $0x0091, %ax
    jne mode_bad
    cmpb $6, MODE + 27
    jne mode_bad
    cmpw $1280, MODE + 18
    jne check_medium
    cmpw $720, MODE + 20
    je wide_720
    cmpw $800, MODE + 20
    jne mode_bad
    movw $2, %bx
    jmp check_depth
wide_720:
    xorw %bx, %bx
    jmp check_depth
check_medium:
    cmpw $1024, MODE + 18
    jne check_small
    cmpw $768, MODE + 20
    jne mode_bad
    movw $4, %bx
    jmp check_depth
check_small:
    cmpw $800, MODE + 18
    jne mode_bad
    cmpw $600, MODE + 20
    jne mode_bad
    movw $6, %bx
check_depth:
    cmpb $32, MODE + 25
    je check_layout
    cmpb $24, MODE + 25
    jne mode_bad
    addw $8, %bx
check_layout:
    cmpl $0x100000, MODE + 40
    jb mode_bad
    movw $(MODE + 31), %si
    movzwl MODE + 16, %eax
    cmpw $0x0300, CTRL + 4
    jb check_pitch
    cmpw $0, MODE + 50
    je check_pitch
    movzwl MODE + 50, %eax
    movw $(MODE + 54), %si
check_pitch:
    movl %eax, STAGE2 + mode_pitch - stage2_entry
    movzwl MODE + 18, %edx
    movzbl MODE + 25, %ecx
    shrl $3, %ecx
    imull %ecx, %edx
    cmpl %edx, %eax
    jb mode_bad
    movzwl MODE + 20, %edx
    imull %edx, %eax
    addl MODE + 40, %eax
    jc mode_bad

    movw %si, STAGE2 + mask_ptr - stage2_entry
    movzbl MODE + 25, %edi
    subl $8, %edi
    xorl %edx, %edx
    movw $3, %bp
mask_next:
    cmpb $8, (%si)
    jne mode_bad
    movzbl 1(%si), %ecx
    cmpl %edi, %ecx
    ja mode_bad
    movl $255, %eax
    shll %cl, %eax
    testl %eax, %edx
    jnz mode_bad
    orl %eax, %edx
    addw $2, %si
    decw %bp
    jnz mask_next
    clc
    ret
mode_bad:
    stc
    ret

prepare_handoff:
    movl MODE + 40, %eax
    movl %eax, FB + 4
    movl STAGE2 + mode_pitch - stage2_entry, %eax
    movl %eax, FB + 8
    movzwl MODE + 18, %eax
    movl %eax, FB + 12
    movzwl MODE + 20, %eax
    movl %eax, FB + 16
    movzbl MODE + 25, %eax
    movl %eax, FB + 20
    movw STAGE2 + mask_ptr - stage2_entry, %si
    movzbl 1(%si), %eax
    movl %eax, FB + 24
    movzbl 3(%si), %eax
    movl %eax, FB + 28
    movzbl 5(%si), %eax
    movl %eax, FB + 32
    movl $8, FB + 36
    movl $8, FB + 40
    movl $8, FB + 44
    ret

bad_kernel:
    movw $(STAGE2 + kernel_msg - stage2_entry), %si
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
    .long STAGE2 + gdt - stage2_entry

.balign 4, 0
dap:
    .byte 0x10, 0
dap_count:
    .word 1
    .word 0
dap_segment:
    .word 0x1000
dap_lba:
    .quad 9
mode_ptr:    .long 0
mode_pitch:  .long 0
mask_ptr:    .word 0
current_mode: .word 0
scan_left:   .word 0
choice:      .word 0
candidates:  .word 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff
drive:       .byte 0
tries:       .byte 0
disk_msg:    .asciz "HellOS: disk read failed"
kernel_msg:  .asciz "HellOS: invalid kernel"
