/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <stddef.h>

/* What the compiler may call in a component without a C runtime. */
void *memset(void *target, int value, size_t size)
{
	void *start = target;
	__asm__ volatile("rep stosb" : "+D"(target), "+c"(size) : "a"(value) : "memory");
	return start;
}

void *memcpy(void *target, const void *source, size_t size)
{
	void *start = target;
	__asm__ volatile("rep movsb" : "+D"(target), "+S"(source), "+c"(size) : : "memory");
	return start;
}

void *memmove(void *target, const void *source, size_t size)
{
	unsigned char *to = target;
	const unsigned char *from = source;
	if (to <= from || to >= from + size)
		return memcpy(target, source, size);
	while (size--)
		to[size] = from[size];
	return target;
}

#ifdef __x86_64__
/* ntdll's stack probe: rax holds the size a function is about to take from its stack, and every page of it below the caller's frame is
 * touched in order, so a guard page is met before the one past it. Every register but r10 and r11 is kept, rax included, as the caller
 * subtracts it from rsp next. */
__asm__(".globl __chkstk\n"
	"__chkstk:\n"
	"\tpushq %rcx\n"
	"\tpushq %rax\n"
	"\tleaq 24(%rsp), %rcx\n"
	"\tcmpq $0x1000, %rax\n"
	"\tjb 2f\n"
	"1:\tsubq $0x1000, %rcx\n"
	"\torq $0, (%rcx)\n"
	"\tsubq $0x1000, %rax\n"
	"\tcmpq $0x1000, %rax\n"
	"\tja 1b\n"
	"2:\tsubq %rax, %rcx\n"
	"\torq $0, (%rcx)\n"
	"\tpopq %rax\n"
	"\tpopq %rcx\n"
	"\tret\n");
#endif
