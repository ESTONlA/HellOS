.code32
.text
.altmacro
.macro irq_entry number
hellos_vector_\number:
    .if (\number != 8) && (\number != 10) && (\number != 11) && (\number != 12) && (\number != 13) && (\number != 14) && (\number != 17) && (\number != 21) && (\number != 29) && (\number != 30)
    pushl $0
    .endif
    pushl $\number
    jmp hellos_irq_common
.endm

.set vector, 0
.rept 256
    irq_entry %vector
    .set vector, vector + 1
.endr

hellos_irq_common:
    cld
    pushal
    movl %esp, %ebx
    andl $-16, %esp
    subl $4, %esp
    pushl 40(%ebx)
    pushl 36(%ebx)
    pushl 32(%ebx)
    call hellos_interrupt
    movl %ebx, %esp
    popal
    addl $8, %esp
    iret

.balign 4
.globl hellos_isr_vectors
hellos_isr_vectors:
.macro irq_pointer number
    .long hellos_vector_\number
.endm
.set vector, 0
.rept 256
    irq_pointer %vector
    .set vector, vector + 1
.endr
