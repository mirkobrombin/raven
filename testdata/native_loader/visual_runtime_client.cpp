// The runtime libraries of Visual C++ for a program that brings none of them: each loads and has the names of its time, std::exception and
// its members work, an exception kept in a pointer is thrown again after its catch block is over, and, for 64-bit programs, a function whose
// exception tables are the packed ones of Visual C++ 2019 catches what it should and destroys its locals. Built for both widths; the entry
// returns the number of the first check that failed.
extern "C" {
__declspec(dllimport) void *__stdcall LoadLibraryA(const char *);
__declspec(dllimport) void *__stdcall GetProcAddress(void *, const char *);
__declspec(dllimport) int __stdcall lstrcmpA(const char *, const char *);
// The table every type descriptor points to, which a program links statically as the Microsoft libraries do.
extern const void *const type_info_table[1] __asm__("??_7type_info@@6B@") = {nullptr};
}

#ifdef _WIN64
#define NAME(name32, name64) name64
#define THISCALL
#else
#define NAME(name32, name64) name32
#define THISCALL __thiscall
#endif
#define CHECK(condition) do { ++check; if (!(condition)) return check; } while (0)

static int copied, destroyed;

struct Failure {
	int value;
	explicit Failure(int value) : value(value) {}
	Failure(const Failure &other) : value(other.value) { ++copied; }
	~Failure() { ++destroyed; }
};

struct Exception {
	const void *const *table;
	const char *message;
	int owned;
};
struct Pointer {
	void *kept, *unused;
};

__declspec(noinline) static void thrower(int value)
{
	if (value < 0)
		throw char(value);
	if (value > 1000)
		throw Failure(value);
	throw value;
}

static void (__cdecl *rethrow)(const Pointer *);

__declspec(noinline) static int thrown_again(const Pointer *pointer)
{
	try {
		rethrow(pointer);
	} catch (const Failure &failure) {
		return failure.value;
	}
	return -1;
}

static int told;
static void __cdecl invalid(const wchar_t *, const wchar_t *, const wchar_t *, unsigned line, __SIZE_TYPE__) { told = int(line); }

#ifdef _WIN64
extern "C" {
void *packed_handler;
int packed_guards;
int packed(void (*body)(int), int value);
}

// int packed(body, value) as if written: try { Guard guard; body(value); return -1; } catch (int caught) { return caught + 1000; }
// Its states are 0 in the try block, 1 with the guard built and 2 in the catch block.
__asm__(R"(
	.text
packed_thunk:
	jmpq *packed_handler(%rip)
packed_guard:
	incl packed_guards(%rip)
	retq
packed_catch:
	xorl %eax, %eax
	retq
	.globl packed
	.def packed; .scl 2; .type 32; .endef
	.seh_proc packed
packed:
	subq $72, %rsp
	.seh_stackalloc 72
	.seh_endprologue
	movq %rcx, %rax
	movl %edx, %ecx
packed_try:
	callq *%rax
packed_after:
	nop
	movl $-1, %eax
packed_out:
	addq $72, %rsp
	retq
packed_caught:
	movl 32(%rsp), %eax
	addl $1000, %eax
	jmp packed_out
	.seh_handler packed_thunk, @unwind, @except
	.seh_handlerdata
	.rva packed_function
	.text
	.seh_endproc
	.section .rdata,"dr"
packed_function:
	.byte 8 | 16 | 32
	.rva packed_unwind
	.rva packed_tries
	.rva packed_states
packed_unwind:
	.byte 3 << 1
	.byte (1 << 2) << 1
	.byte (1 << 2 | 3) << 1
	.rva packed_guard
	.byte (7 << 2) << 1
packed_tries:
	.byte 1 << 1, 0 << 1, 1 << 1, 2 << 1
	.rva packed_catches
packed_catches:
	.byte 1 << 1, 2 | 4 | 16
	.rva "??_R0H@8"
	.byte 32 << 1
	.rva packed_catch
	.byte (packed_caught - packed) << 1
packed_states:
	.byte 3 << 1
	.byte 0, 0
	.byte (packed_try - packed) << 1, 2 << 1
	.byte (packed_after + 1 - packed_try) << 1, 0
	.text
)");

__declspec(noinline) static int around(int value)
{
	try {
		return packed(thrower, value);
	} catch (char caught) {
		return caught;
	}
}

static void quiet(int) {}
#endif
