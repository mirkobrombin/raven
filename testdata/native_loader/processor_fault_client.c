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

static int divisions(void)
{
	static volatile int minus = -1;
	static volatile BYTE none;
	ATTEMPT("xorl %%edx, %%edx\n\tdivl %0", "c"(0));
	if (heard.ExceptionCode != EXCEPTION_INT_DIVIDE_BY_ZERO || heard.NumberParameters)
		return 20;
	ATTEMPT("movl $0x80000000, %%eax\n\tcltd\n\tidivl %0", "m"(minus));
	if (heard.ExceptionCode != EXCEPTION_INT_OVERFLOW || heard.NumberParameters)
		return 21;
	ATTEMPT("movl $1, %%eax\n\tdivb %0", "m"(none));
	return heard.ExceptionCode == EXCEPTION_INT_DIVIDE_BY_ZERO ? 0 : 22;
}

static int floats(void)
{
	static const WORD divide = 0x37b, invalid = 0x37e;
	static const DWORD vector_divide = 0x1d80;
	/* The inexact quotient leaves a masked flag that must not name the exception. */
	ATTEMPT("fninit\n\tfldcw %0\n\tfldpi\n\tfld1\n\tfdiv %%st(1), %%st\n\tfldz\n\tfld1\n\tfdiv %%st(1), %%st\n\tfwait", "m"(divide));
	if (heard.ExceptionCode != EXCEPTION_FLT_DIVIDE_BY_ZERO)
		return 30;
	ATTEMPT("fninit\n\tfldcw %0\n\tfstp %%st(0)\n\tfwait", "m"(invalid));
	if (heard.ExceptionCode != EXCEPTION_FLT_STACK_CHECK)
		return 31;
	ATTEMPT("ldmxcsr %0\n\tmovl $0x3f800000, %%eax\n\tmovd %%eax, %%xmm0\n\txorps %%xmm1, %%xmm1\n\tdivss %%xmm1, %%xmm0", "m"(vector_divide));
#ifdef _WIN64
	if (heard.ExceptionCode != EXCEPTION_FLT_DIVIDE_BY_ZERO)
		return 32;
#else
	if (heard.ExceptionCode != STATUS_FLOAT_MULTIPLE_TRAPS)
		return 32;
#endif
	/* Beside a zero, MXCSR with the flag of the exception raised. */
	if (heard.NumberParameters != 2 || heard.ExceptionInformation[0] || heard.ExceptionInformation[1] != (vector_divide | 4))
		return 33;
	return 0;
}

static int fast_fail(void)
{
	WCHAR path[MAX_PATH], line[] = L"fault fail";
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION child;
	DWORD code = 0;
	if (!GetModuleFileNameW(NULL, path, MAX_PATH) || !CreateProcessW(path, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &child))
		return 40;
	if (WaitForSingleObject(child.hProcess, 20000) != WAIT_OBJECT_0 || !GetExitCodeProcess(child.hProcess, &code))
		return 41;
	return code == STATUS_STACK_BUFFER_OVERRUN ? 0 : 42;
}

int raven_entry(void)
{
	if (!AddVectoredExceptionHandler(1, hear))
		return 50;
	const WCHAR *line = GetCommandLineW();
	if (line[lstrlenW(line) - 1] == L'l') {
		ATTEMPT("int $0x29", "c"(7));
		return 0;
	}
	int failed = pages();
	if (!failed)
		failed = divisions();
	if (!failed)
		failed = floats();
	return failed ? failed : fast_fail();
}
