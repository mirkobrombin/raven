// Reservations of the sizes a heap grows by, and the process heap itself, behave as Windows memory does (commit, decommit, protection,
// release) and are written to a file from where they lie. The test reads the runtime's call accounting: the host must reach those buffers
// without copying them out of the guest. The exit code names the first check that failed.
#include <windows.h>

static int written(HANDLE file, const unsigned char *buffer, DWORD size)
{
	DWORD done = 0;
	return WriteFile(file, buffer, size, &done, NULL) && done == size;
}

int raven_entry(void)
{
	unsigned char *whole = VirtualAlloc(NULL, 1 << 20, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (!whole)
		return 1;
	for (DWORD i = 0; i < 65536; ++i)
		whole[i] = (unsigned char)(i * 7);
	unsigned char *reserved = VirtualAlloc(NULL, 2 << 20, MEM_RESERVE, PAGE_NOACCESS);
	if (!reserved)
		return 2;
	unsigned char *page = VirtualAlloc(reserved + 65536, 65536, MEM_COMMIT, PAGE_READWRITE);
	if (page != reserved + 65536)
		return 3;
	page[0] = 0x5a;
	page[65535] = 0xa5;
	// Pages given back and taken again come back zeroed.
	if (!VirtualFree(page, 65536, MEM_DECOMMIT) || VirtualAlloc(page, 65536, MEM_COMMIT, PAGE_READWRITE) != page)
		return 4;
	if (page[0] || page[65535])
		return 5;
	DWORD old = 0;
	if (!VirtualProtect(page, 4096, PAGE_READONLY, &old) || old != PAGE_READWRITE)
		return 6;
	MEMORY_BASIC_INFORMATION info;
	if (!VirtualQuery(page, &info, sizeof(info)) || info.Protect != PAGE_READONLY || info.AllocationBase != reserved)
		return 7;
	unsigned char *block = HeapAlloc(GetProcessHeap(), 0, 32768);
	if (!block)
		return 8;
	for (DWORD i = 0; i < 32768; ++i)
		block[i] = (unsigned char)(i * 13);
	HANDLE file = CreateFileW(L"C:\\shared-reservation.bin", GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return 9;
	if (!written(file, whole, 65536) || !written(file, block, 32768))
		return 10;
	unsigned char back[4096];
	DWORD done = 0;
	if (SetFilePointer(file, 65536 - 2048, NULL, FILE_BEGIN) != 65536 - 2048 || !ReadFile(file, back, sizeof(back), &done, NULL) ||
		done != sizeof(back))
		return 11;
	for (DWORD i = 0; i < sizeof(back); ++i)
		if (back[i] != (i < 2048 ? whole[65536 - 2048 + i] : block[i - 2048]))
			return 12;
	CloseHandle(file);
	if (!HeapFree(GetProcessHeap(), 0, block) || !VirtualFree(reserved, 0, MEM_RELEASE) || !VirtualFree(whole, 0, MEM_RELEASE))
		return 13;
	return 0;
}
