/* The stream helpers of shcore, asked for by the API set that programs import them from: whole reads and writes, the start, the size, a
   copy, and strings with their length before them. The exit code names the first check that failed. */
#define COBJMACROS
#define CINTERFACE
#include <windows.h>
#include <ole2.h>

typedef HRESULT (WINAPI *transfer)(IStream *, void *, ULONG);

int raven_entry(void)
{
	const HMODULE library = LoadLibraryW(L"api-ms-win-shcore-stream-l1-1-0.dll");
	const transfer read = (transfer)(void *)GetProcAddress(library, "IStream_Read");
	const transfer write = (transfer)(void *)GetProcAddress(library, "IStream_Write");
	HRESULT (WINAPI *reset)(IStream *) = (void *)GetProcAddress(library, "IStream_Reset");
	HRESULT (WINAPI *size)(IStream *, ULARGE_INTEGER *) = (void *)GetProcAddress(library, "IStream_Size");
	HRESULT (WINAPI *copy)(IStream *, IStream *, DWORD) = (void *)GetProcAddress(library, "IStream_Copy");
	HRESULT (WINAPI *read_text)(IStream *, WCHAR **) = (void *)GetProcAddress(library, "IStream_ReadStr");
	HRESULT (WINAPI *write_text)(IStream *, const WCHAR *) = (void *)GetProcAddress(library, "IStream_WriteStr");
	IStream *(WINAPI *in_memory)(const BYTE *, UINT) = (void *)GetProcAddress(library, "SHCreateMemStream");
	if (!read || !write || !reset || !size || !copy || !read_text || !write_text || !in_memory)
		return 1;
	IStream *from = in_memory((const BYTE *)"0123456789", 10), *to = in_memory(NULL, 0);
	if (!from || !to)
		return 2;
	char text[16] = {0};
	ULARGE_INTEGER length;
	if (read(from, text, 4) || text[3] != '3' || read(from, text, 7) != E_FAIL || reset(from) || read(from, text, 10) || text[9] != '9')
		return 3;
	if (size(from, &length) || length.QuadPart != 10 || reset(from) || copy(from, to, 10) || size(to, &length) || length.QuadPart != 10)
		return 4;
	if (reset(from) || SUCCEEDED(copy(from, to, 11)))
		return 5;
	IStream_Release(to);
	if (!(to = in_memory(NULL, 0)) || write_text(to, L"Raven") || write(to, text, 2) || size(to, &length) || length.QuadPart != 14 || reset(to))
		return 6;
	WCHAR *back = NULL;
	if (read_text(to, &back) || lstrcmpW(back, L"Raven"))
		return 7;
	CoTaskMemFree(back);
	if (SUCCEEDED(read_text(to, &back)) || back)
		return 8;
	IStream_Release(from);
	IStream_Release(to);
	return 0;
}
