// The 64-bit arithmetic and stack helpers the 32-bit ntdll exports, which libraries built with MSVC import from it: multiplication,
// division and remainder pop their two operands, shifts take the value in edx:eax and the count in cl, _chkstk moves the stack down by eax
// a page at a time, and _ftol2_sse converts st(0). The exit code names the first check that failed.
#include <windows.h>

typedef long long (__stdcall *signed_pair)(long long, long long);
typedef unsigned long long (__stdcall *unsigned_pair)(unsigned long long, unsigned long long);

static void *helper(const char *name) { return (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name); }

static unsigned long long shift(void *function, unsigned long long value, unsigned char count)
{
	unsigned long low = (unsigned long)value, high = (unsigned long)(value >> 32);
	__asm__ volatile("call *%2" : "+a"(low), "+d"(high) : "r"(function), "c"(count) : "memory", "cc");
	return (unsigned long long)high << 32 | low;
}

static unsigned long stack_drop(void *function, unsigned long size)
{
	unsigned long before, after;
	__asm__ volatile("movl %%esp, %0\n\tmovl %2, %%eax\n\tcall *%3\n\tmovl %%esp, %1\n\tmovl %0, %%esp"
		: "=&r"(before), "=&r"(after) : "r"(size), "r"(function) : "eax", "memory", "cc");
	return before - after;
}

static long long to_integer(void *function, double value)
{
	unsigned long low, high;
	__asm__ volatile("fldl %2\n\tcall *%3" : "=a"(low), "=d"(high) : "m"(value), "r"(function) : "ecx", "memory", "cc", "st");
	return (long long)((unsigned long long)high << 32 | low);
}

int raven_entry(void)
{
	signed_pair multiply = helper("_allmul"), divide = helper("_alldiv"), remainder = helper("_allrem");
	unsigned_pair divide_unsigned = helper("_aulldiv"), remainder_unsigned = helper("_aullrem");
	void *left = helper("_allshl"), *right = helper("_allshr"), *right_unsigned = helper("_aullshr"), *probe = helper("_chkstk");
	void *convert = helper("_ftol2_sse");
	double (__cdecl *round_up)(double) = helper("ceil");
	void *(__cdecl *fill)(void *, int, size_t) = helper("memset");
	if (!multiply || !divide || !remainder || !divide_unsigned || !remainder_unsigned || !left || !right || !right_unsigned || !probe ||
		!convert || !round_up || !fill)
		return 1;
	if (multiply(0x123456789LL, -0x10000LL) != -0x1234567890000LL || multiply(3, 5) != 15)
		return 2;
	if (divide(-0x1234567890LL, 0x10) != -0x123456789LL || remainder(-0x1234567891LL, 0x10) != -1)
		return 3;
	if (divide_unsigned(0xfedcba9876543210ULL, 0x100000000ULL) != 0xfedcba98ULL || remainder_unsigned(0xfedcba9876543210ULL, 0x100000000ULL) != 0x76543210ULL)
		return 4;
	if (shift(left, 0x80000001ULL, 33) != 0x200000000ULL || shift(left, 1, 64) != 0)
		return 5;
	if (shift(right, 0x8000000000000000ULL, 36) != 0xfffffffff8000000ULL || shift(right_unsigned, 0x8000000000000000ULL, 36) != 0x8000000ULL)
		return 6;
	if (stack_drop(probe, 0x3000) != 0x3000 || stack_drop(probe, 16) != 16)
		return 7;
	if (to_integer(convert, -2.75) != -2 || to_integer(convert, 4294967296.5) != 4294967296LL)
		return 8;
	char bytes[8] = {0};
	if (round_up(1.25) != 2.0 || fill(bytes, 7, 5) != bytes || bytes[4] != 7 || bytes[5])
		return 9;
	return 0;
}
