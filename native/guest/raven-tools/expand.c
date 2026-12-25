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

static INT_PTR DIAMONDAPI told(FDINOTIFICATIONTYPE kind, PFDINOTIFICATION about)
{
	if (kind == fdintCOPY_FILE) {
		WCHAR name[MAX_PATH * 2];
		struct Text text = {0};
		HANDLE file;
		MultiByteToWideChar(about->attribs & _A_NAME_IS_UTF ? CP_UTF8 : CP_ACP, 0, about->psz1, -1, name, sizeof name / sizeof name[0]);
		const WCHAR *plain = name;
		while (*plain == L'\\' || *plain == L'/')
			++plain;
		const WCHAR *last = plain;
		for (const WCHAR *at = plain; *at; ++at)
			if (*at == L'\\' || *at == L'/')
				last = at + 1;
		if (wanted.pattern && !matches(wanted.pattern, last))
			return 0;
		++wanted.count;
		text_put(&text, wanted.listing ? L"" : L"Adding ");
		if (wanted.listing) {
			text_put(&text, plain);
			text_put(&text, L"\r\n");
			say_text(&text);
			return 0;
		}
		if (leads_out(plain))
			return -1;
		WCHAR *const target = is_folder(wanted.target) ? joined(wanted.target, plain) : copy_of(wanted.target);
		text_put(&text, target);
		text_put(&text, L" to Extraction Queue\r\n");
		say_text(&text);
		make_folders(target);
		file = CreateFileW(target, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (file == INVALID_HANDLE_VALUE)
			put_error(L"Can't open output file: ", target);
		release(target);
		return file == INVALID_HANDLE_VALUE ? -1 : (INT_PTR)file;
	}
	if (kind == fdintCLOSE_FILE_INFO) {
		FILETIME local, time;
		if (DosDateTimeToFileTime(about->date, about->time, &local) && LocalFileTimeToFileTime(&local, &time))
			SetFileTime((HANDLE)about->hf, &time, NULL, &time);
		CloseHandle((HANDLE)about->hf);
		return TRUE;
	}
	return 0;
}

/* Whether the file is a cabinet, which is then listed or taken out. */
static BOOL open_cabinet(const WCHAR *path)
{
	ERF error = {0};
	FDICABINETINFO about;
	char folder[MAX_PATH * 3], name[MAX_PATH * 3];
	WCHAR *wide_folder, *wide_name;
	const HFDI reader = FDICreate(get_memory, free_memory, open_file, read_bytes, write_bytes, close_file, seek_file, cpuUNKNOWN, &error);
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	const BOOL cabinet = reader && file != INVALID_HANDLE_VALUE && FDIIsCabinet(reader, (INT_PTR)file, &about);
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	if (!cabinet)
		return FALSE;
	split_path(path, &wide_folder, &wide_name);
	struct Text whole = {0};
	text_put(&whole, wide_folder);
	if (whole.size && whole.data[whole.size - 1] != L'\\')
		text_char(&whole, L'\\');
	WideCharToMultiByte(CP_UTF8, 0, whole.data, -1, folder, sizeof folder, NULL, NULL);
	WideCharToMultiByte(CP_UTF8, 0, wide_name, -1, name, sizeof name, NULL, NULL);
	if (!FDICopy(reader, name, folder, 0, told, NULL, NULL)) {
		put_error(L"Can't expand cabinet file ", path);
		ExitProcess(1);
	}
	FDIDestroy(reader);
	if (!wanted.count) {
		put_error(L"No files in the cabinet match ", wanted.pattern ? wanted.pattern : L"*");
		ExitProcess(1);
	}
	if (!wanted.listing) {
		struct Text text = {0};
		text_put(&text, L"\r\nExpanding Files ....\r\nExpanding Files Complete ...\r\n");
		put_number(&text, wanted.count, FALSE);
		text_put(&text, L" files total.\r\n");
		say_text(&text);
	}
	return TRUE;
}
