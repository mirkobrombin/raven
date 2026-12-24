// The exceptions a program hears for what the processor refuses: an access violation says whether memory was read, written or run,
// one without an address of its own names all ones, a division tells a divisor of zero from a quotient too large, and a
// floating-point exception is the one the program unmasked. A fast fail ends the process past every handler. The exit code names
// the first check that failed.
#include <windows.h>

static EXCEPTION_RECORD heard;
static DWORD count;
static ULONG_PTR resume_at __attribute__((used)), resume_stack __attribute__((used));

/* Runs one instruction that faults; the handler goes on after it with the stack as it was. */
#ifdef _WIN64
#define ATTEMPT(body, ...) __asm__ volatile("movq %%rsp, resume_stack(%%rip)\n\tleaq 9f(%%rip), %%rax\n\tmovq %%rax, resume_at(%%rip)\n\t" \
	body "\n9:" : : __VA_ARGS__ : "rax", "rdx", "cc", "memory")
#else
#define ATTEMPT(body, ...) __asm__ volatile("movl %%esp, _resume_stack\n\tmovl $9f, _resume_at\n\t" body "\n9:" \
	: : __VA_ARGS__ : "eax", "edx", "cc", "memory")
#endif

static LONG CALLBACK hear(EXCEPTION_POINTERS *pointers)
{
	CONTEXT *context = pointers->ContextRecord;
	heard = *pointers->ExceptionRecord;
	++count;
#ifdef _WIN64
	context->Rip = resume_at;
	context->Rsp = resume_stack;
	context->FltSave.StatusWord = 0;
	context->FltSave.ControlWord = 0x37f;
	context->FltSave.MxCsr = context->MxCsr = 0x1f80;
#else
	const DWORD masked = 0x1f80;
	context->Eip = resume_at;
	context->Esp = resume_stack;
	__asm__ volatile("fninit\n\tldmxcsr %0" : : "m"(masked));
#endif
	return EXCEPTION_CONTINUE_EXECUTION;
}

static BOOL violated(DWORD code, ULONG_PTR access, const void *address)
{
	return heard.ExceptionCode == code && heard.NumberParameters == 2 && heard.ExceptionInformation[0] == access &&
		heard.ExceptionInformation[1] == (ULONG_PTR)address;
}

static int pages(void)
{
	DWORD old;
	ATTEMPT("movl $1, (%0)", "c"((ULONG_PTR)0x10));
	if (!violated(EXCEPTION_ACCESS_VIOLATION, 1, (void *)0x10))
		return 1;
	ATTEMPT("movl (%0), %%eax", "c"((ULONG_PTR)0x10));
	if (!violated(EXCEPTION_ACCESS_VIOLATION, 0, (void *)0x10))
		return 2;
	BYTE *page = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	if (!page)
		return 3;
	page[0] = 0xc3;
	ATTEMPT("call *%0", "c"(page));
	if (!violated(EXCEPTION_ACCESS_VIOLATION, 8, page) || heard.ExceptionAddress != page)
		return 4;
	if (!VirtualProtect(page, 4096, PAGE_READONLY, &old))
		return 5;
	ATTEMPT("addl $1, 8(%0)", "c"(page));
	if (!violated(EXCEPTION_ACCESS_VIOLATION, 1, page + 8))
		return 6;
	if (!VirtualProtect(page, 4096, PAGE_NOACCESS, &old))
		return 7;
	ATTEMPT("movl (%0), %%eax", "c"(page));
	if (!violated(EXCEPTION_ACCESS_VIOLATION, 0, page))
		return 8;
	if (!VirtualProtect(page, 4096, PAGE_READWRITE | PAGE_GUARD, &old))
		return 9;
	ATTEMPT("movl $1, 4(%0)", "c"(page));
	if (!violated(STATUS_GUARD_PAGE_VIOLATION, 1, page + 4))
		return 10;
	/* The guard went with the first touch. */
	const DWORD before = count;
	ATTEMPT("movl $1, 4(%0)", "c"(page));
	if (count != before)
		return 11;
	ATTEMPT("movaps 4(%0), %%xmm0", "c"(page));
	if (!violated(EXCEPTION_ACCESS_VIOLATION, 0, (void *)~(ULONG_PTR)0))
		return 12;
#ifdef _WIN64
	ATTEMPT("movl (%0), %%eax", "c"(0x8000000000000000ull));
	if (!violated(EXCEPTION_ACCESS_VIOLATION, 0, (void *)~(ULONG_PTR)0))
		return 13;
#endif
	return 0;
}

