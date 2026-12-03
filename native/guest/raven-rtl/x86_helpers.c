/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The helpers the 32-bit ntdll exports for code built with MSVC, in that compiler's conventions: multiplication, division and remainder
 * of 64-bit values take both operands on the stack and pop them, shifts take the value in edx:eax and the count in cl, and _chkstk
 * takes in eax how far the stack is to move and touches every page on the way down, so a guard page is met before the one past it. */

__attribute__((stdcall, used)) long long raven_allmul(long long a, long long b) { return a * b; }
__attribute__((stdcall, used)) long long raven_alldiv(long long a, long long b) { return a / b; }
__attribute__((stdcall, used)) long long raven_allrem(long long a, long long b) { return a % b; }
__attribute__((stdcall, used)) unsigned long long raven_aulldiv(unsigned long long a, unsigned long long b) { return a / b; }
__attribute__((stdcall, used)) unsigned long long raven_aullrem(unsigned long long a, unsigned long long b) { return a % b; }

__asm__(".text\n.globl _raven_allshl\n_raven_allshl:\n"
	"\tcmpb $64, %cl\n\tjae 2f\n\tcmpb $32, %cl\n\tjae 1f\n\tshldl %cl, %eax, %edx\n\tshll %cl, %eax\n\tret\n"
	"1:\tmovl %eax, %edx\n\txorl %eax, %eax\n\tandb $31, %cl\n\tshll %cl, %edx\n\tret\n"
	"2:\txorl %eax, %eax\n\txorl %edx, %edx\n\tret\n");

__asm__(".text\n.globl _raven_allshr\n_raven_allshr:\n"
	"\tcmpb $64, %cl\n\tjae 2f\n\tcmpb $32, %cl\n\tjae 1f\n\tshrdl %cl, %edx, %eax\n\tsarl %cl, %edx\n\tret\n"
	"1:\tmovl %edx, %eax\n\tsarl $31, %edx\n\tandb $31, %cl\n\tsarl %cl, %eax\n\tret\n"
	"2:\tsarl $31, %edx\n\tmovl %edx, %eax\n\tret\n");

__asm__(".text\n.globl _raven_aullshr\n_raven_aullshr:\n"
	"\tcmpb $64, %cl\n\tjae 2f\n\tcmpb $32, %cl\n\tjae 1f\n\tshrdl %cl, %edx, %eax\n\tshrl %cl, %edx\n\tret\n"
	"1:\tmovl %edx, %eax\n\txorl %edx, %edx\n\tandb $31, %cl\n\tshrl %cl, %eax\n\tret\n"
	"2:\txorl %eax, %eax\n\txorl %edx, %edx\n\tret\n");

/* The new stack top is the caller's less eax (none below zero); the pages between are touched from the top down, then the return address
 * moves to the new top. ecx is kept. */
__asm__(".text\n.globl _raven_chkstk\n_raven_chkstk:\n"
	"\tpushl %ecx\n\tleal 8(%esp), %ecx\n\tsubl %eax, %ecx\n\tsbbl %eax, %eax\n\tnotl %eax\n\tandl %eax, %ecx\n"
	"\tmovl %esp, %eax\n\tandl $-4096, %eax\n"
	"1:\tcmpl %eax, %ecx\n\tjb 2f\n\tmovl %ecx, %eax\n\tpopl %ecx\n\txchgl %eax, %esp\n\tmovl (%eax), %eax\n\tpushl %eax\n\tret\n"
	"2:\tsubl $4096, %eax\n\ttestl %eax, (%eax)\n\tjmp 1b\n");
