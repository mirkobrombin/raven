#include "bench.h"

/* What a program's work with files and the registry costs: many small files made, found, read and removed, one large file written to the
 * disk and read back, and keys made, read, listed and removed. */

#define FILES 2000
#define SMALL 4096
#define BLOCK (1024 * 1024)
#define BLOCKS 128
#define KEYS 1000
#define READS 20000

static unsigned char block[BLOCK];
static wchar_t path[MAX_PATH];

static HANDLE open_file(const wchar_t *name, DWORD access, DWORD disposition)
{
	return CreateFileW(name, access, 0, NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
}

static void small_files(void)
{
	DWORD count;
	bench_check("folder", CreateDirectoryW(L"C:\\bench", NULL));
	LONGLONG start = bench_now();
	for (unsigned index = 0; index < FILES; ++index) {
		wsprintfW(path, L"C:\\bench\\file%u.dat", index);
		HANDLE file = open_file(path, GENERIC_WRITE, CREATE_NEW);
		bench_check("create", file != INVALID_HANDLE_VALUE && WriteFile(file, block, SMALL, &count, NULL) && count == SMALL);
		CloseHandle(file);
	}
	bench_report("file_create", start, FILES);

	start = bench_now();
	for (unsigned index = 0; index < FILES; ++index) {
		wsprintfW(path, L"C:\\bench\\file%u.dat", index);
		HANDLE file = open_file(path, GENERIC_READ, OPEN_EXISTING);
		bench_check("read", file != INVALID_HANDLE_VALUE && ReadFile(file, block, SMALL, &count, NULL) && count == SMALL);
		CloseHandle(file);
	}
	bench_report("file_open_read", start, FILES);

	start = bench_now();
	unsigned found = 0;
	WIN32_FIND_DATAW data;
	HANDLE search = FindFirstFileW(L"C:\\bench\\*.dat", &data);
	bench_check("find", search != INVALID_HANDLE_VALUE);
	do
		++found;
	while (FindNextFileW(search, &data));
	FindClose(search);
	bench_check("find all", found == FILES);
	bench_report("file_list", start, FILES);

	start = bench_now();
	for (unsigned index = 0; index < FILES; ++index) {
		wsprintfW(path, L"C:\\bench\\file%u.dat", index);
		bench_check("delete", DeleteFileW(path));
	}
	bench_report("file_delete", start, FILES);
}

