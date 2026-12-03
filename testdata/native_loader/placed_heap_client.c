// A heap a 32-bit program builds over memory of its own, as DirectComposition does for the buffer it shares with its compositor: every
// block lies in that memory, through ntdll's calls and kernel32's, until it is full; blocks keep their size and contents, come back when
// freed, and a heap given more reserve than commit commits the rest as it grows. The exit code names the first check that failed.
#include <windows.h>

typedef PVOID (NTAPI *create_heap)(ULONG, PVOID, SIZE_T, SIZE_T, PVOID, PVOID);
typedef PVOID (NTAPI *allocate)(PVOID, ULONG, SIZE_T);
typedef BOOLEAN (NTAPI *release)(PVOID, ULONG, PVOID);
typedef SIZE_T (NTAPI *measure)(PVOID, ULONG, PVOID);
typedef PVOID (NTAPI *destroy)(PVOID);

static int inside(const void *block, SIZE_T size, const BYTE *base, SIZE_T length)
{
	return block && (const BYTE *)block >= base && (const BYTE *)block + size <= base + length;
}

int raven_entry(void)
{
	HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	create_heap create = (create_heap)GetProcAddress(ntdll, "RtlCreateHeap");
	allocate alloc = (allocate)GetProcAddress(ntdll, "RtlAllocateHeap");
	release free_block = (release)GetProcAddress(ntdll, "RtlFreeHeap");
	measure size_of = (measure)GetProcAddress(ntdll, "RtlSizeHeap");
	destroy destroy_heap = (destroy)GetProcAddress(ntdll, "RtlDestroyHeap");
	if (!create || !alloc || !free_block || !size_of || !destroy_heap)
		return 1;
	BYTE *base = VirtualAlloc(NULL, 0x4000, MEM_COMMIT, PAGE_READWRITE);
	PVOID heap = base ? create(HEAP_NO_SERIALIZE, base, 0x4000, 0x4000, NULL, NULL) : NULL;
	if (!heap)
		return 2;
	BYTE *first = alloc(heap, 0, 0x50), *second = alloc(heap, HEAP_ZERO_MEMORY, 0x50);
	if (!inside(first, 0x50, base, 0x4000) || !inside(second, 0x50, base, 0x4000) || (first < second ? first + 0x50 > second :
		second + 0x50 > first))
		return 3;
	for (int index = 0; index < 0x50; ++index)
		if (second[index])
			return 4;
	if (size_of(heap, 0, first) != 0x50)
		return 5;
	BYTE *third = HeapAlloc(heap, 0, 0x20);
	if (!inside(third, 0x20, base, 0x4000) || HeapSize(heap, 0, third) != 0x20)
		return 6;
	for (int index = 0; index < 0x20; ++index)
		third[index] = (BYTE)index;
	third = HeapReAlloc(heap, 0, third, 0x200);
	if (!inside(third, 0x200, base, 0x4000) || third[0x1f] != 0x1f)
		return 7;
	BYTE *blocks[256];
	int count = 0;
	while (count < 256 && (blocks[count] = alloc(heap, 0, 0x100)))
		if (!inside(blocks[count++], 0x100, base, 0x4000))
			return 8;
	if (count == 256 || count < 8)
		return 9;
	while (count)
		if (!free_block(heap, 0, blocks[--count]))
			return 10;
	if (!inside(alloc(heap, 0, 0x1000), 0x1000, base, 0x4000))
		return 11;
	BYTE *wide = VirtualAlloc(NULL, 0x10000, MEM_RESERVE, PAGE_READWRITE);
	if (!wide || !VirtualAlloc(wide, 0x1000, MEM_COMMIT, PAGE_READWRITE))
		return 12;
	PVOID growing = create(HEAP_NO_SERIALIZE, wide, 0x10000, 0x1000, NULL, NULL);
	BYTE *large = growing ? alloc(growing, 0, 0x3000) : NULL;
	if (!inside(large, 0x3000, wide, 0x10000))
		return 13;
	large[0x2fff] = 1;
	if (destroy_heap(growing) || destroy_heap(heap))
		return 14;
	return 0;
}
