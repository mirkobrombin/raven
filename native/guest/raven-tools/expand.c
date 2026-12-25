/* expand.exe: EXPAND [-R] source [destination], EXPAND -D cabinet [-F:files], EXPAND cabinet -F:files destination. It opens files COMPRESS made and
   takes files out of cabinets, as EXPAND /? describes. The exit code is 0 on success. */

#include "tool.h"
#include <fdi.h>
#include <lzexpand.h>

static struct {
	const WCHAR *pattern;
	WCHAR *target;
	BOOL listing;
	DWORD count;
} wanted;

static void put_error(const WCHAR *message, const WCHAR *name)
{
	struct Text text = {0};
	text_put(&text, message);
	text_put(&text, name);
	text_put(&text, L".\r\n");
	write_to(error_output, text.data, text.size);
	release(text.data);
}

/* ---- what the library reads and writes with ---- */

static void *DIAMONDAPI get_memory(ULONG size) { return allocate(size); }
static void DIAMONDAPI free_memory(void *memory) { release(memory); }

static INT_PTR DIAMONDAPI open_file(char *name, int flags, int mode)
{
	WCHAR wide[MAX_PATH * 2];
	MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, sizeof wide / sizeof wide[0]);
	return (INT_PTR)CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
}

static UINT DIAMONDAPI read_bytes(INT_PTR file, void *bytes, UINT size)
{
	DWORD got = 0;
	return ReadFile((HANDLE)file, bytes, size, &got, NULL) ? got : (UINT)-1;
}

static UINT DIAMONDAPI write_bytes(INT_PTR file, void *bytes, UINT size)
{
	DWORD put = 0;
	return WriteFile((HANDLE)file, bytes, size, &put, NULL) ? put : (UINT)-1;
}

static int DIAMONDAPI close_file(INT_PTR file) { return CloseHandle((HANDLE)file) ? 0 : -1; }
static LONG DIAMONDAPI seek_file(INT_PTR file, LONG by, int from) { return (LONG)SetFilePointer((HANDLE)file, by, NULL, (DWORD)from); }

/* Makes the folders a file is to stand in. */
static void make_folders(const WCHAR *path)
{
	for (DWORD index = 3; path[index]; ++index)
		if (path[index] == L'\\') {
			WCHAR *const part = duplicate(path, index);
			CreateDirectoryW(part, NULL);
			release(part);
		}
}

/* A name in a cabinet stays below the folder it goes to. */
static BOOL leads_out(const WCHAR *name)
{
	for (const WCHAR *at = name; *at; ++at)
		if (*at == L':' || ((at == name || at[-1] == L'\\' || at[-1] == L'/') && at[0] == L'.' && at[1] == L'.' && (!at[2] || at[2] == L'\\' || at[2] == L'/')))
			return TRUE;
	return FALSE;
}
