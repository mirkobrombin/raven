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

/* The figures are per mebibyte. */
static void large_file(void)
{
	DWORD count;
	HANDLE file = open_file(L"C:\\bench\\large.dat", GENERIC_READ | GENERIC_WRITE, CREATE_NEW);
	bench_check("large file", file != INVALID_HANDLE_VALUE);
	LONGLONG start = bench_now();
	for (unsigned index = 0; index < BLOCKS; ++index)
		bench_check("large write", WriteFile(file, block, BLOCK, &count, NULL) && count == BLOCK);
	bench_report("large_write_mib", start, BLOCKS);
	bench_check("rewind", SetFilePointer(file, 0, NULL, FILE_BEGIN) == 0);
	start = bench_now();
	for (unsigned index = 0; index < BLOCKS; ++index)
		bench_check("large read", ReadFile(file, block, BLOCK, &count, NULL) && count == BLOCK);
	bench_report("large_read_mib", start, BLOCKS);
	CloseHandle(file);
	bench_check("large delete", DeleteFileW(L"C:\\bench\\large.dat") && RemoveDirectoryW(L"C:\\bench"));
}

static void registry(void)
{
	HKEY root, key;
	wchar_t name[32];
	DWORD value = 7, size;
	bench_check("root key", !RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Bench", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &root, NULL));
	LONGLONG start = bench_now();
	for (unsigned index = 0; index < KEYS; ++index) {
		wsprintfW(name, L"key%u", index);
		bench_check("key", !RegCreateKeyExW(root, name, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL) &&
			!RegSetValueExW(key, L"value", 0, REG_DWORD, (const BYTE *)&value, sizeof(value)));
		RegCloseKey(key);
	}
	bench_report("registry_create", start, KEYS);

	bench_check("open key", !RegOpenKeyExW(root, L"key500", 0, KEY_READ, &key));
	start = bench_now();
	for (unsigned index = 0; index < READS; ++index) {
		size = sizeof(value);
		bench_check("value", !RegQueryValueExW(key, L"value", NULL, NULL, (BYTE *)&value, &size) && value == 7);
	}
	bench_report("registry_read", start, READS);
	RegCloseKey(key);

	start = bench_now();
	for (unsigned index = 0; index < KEYS; ++index) {
		size = ARRAYSIZE(name);
		bench_check("list keys", !RegEnumKeyExW(root, index, name, &size, NULL, NULL, NULL, NULL));
	}
	bench_report("registry_list", start, KEYS);

	start = bench_now();
	for (unsigned index = 0; index < KEYS; ++index) {
		wsprintfW(name, L"key%u", index);
		bench_check("delete key", !RegDeleteKeyW(root, name));
	}
	bench_report("registry_delete", start, KEYS);
	RegCloseKey(root);
	RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Bench");
}

void __stdcall entry(void)
{
	for (unsigned index = 0; index < BLOCK; ++index)
		block[index] = (unsigned char)(index * 31 + index / 256);
	small_files();
	large_file();
	registry();
	bench_done();
}
