/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The registers of a thread that is held in a loop, as another reads and changes them, and those of a processor fault, which a handler mends. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "thread_registers_answers.inc"
#endif

#ifdef _WIN64
#define AT(name) #name "(%rip)"
#define SAVE "pushq %rbx\n\tpushq %rbp\n\tpushq %rsi\n\tpushq %rdi\n\tsubq $168, %rsp\n\tmovups %xmm6, (%rsp)\n\tmovups %xmm7, 16(%rsp)\n\t"
#define RESTORE "movups (%rsp), %xmm6\n\tmovups 16(%rsp), %xmm7\n\taddq $168, %rsp\n\tpopq %rdi\n\tpopq %rsi\n\tpopq %rbp\n\tpopq %rbx\n\tret\n"
#else
#define AT(name) "_" #name
#define SAVE "pushl %ebx\n\tpushl %ebp\n\tpushl %esi\n\tpushl %edi\n\t"
#define RESTORE "popl %edi\n\tpopl %esi\n\tpopl %ebp\n\tpopl %ebx\n\tret\n"
#endif

volatile LONG ready, released, wide_registers;
float __attribute__((aligned(32))) first_numbers[32], left_numbers[32];
DWORD left_general[8];
WORD left_control, left_status;
double left_values[2];
void hold(void);
extern const char hold_loop[], hold_end[];

#ifdef _WIN64
#define SYMBOL(name) #name
#else
#define SYMBOL(name) "_" #name
#endif
__asm__(".text\n.globl " SYMBOL(hold) "\n.globl " SYMBOL(hold_loop) "\n.globl " SYMBOL(hold_end) "\n"
	SYMBOL(hold) ":\n\t" SAVE
	"fninit\n\tfldpi\n\tfld1\n\t"
	"cmpl $0, " AT(wide_registers) "\n\tje 1f\n\t"
	"vmovups " AT(first_numbers) ", %ymm0\n\tvmovups 32+" AT(first_numbers) ", %ymm1\n\tjmp 2f\n"
	"1:\tmovups " AT(first_numbers) ", %xmm0\n\tmovups 32+" AT(first_numbers) ", %xmm1\n"
	"2:\tmovups 64+" AT(first_numbers) ", %xmm6\n\tmovups 80+" AT(first_numbers) ", %xmm7\n\t"
	"movl $0x11111111, %eax\n\tmovl $0x22222222, %ebx\n\tmovl $0x33333333, %ecx\n\tmovl $0x44444444, %edx\n\t"
	"movl $0x55555555, %esi\n\tmovl $0x66666666, %edi\n\tmovl $0x77777777, %ebp\n\t"
	"movl $1, " AT(ready) "\n"
	SYMBOL(hold_loop) ":\tpause\n\tcmpl $0, " AT(released) "\n\tje " SYMBOL(hold_loop) "\n"
	SYMBOL(hold_end) ":\tmovl %eax, " AT(left_general) "\n\tmovl %ebx, 4+" AT(left_general) "\n\tmovl %ecx, 8+" AT(left_general) "\n\t"
	"movl %edx, 12+" AT(left_general) "\n\tmovl %esi, 16+" AT(left_general) "\n\tmovl %edi, 20+" AT(left_general) "\n\tmovl %ebp, 24+" AT(left_general) "\n\t"
	"cmpl $0, " AT(wide_registers) "\n\tje 1f\n\t"
	"vmovups %ymm0, " AT(left_numbers) "\n\tvmovups %ymm1, 32+" AT(left_numbers) "\n\tvzeroupper\n\tjmp 2f\n"
	"1:\tmovups %xmm0, " AT(left_numbers) "\n\tmovups %xmm1, 32+" AT(left_numbers) "\n"
	"2:\tmovups %xmm6, 64+" AT(left_numbers) "\n\tmovups %xmm7, 80+" AT(left_numbers) "\n\t"
	"fnstcw " AT(left_control) "\n\tfnstsw " AT(left_status) "\n\tfstpl " AT(left_values) "\n\tfstpl 8+" AT(left_values) "\n\tfninit\n\t"
	RESTORE);

static DWORD WINAPI held_thread(void *unused) { hold(); return 77; }

#ifdef _WIN64
#define PROGRAM Rip
#define LOW(context, name) (DWORD)(context)->R##name
#define VECTOR(context, index) ((float *)&(context)->FltSave.XmmRegisters[index])
#define X87_CONTROL(context) (context)->FltSave.ControlWord
#define X87_STATUS(context) (context)->FltSave.StatusWord
#define X87_VALUE(context, index) ((BYTE *)&(context)->FltSave.FloatRegisters[index])
#define MACHINE 0x100000
enum { STATES = 0x4b, FLOATS = 0x100008 };
#else
#define PROGRAM Eip
#define LOW(context, name) (context)->E##name
#define VECTOR(context, index) ((float *)&(context)->ExtendedRegisters[160 + 16 * (index)])
#define X87_CONTROL(context) *(WORD *)&(context)->FloatSave.ControlWord
#define X87_STATUS(context) *(WORD *)&(context)->FloatSave.StatusWord
#define X87_VALUE(context, index) (&(context)->FloatSave.RegisterArea[10 * (index)])
#define MACHINE 0x10000
enum { STATES = 0x6b, FLOATS = 0x10028 };
#endif

static void show_floats(const char *title, const float *values, int count)
{
	note(" %s", title);
	for (int index = 0; index < count; ++index)
		note(" %d", (int)values[index]);
}

static void show_general(const CONTEXT *context)
{
	note(" %x", LOW(context, ax));
	note(" %x", LOW(context, bx));
	note(" %x", LOW(context, cx));
	note(" %x", LOW(context, dx));
	note(" %x", LOW(context, si));
	note(" %x", LOW(context, di));
	note(" %x", LOW(context, bp));
}

static void show_segments(const CONTEXT *context) { note(" segments %x %x %x %x", (WORD)context->SegDs, (WORD)context->SegEs, (WORD)context->SegFs, (WORD)context->SegGs); }
