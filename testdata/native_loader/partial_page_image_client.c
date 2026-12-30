#include <windows.h>

// partial_page_image.py makes this program's SizeOfImage end inside a page. The whole page belongs to the image, and nothing after it.
int raven_entry(void)
{
	BYTE *base = (BYTE *)GetModuleHandleW(NULL);
	const IMAGE_NT_HEADERS *headers = (const IMAGE_NT_HEADERS *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
	const DWORD size = headers->OptionalHeader.SizeOfImage;
	if (size % 0x1000 == 0)
		return 1;
	const DWORD mapped = (size + 0xfff) & ~0xfffu;
	MEMORY_BASIC_INFORMATION about;
	if (VirtualQuery(base + mapped - 1, &about, sizeof about) != sizeof about)
		return 2;
	if (about.State != MEM_COMMIT || about.Type != MEM_IMAGE || about.AllocationBase != base ||
		(BYTE *)about.BaseAddress + about.RegionSize != base + mapped)
		return 3;
	if (*(const volatile BYTE *)(base + mapped - 1))
		return 4;
	if (VirtualQuery(base + mapped, &about, sizeof about) != sizeof about || about.AllocationBase == base)
		return 5;
	return 0;
}
