#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Long reads and writes, which the thread that asks for them makes itself: every byte, the counts and the file pointer, a read past the
 * end, memory that cannot be written, and two threads with a file each. Returns 0, or the number of the check that failed. */

#define SIZE (3 * 1024 * 1024 + 517)
static BYTE written[SIZE], reread[SIZE + 65536];
static volatile LONG wrong;

static BYTE expected(DWORD at) { return (BYTE)(at * 31 + (at >> 13)); }

static DWORD WINAPI cycle(LPVOID name)
{
	BYTE *piece = VirtualAlloc(NULL, 256 * 1024, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	HANDLE file = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	const BYTE mark = (BYTE)((LPCWSTR)name)[8];
	DWORD count;
	for (DWORD at = 0; at < 256 * 1024; ++at) piece[at] = (BYTE)(mark + at);
	for (int step = 0; step < 40; ++step)
		if (!WriteFile(file, piece, 256 * 1024, &count, NULL) || count != 256 * 1024) InterlockedIncrement(&wrong);
	SetFilePointer(file, 0, NULL, FILE_BEGIN);
	for (int step = 0; step < 40; ++step) {
		for (DWORD at = 0; at < 256 * 1024; at += 512) piece[at] = 0;
		if (!ReadFile(file, piece, 256 * 1024, &count, NULL) || count != 256 * 1024) InterlockedIncrement(&wrong);
		for (DWORD at = 0; at < 256 * 1024; at += 512) if (piece[at] != (BYTE)(mark + at)) InterlockedIncrement(&wrong);
	}
	if (!CloseHandle(file) || !DeleteFileW(name)) InterlockedIncrement(&wrong);
	return 0;
}

int __stdcall raven_entry(void)
{
	static const WCHAR name[] = L"C:\\long-transfer.dat";
	DWORD count = 7;
	for (DWORD at = 0; at < SIZE; ++at) written[at] = expected(at);
	HANDLE file = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (file == INVALID_HANDLE_VALUE) return 1;
	if (!WriteFile(file, written, SIZE - 100000, &count, NULL) || count != SIZE - 100000) return 2;
	if (!WriteFile(file, written + SIZE - 100000, 100000, &count, NULL) || count != 100000) return 3;
	if (GetFileSize(file, NULL) != SIZE || SetFilePointer(file, 0, NULL, FILE_CURRENT) != SIZE) return 4;
	if (SetFilePointer(file, 0, NULL, FILE_BEGIN) || !ReadFile(file, reread, 70001, &count, NULL) || count != 70001) return 5;
	if (SetFilePointer(file, 0, NULL, FILE_CURRENT) != 70001) return 6;
	/* More than there is: what is left, and then nothing. */
	if (!ReadFile(file, reread + 70001, SIZE, &count, NULL) || count != SIZE - 70001) return 7;
	for (DWORD at = 0; at < SIZE; ++at) if (reread[at] != expected(at)) return 8;
	if (!ReadFile(file, reread, 100000, &count, NULL) || count) return 9;
	BYTE *held = VirtualAlloc(NULL, 131072, MEM_COMMIT | MEM_RESERVE, PAGE_READONLY);
	SetFilePointer(file, 0, NULL, FILE_BEGIN);
	if (ReadFile(file, held, 131072, &count, NULL)) return 10;
	if (!ReadFile(file, reread, 131072, &count, NULL) || count != 131072 || reread[131071] != expected(SetFilePointer(file, 0, NULL, FILE_CURRENT) - 1)) return 11;
	if (!CloseHandle(file) || !DeleteFileW(name)) return 12;
	static WCHAR names[2][24] = {L"C:\\long-a.dat", L"C:\\long-b.dat"};
	HANDLE threads[2];
	for (int index = 0; index < 2; ++index) threads[index] = CreateThread(NULL, 0, cycle, names[index], 0, NULL);
	return WaitForMultipleObjects(2, threads, TRUE, 60000) != WAIT_OBJECT_0 ? 13 : wrong ? 14 : 0;
}
