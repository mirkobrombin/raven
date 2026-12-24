// Loops over 16 KiB that are mostly vector operands in memory, for what the alignment checks and the order of 256-bit accesses cost
// (docs/macos/translation.md). One WORKLOAD_* each: SSE, y = y * a + b with aligned operands, four per iteration; SSE4, the same with
// four vectors per iteration, as an unrolled loop has them; COPY, 32 bytes at a time at addresses that are not aligned; ADD, y = y + a
// with 32-byte operands that are not aligned.
//   x86_64-w64-mingw32-clang -O2 -mavx2 -fno-unroll-loops -nostdlib -fno-stack-protector -DWORKLOAD_SSE \
//       -Wl,--entry,raven_entry,--no-insert-timestamp -o sse.exe operand_cost.c
//   hvf_bench vm sse.exe 5 10000 loop
#include <immintrin.h>
#include <stdint.h>

enum { count = 4096 };
static _Alignas(64) float y[count + 16], a[count + 16], b[count + 16];
// So that the compiler neither knows the addresses nor makes them relative to RIP.
static float *volatile at_y = y, *volatile at_a = a, *volatile at_b = b;

__attribute__((noinline)) static void workload(void)
{
	float *to = at_y, *from = at_a, *with = at_b;
#if defined(WORKLOAD_SSE)
	(void)from;
	for (int i = 0; i < count; i += 4)
		__asm__ volatile("movaps (%0), %%xmm0\n\tmulps (%1), %%xmm0\n\taddps (%2), %%xmm0\n\tmovaps %%xmm0, (%0)"
			: : "r"(to + i), "r"(from + i), "r"(with + i) : "xmm0", "memory");
#elif defined(WORKLOAD_SSE4)
#define VECTOR(at) "movaps " at "(%0), %%xmm0\n\tmulps " at "(%1), %%xmm0\n\taddps " at "(%2), %%xmm0\n\tmovaps %%xmm0, " at "(%0)\n\t"
	for (int i = 0; i < count; i += 16)
		__asm__ volatile(VECTOR("0") VECTOR("16") VECTOR("32") VECTOR("48") : : "r"(to + i), "r"(from + i), "r"(with + i) : "xmm0", "memory");
#elif defined(WORKLOAD_COPY)
	(void)with;
	for (int i = 0; i < count; i += 8)
		_mm256_storeu_ps(to + 1 + i, _mm256_loadu_ps(from + 1 + i));
#elif defined(WORKLOAD_ADD)
	(void)with;
	for (int i = 0; i < count; i += 8)
		_mm256_storeu_ps(to + 1 + i, _mm256_add_ps(_mm256_loadu_ps(to + 1 + i), _mm256_loadu_ps(from + 1 + i)));
#endif
	_mm256_zeroupper();
}

uint64_t raven_entry(uint64_t calls)
{
	while (calls--)
		workload();
	return *(const uint32_t *)at_y;
}
