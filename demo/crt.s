    .section .text.start,"ax"
    .arm
    .global _start
_start:
    ldr sp, =STACK
    ldr r0, =__bss_start__
    ldr r1, =__bss_end__
    mov r2, #0
1:  cmp r0, r1
    strlo r2, [r0], #4
    blo 1b
    ldr r0, =main
    bx r0
