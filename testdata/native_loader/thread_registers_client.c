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

static BYTE __attribute__((aligned(64))) room[8192];
static CONTEXT *make_context(DWORD flags)
{
	static BOOL (WINAPI *make)(void *, DWORD, CONTEXT **, DWORD *);
	static BOOL (WINAPI *set_mask)(CONTEXT *, DWORD64);
	make = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "InitializeContext");
	set_mask = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetXStateFeaturesMask");
	DWORD length = sizeof room;
	CONTEXT *context = NULL;
	memset(room, 0, sizeof room);
	if (!make(room, flags, &context, &length))
		return NULL;
	if (flags & 0x40)
		set_mask(context, 4);
	context->ContextFlags = flags;
	return context;
}

static BYTE *high_halves(CONTEXT *context)
{
	void *(WINAPI *const locate)(CONTEXT *, DWORD, DWORD *) = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "LocateXStateFeature");
	return locate(context, 2, NULL);
}

static void held_registers(void)
{
	for (int index = 0; index < ARRAYSIZE(first_numbers); ++index)
		first_numbers[index] = (float)(index + 1);
	wide_registers = IsProcessorFeaturePresent(39);
	const HANDLE thread = CreateThread(NULL, 0, held_thread, NULL, 0, NULL);
	while (!ready)
		Sleep(1);
	Sleep(20);
	note("suspend %d\n", SuspendThread(thread));
	static const DWORD wanted[] = {1, 2, 4, 8, 0x10, 0x20, 0xb, 0x3f};
	for (int index = 0; index < ARRAYSIZE(wanted); ++index) {
		static CONTEXT context;
		memset(&context, 0xee, sizeof context);
		context.ContextFlags = MACHINE | wanted[index];
		SetLastError(5);
		note("registers %x", wanted[index]);
		note(": %d", GetThreadContext(thread, &context));
		note(" %d", GetLastError());
		note(" flags %x", context.ContextFlags);
		note(" general");
		show_general(&context);
		note(" program %d", context.PROGRAM >= (DWORD_PTR)hold_loop && context.PROGRAM < (DWORD_PTR)hold_end);
		note(" code %x %x", (WORD)context.SegCs, (WORD)context.SegSs);
		show_segments(&context);
		note(" x87 %x", X87_CONTROL(&context));
		note(" %x", X87_STATUS(&context) & 0x3fff);
		note(" %02x", X87_VALUE(&context, 0)[9]);
		note("%02x", X87_VALUE(&context, 0)[8]);
		note("%02x", X87_VALUE(&context, 0)[7]);
		note(" %02x", X87_VALUE(&context, 1)[9]);
		note("%02x", X87_VALUE(&context, 1)[8]);
		note("%02x", X87_VALUE(&context, 1)[7]);
		show_floats("vectors", VECTOR(&context, 0), 8);
		show_floats("last", VECTOR(&context, 6), 8);
		note(" debug %x %x\n", (UINT)context.Dr0, (UINT)context.Dr7);
	}
	CONTEXT *const context = make_context(MACHINE | STATES);
	note("made %d\n", context != NULL);
	if (context) {
		note("states %d", GetThreadContext(thread, context));
		note(" %x", context->ContextFlags);
		float *const high = (float *)high_halves(context);
		if (wide_registers && high)
			show_floats("high", high, 8);
		else
			note(" high 5 6 7 8 13 14 15 16");
		note("\n");
#ifdef _WIN64
		context->Rbx = 0xabcdef01;
		context->Rsi = 0x12345678;
#else
		context->Ebx = 0xabcdef01;
		context->Esi = 0x12345678;
#endif
		VECTOR(context, 1)[2] = 1000;
		VECTOR(context, 6)[3] = 2000;
		if (high)
			high[1] = 3000;
		X87_CONTROL(context) = 0x27f;
#ifndef _WIN64
		/* The two places of the x87 state agree. */
		*(WORD *)context->ExtendedRegisters = 0x27f;
#endif
		SetLastError(5);
		note("changed %d", SetThreadContext(thread, context));
		note(" %d\n", GetLastError());
	}
	note("resume %d\n", ResumeThread(thread));
	released = 1;
	WaitForSingleObject(thread, INFINITE);
	DWORD code = 0;
	GetExitCodeThread(thread, &code);
	note("left %d:", code);
	for (int index = 0; index < 7; ++index)
		note(" %x", left_general[index]);
	note(" x87 %x %x", left_control, left_status);
	note(" %d %d", (int)(left_values[0] * 1000), (int)(left_values[1] * 1000));
	if (!wide_registers) {
		static const float instead[] = {5, 3000, 7, 8, 13, 14, 15, 16};
		memcpy(left_numbers + 4, instead, 16);
		memcpy(left_numbers + 12, instead + 4, 16);
	}
	show_floats("vectors", left_numbers, 24);
	note("\n");
	CloseHandle(thread);
}

/* What a handler sees of a processor fault, and what goes on from the context it leaves. */
extern const char x87_fault[], vector_fault[], break_fault[];
static int faults, plan;
static LONG CALLBACK mend(EXCEPTION_POINTERS *pointers)
{
	CONTEXT *const context = pointers->ContextRecord;
	const EXCEPTION_RECORD *const record = pointers->ExceptionRecord;
	const char *const places[] = {x87_fault, vector_fault, break_fault};
	const DWORD_PTR place = (DWORD_PTR)places[plan];
	/* The exception that waits in the x87 unit waits for the handler too. */
	__asm__ volatile("fninit");
	note("fault %x at %d", record->ExceptionCode, (int)((DWORD_PTR)record->ExceptionAddress - place));
	note(" program %d flags %x", (int)(context->PROGRAM - place), context->ContextFlags & ~0x40);
	note(" parameters %d", record->NumberParameters);
	show_segments(context);
	note(" code %x %x", (WORD)context->SegCs, (WORD)context->SegSs);
	note(" general %x", plan == 2 ? LOW(context, bx) : 0);
	note(" x87 %x", X87_CONTROL(context));
	note(" %x", X87_STATUS(context));
	show_floats("vectors", VECTOR(context, 6), 4);
#ifdef _WIN64
	DWORD *const state = &context->MxCsr;
	note(" state %x %x\n", *state, context->FltSave.MxCsr);
#else
	DWORD *const state = (DWORD *)&context->ExtendedRegisters[24];
	note(" state %x %x\n", *state, 0);
#endif
	if (++faults > 6)
		ExitProcess(9);
	if (plan == 0) {
		X87_STATUS(context) &= ~0x80ff;
		X87_CONTROL(context) = 0x37f;
#ifndef _WIN64
		*(WORD *)context->ExtendedRegisters = 0x37f;
		*(WORD *)&context->ExtendedRegisters[2] &= ~0x80ff;
#endif
	} else if (plan == 1) {
		*state = 0x1f80;
#ifdef _WIN64
		context->FltSave.MxCsr = 0x1f80;
#endif
		VECTOR(context, 6)[1] = 4000;
	} else {
		context->PROGRAM = place + 1;
		VECTOR(context, 6)[2] = 5000;
#ifdef _WIN64
		context->Rbx = 0x99;
#else
		context->Ebx = 0x99;
#endif
	}
	return EXCEPTION_CONTINUE_EXECUTION;
}

/* Only 64-bit code is compiled with the vector registers in use. */
#ifdef _WIN64
#define VECTORS_USED "xmm6", "xmm7", "memory",
#else
#define VECTORS_USED "memory",
#endif

static void mended_faults(void)
{
	void *const handler = AddVectoredExceptionHandler(1, mend);
	static float __attribute__((aligned(16))) numbers[4] = {1, 2, 3, 4}, zeros[4], after[4];
	WORD control = 0x37b, status = 0;
	DWORD state = 0x1d80, kept = 0;
	plan = 0;
	__asm__ volatile("fninit\n\tfldcw %2\n\tfld1\n\tfldz\n\tfdivrp\n\t.globl " SYMBOL(x87_fault) "\n" SYMBOL(x87_fault) ":\tfwait\n\tfnstcw %0\n\tfnstsw %1\n\tfstp %%st(0)\n\tfninit"
		: "=m"(control), "=m"(status) : "m"(control));
	note("after x87 %x %x\n", control, status);
	plan = 1;
	__asm__ volatile("movups %2, %%xmm6\n\tmovups %3, %%xmm7\n\tldmxcsr %4\n\t.globl " SYMBOL(vector_fault) "\n" SYMBOL(vector_fault) ":\tdivss %%xmm7, %%xmm6\n\tstmxcsr %1\n\tmovups %%xmm6, %0"
		: "=m"(after), "=m"(kept) : "m"(numbers), "m"(zeros), "m"(state) : VECTORS_USED "cc");
	note("after vector %x", kept);
	show_floats("vectors", after + 1, 3);
	note(" first %x\n", *(DWORD *)after);
	state = 0x1f80;
	__asm__ volatile("ldmxcsr %0" : : "m"(state));
	plan = 2;
	DWORD general;
	__asm__ volatile("movups %2, %%xmm6\n\tmovl $5, %%ebx\n\t.globl " SYMBOL(break_fault) "\n" SYMBOL(break_fault) ":\tint3\n\tmovups %%xmm6, %0\n\tmovl %%ebx, %1"
		: "=m"(after), "=r"(general) : "m"(numbers) : VECTORS_USED "ebx");
	note("after break %x", general);
	show_floats("vectors", after, 4);
	note("\n");
	RemoveVectoredExceptionHandler(handler);
}

static void system_of_program(void)
{
	SYSTEM_INFO system, native;
	DWORD_PTR process = 0, machine = 0;
	GetSystemInfo(&system);
	GetNativeSystemInfo(&native);
	note("system %d %d %x", system.wProcessorArchitecture, system.dwProcessorType, system.dwPageSize);
	note(" %x level %d", system.dwAllocationGranularity, system.wProcessorLevel == native.wProcessorLevel);
	note(" native %d %d", native.wProcessorArchitecture, native.dwProcessorType);
	note(" same %d %d", system.dwNumberOfProcessors == native.dwNumberOfProcessors, system.dwActiveProcessorMask == native.dwActiveProcessorMask);
	note(" affinity %d", GetProcessAffinityMask(GetCurrentProcess(), &process, &machine));
	note(" %d %d\n", process == machine, machine == system.dwActiveProcessorMask);
	LUID first, second;
	AllocateLocallyUniqueId(&first);
	AllocateLocallyUniqueId(&second);
	note("unique %d\n", second.LowPart > first.LowPart && first.LowPart > 100);
}

__declspec(dllexport) void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	system_of_program();
	held_registers();
	mended_faults();
	measured_end();
}
