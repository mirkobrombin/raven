// The SSE2 math entry points of the 32-bit C runtime take their argument in xmm0 (the second one of atan2 and pow in xmm1) and give the
// result back in xmm0, as 32-bit programs built for SSE2 call them. The exit code names the first function that is missing or wrong.
#include <windows.h>

static double unary(void *function, double x)
{
	double result;
	__asm__ volatile("movsd %1, %%xmm0\n\tcall *%2\n\tmovsd %%xmm0, %0" : "=m"(result) : "m"(x), "r"(function)
		: "eax", "ecx", "edx", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "memory", "cc");
	return result;
}

static double binary(void *function, double x, double y)
{
	double result;
	__asm__ volatile("movsd %1, %%xmm0\n\tmovsd %2, %%xmm1\n\tcall *%3\n\tmovsd %%xmm0, %0" : "=m"(result) : "m"(x), "m"(y), "r"(function)
		: "eax", "ecx", "edx", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "memory", "cc");
	return result;
}

static int close_to(double value, double expected)
{
	const double difference = value - expected;
	return difference < 1e-12 && difference > -1e-12;
}

int raven_entry(void)
{
	static const struct {
		const char *name;
		double x, y, expected;
	} cases[] = {
		{"_libm_sse2_sin_precise", 0.5, 0, 0.479425538604203}, {"_libm_sse2_cos_precise", 0.5, 0, 0.8775825618903728},
		{"_libm_sse2_tan_precise", 0.5, 0, 0.5463024898437905}, {"_libm_sse2_asin_precise", 0.5, 0, 0.5235987755982989},
		{"_libm_sse2_acos_precise", 0.5, 0, 1.0471975511965979}, {"_libm_sse2_atan_precise", 0.5, 0, 0.4636476090008061},
		{"_libm_sse2_sqrt_precise", 2.0, 0, 1.4142135623730951}, {"_libm_sse2_exp_precise", 1.0, 0, 2.718281828459045},
		{"_libm_sse2_atan2_precise", 1.0, 2.0, 0.4636476090008061}, {"_libm_sse2_pow_precise", 2.0, 10.0, 1024.0},
	};
	HMODULE runtime = LoadLibraryW(L"ucrtbase.dll");
	if (!runtime)
		return 100;
	for (int i = 0; i < (int)(sizeof(cases) / sizeof(*cases)); i++) {
		void *function = (void *)GetProcAddress(runtime, cases[i].name);
		const int pair = i >= 8;
		if (!function || !close_to(pair ? binary(function, cases[i].x, cases[i].y) : unary(function, cases[i].x), cases[i].expected))
			return i + 1;
	}
	return 0;
}
