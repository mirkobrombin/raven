/* Where the entry of a function comes when its library isn't loaded yet (see scripts/generate-first-use.py): R11 holds the library's
 * table and the stack the function's number above the caller's return address. Everything a call may pass in registers is kept while
 * raven_first_use finds the function, which then runs as if the caller had called it. */

	.intel_syntax noprefix
	.text
	.globl raven_first_use_enter
	.hidden raven_first_use_enter
	.type raven_first_use_enter, @function
raven_first_use_enter:
	.cfi_startproc
	.cfi_def_cfa_offset 16
	sub rsp, 192
	.cfi_adjust_cfa_offset 192
	movaps xmmword ptr [rsp], xmm0
	movaps xmmword ptr [rsp + 16], xmm1
	movaps xmmword ptr [rsp + 32], xmm2
	movaps xmmword ptr [rsp + 48], xmm3
	movaps xmmword ptr [rsp + 64], xmm4
	movaps xmmword ptr [rsp + 80], xmm5
	movaps xmmword ptr [rsp + 96], xmm6
	movaps xmmword ptr [rsp + 112], xmm7
	mov qword ptr [rsp + 128], rdi
	mov qword ptr [rsp + 136], rsi
	mov qword ptr [rsp + 144], rdx
	mov qword ptr [rsp + 152], rcx
	mov qword ptr [rsp + 160], r8
	mov qword ptr [rsp + 168], r9
	mov qword ptr [rsp + 176], rax
	mov rdi, r11
	mov esi, dword ptr [rsp + 192]
	call raven_first_use
	mov r11, rax
	movaps xmm0, xmmword ptr [rsp]
	movaps xmm1, xmmword ptr [rsp + 16]
	movaps xmm2, xmmword ptr [rsp + 32]
	movaps xmm3, xmmword ptr [rsp + 48]
	movaps xmm4, xmmword ptr [rsp + 64]
	movaps xmm5, xmmword ptr [rsp + 80]
	movaps xmm6, xmmword ptr [rsp + 96]
	movaps xmm7, xmmword ptr [rsp + 112]
	mov rdi, qword ptr [rsp + 128]
	mov rsi, qword ptr [rsp + 136]
	mov rdx, qword ptr [rsp + 144]
	mov rcx, qword ptr [rsp + 152]
	mov r8, qword ptr [rsp + 160]
	mov r9, qword ptr [rsp + 168]
	mov rax, qword ptr [rsp + 176]
	add rsp, 200
	.cfi_adjust_cfa_offset -200
	jmp r11
	.cfi_endproc
	.size raven_first_use_enter, . - raven_first_use_enter

	.section .note.GNU-stack, "", @progbits
