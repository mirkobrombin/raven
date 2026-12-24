// The three ways a program learns about its processor agree: the cpuid and xgetbv instructions, IsProcessorFeaturePresent and
// KUSER_SHARED_DATA, whose ProcessorFeatures and XState programs read without a call. The exit code names the first check that failed;
// from 100 on it is 100 and the number of a feature the shared page answers otherwise, from 200 on one the processor answers otherwise.
#define _WIN32_WINNT 0x0a00
#include <windows.h>

#define SHARED 0x7ffe0000u

typedef struct {
	DWORD eax, ebx, ecx, edx;
} registers;

typedef struct {
	BYTE feature, reg, bit;
	DWORD leaf;
} source;

/* The features whose answer is one bit of cpuid; reg counts eax, ebx, ecx, edx. */
static const source sources[] = {
	{2, 3, 8, 1}, {3, 3, 23, 1}, {8, 3, 4, 1}, {9, 3, 6, 1}, {10, 3, 26, 1}, {13, 2, 0, 1}, {14, 2, 13, 1}, {17, 2, 27, 1},
	{28, 2, 30, 1}, {36, 2, 9, 1}, {37, 2, 19, 1}, {38, 2, 20, 1}, {42, 1, 9, 7}, {60, 1, 8, 7}, {32, 3, 27, 0x80000001u}};

static registers cpuid(DWORD leaf, DWORD part)
{
	registers answer = {0, 0, 0, 0};
	DWORD highest = leaf & 0x80000000u, unused_c = 0, unused_d, unused_b;
	__asm__ volatile("cpuid" : "+a"(highest), "=b"(unused_b), "+c"(unused_c), "=d"(unused_d));
	if (leaf > highest)
		return answer;
	answer.eax = leaf;
	answer.ecx = part;
	__asm__ volatile("cpuid" : "+a"(answer.eax), "=b"(answer.ebx), "+c"(answer.ecx), "=d"(answer.edx));
	return answer;
}

int raven_entry(void)
{
	const volatile BYTE *features = (const volatile BYTE *)(ULONG_PTR)(SHARED + 0x274);
	for (DWORD number = 0; number < 64; ++number)
		if (!!IsProcessorFeaturePresent(number) != features[number])
			return 100 + (int)number;
	if (IsProcessorFeaturePresent(64) || IsProcessorFeaturePresent(0xffffffffu))
		return 1;
	for (unsigned index = 0; index < sizeof sources / sizeof *sources; ++index) {
		const registers answer = cpuid(sources[index].leaf, 0);
		const DWORD words[4] = {answer.eax, answer.ebx, answer.ecx, answer.edx};
		if (features[sources[index].feature] != (words[sources[index].reg] >> sources[index].bit & 1))
			return 200 + sources[index].feature;
	}

	const volatile DWORD *state = (const volatile DWORD *)(ULONG_PTR)(SHARED + 0x3d8);
	const registers first = cpuid(1, 0);
	if (!(first.ecx >> 27 & 1))
		return state[0] || state[4] || features[39] ? 2 : 0;
	DWORD low, high;
	__asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
	if (state[0] != (low & 7) || state[1])
		return 3;
	if (features[39] != ((low & 4) && (first.ecx >> 28 & 1)) || features[40] != (features[39] && (cpuid(7, 0).ebx >> 5 & 1)))
		return 4;
	/* Features: the offset and the size of each component, from 0x3f0 on. */
	const volatile DWORD *parts = (const volatile DWORD *)(ULONG_PTR)(SHARED + 0x3f0);
	if (parts[0] != 0 || parts[1] != 160 || parts[2] != 160 || parts[3] != 256)
		return 5;
	if (low & 4) {
		const registers upper = cpuid(0xd, 2);
		if (parts[4] != upper.ebx || parts[5] != upper.eax || state[4] != upper.ebx + upper.eax)
			return 6;
	} else if (state[4] != 576) {
		return 7;
	}
#ifdef _WIN64
	if (GetEnabledXStateFeatures() != state[0])
		return 8;
#endif
	return 0;
}
