/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every export jumps here with r11 = vr_entry. Logs the call and goes on to the implementation with
 * the registers and the stack of the game untouched, so functions with arguments on the stack, floats
 * or variadic ones stay correct. */
.text
.globl vr_trampoline
.hidden vr_trampoline
.type vr_trampoline, @function
vr_trampoline:
    pushq %rbp
    movq %rsp, %rbp
    subq $0xC0, %rsp
    movq %rdi, 0x00(%rsp)
    movq %rsi, 0x08(%rsp)
    movq %rdx, 0x10(%rsp)
    movq %rcx, 0x18(%rsp)
    movq %r8,  0x20(%rsp)
    movq %r9,  0x28(%rsp)
    movq %rax, 0x30(%rsp)
    movq %r11, 0x38(%rsp)
    movups %xmm0, 0x40(%rsp)
    movups %xmm1, 0x50(%rsp)
    movups %xmm2, 0x60(%rsp)
    movups %xmm3, 0x70(%rsp)
    movups %xmm4, 0x80(%rsp)
    movups %xmm5, 0x90(%rsp)
    movups %xmm6, 0xA0(%rsp)
    movups %xmm7, 0xB0(%rsp)
    movq %r11, %rdi
    movq %rsp, %rsi
    movq 8(%rbp), %rdx
    call vr_enter
    movups 0x40(%rsp), %xmm0
    movups 0x50(%rsp), %xmm1
    movups 0x60(%rsp), %xmm2
    movups 0x70(%rsp), %xmm3
    movups 0x80(%rsp), %xmm4
    movups 0x90(%rsp), %xmm5
    movups 0xA0(%rsp), %xmm6
    movups 0xB0(%rsp), %xmm7
    movq 0x00(%rsp), %rdi
    movq 0x08(%rsp), %rsi
    movq 0x10(%rsp), %rdx
    movq 0x18(%rsp), %rcx
    movq 0x20(%rsp), %r8
    movq 0x28(%rsp), %r9
    movq 0x30(%rsp), %rax
    movq 0x38(%rsp), %r11
    leave
    jmpq *0x10(%r11)
.size vr_trampoline, .-vr_trampoline
.section .note.GNU-stack,"",@progbits
