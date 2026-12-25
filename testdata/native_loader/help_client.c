/* A compiled help file, book.chm beside the program, as a storage and as the pages behind its addresses. The line of the first check that failed is
 * said. */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <ole2.h>
#include <urlmon.h>
#include <shlwapi.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

DEFINE_GUID(CLSID_library, 0x5d02926a, 0x212e, 0x11d0, 0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec);
DEFINE_GUID(IID_library, 0x88cc31de, 0x27ab, 0x11d0, 0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec);

typedef struct library library;
struct library {
	const struct {
		HRESULT (WINAPI *QueryInterface)(library *self, REFIID riid, void **out);
		ULONG (WINAPI *AddRef)(library *self);
		ULONG (WINAPI *Release)(library *self);
		HRESULT (WINAPI *StgCreateDocfile)(library *self, const WCHAR *name, DWORD mode, DWORD reserved, IStorage **out);
		HRESULT (WINAPI *StgCreateDocfileOnILockBytes)(library *self, ILockBytes *bytes, DWORD mode, DWORD reserved, IStorage **out);
		HRESULT (WINAPI *StgIsStorageFile)(library *self, const WCHAR *name);
		HRESULT (WINAPI *StgIsStorageILockBytes)(library *self, ILockBytes *bytes);
		HRESULT (WINAPI *StgOpenStorage)(library *self, const WCHAR *name, IStorage *first, DWORD mode, SNB exclude, DWORD reserved, IStorage **out);
	} *methods;
};

static int checks;
static WCHAR book[MAX_PATH], self_path[MAX_PATH];

static BOOL begins(IStream *stream, const char *text)
{
	char piece[64] = "";
	ULONG got = 0;
	return SUCCEEDED(IStream_Read(stream, piece, lstrlenA(text), &got)) && got == (ULONG)lstrlenA(text) && !StrCmpNA(piece, text, lstrlenA(text));
}

static int check_numbers(IStream *stream)
{
	static const LARGE_INTEGER none;
	char *text;
	char line[64];
	STATSTG about;
	ULARGE_INTEGER at;
	LARGE_INTEGER by;
	ULONG got = 0, place = 0, index;
	CHECK(IStream_Stat(stream, &about, STATFLAG_DEFAULT) == S_OK && about.type == STGTY_STREAM && !lstrcmpW(about.pwcsName, L"numbers.txt"));
	CoTaskMemFree(about.pwcsName);
	CHECK(about.cbSize.QuadPart > 0x2e000 && (text = HeapAlloc(GetProcessHeap(), 0, about.cbSize.LowPart + 1)));
	CHECK(IStream_Read(stream, text, about.cbSize.LowPart, &got) == S_OK && got == about.cbSize.LowPart);
	for (index = 0; index < 6000; ++index) {
		const int length = wsprintfA(line, "line %u of the numbers, %u\r\n", index, index * index % 9973);
		if (place + length > got || StrCmpNA(text + place, line, length))
			break;
		place += length;
	}
	CHECK(index == 6000 && place == got);
	CHECK(IStream_Read(stream, line, 4, &got) == S_FALSE && !got);
	/* Back into the middle, where another frame has to be made again. */
	by.QuadPart = 0x12345;
	CHECK(IStream_Seek(stream, by, STREAM_SEEK_SET, &at) == S_OK && at.QuadPart == 0x12345);
	CHECK(IStream_Read(stream, line, 40, &got) == S_OK && got == 40 && !StrCmpNA(line, text + 0x12345, 40));
	CHECK(IStream_Seek(stream, none, STREAM_SEEK_END, &at) == S_OK && at.QuadPart == about.cbSize.QuadPart);
	CHECK(IStream_Write(stream, line, 1, &got) == STG_E_ACCESSDENIED);
	HeapFree(GetProcessHeap(), 0, text);
	return 0;
}

static int check_storage(void)
{
	library *made;
	IStorage *root, *pages;
	IStream *stream;
	IEnumSTATSTG *all;
	STATSTG one;
	int files = 0, folders = 0, line;
	CHECK(CoCreateInstance(&CLSID_library, NULL, CLSCTX_INPROC_SERVER, &IID_library, (void **)&made) == S_OK);
	CHECK(made->methods->StgIsStorageFile(made, book) == S_OK && made->methods->StgIsStorageFile(made, self_path) == S_FALSE);
	CHECK(made->methods->StgOpenStorage(made, L"none.chm", NULL, STGM_READ, NULL, 0, &root) == STG_E_FILENOTFOUND && !root);
	CHECK(made->methods->StgOpenStorage(made, book, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &root) == S_OK);
	made->methods->Release(made);
	CHECK(IStorage_OpenStream(root, L"Start.HTM", NULL, STGM_READ, 0, &stream) == S_OK && begins(stream, "<html><head><title>Start"));
	IStream_Release(stream);
	CHECK(IStorage_OpenStream(root, L"missing.htm", NULL, STGM_READ, 0, &stream) == STG_E_FILENOTFOUND);
	CHECK(IStorage_OpenStorage(root, L"pages", NULL, STGM_READ, NULL, 0, &pages) == S_OK);
	CHECK(IStorage_OpenStream(pages, L"second.htm", NULL, STGM_READ, 0, &stream) == S_OK && begins(stream, "<html><head><title>Second"));
	IStream_Release(stream);
	CHECK(IStorage_EnumElements(pages, 0, NULL, 0, &all) == S_OK);
	while (IEnumSTATSTG_Next(all, 1, &one, NULL) == S_OK) {
		files += one.type == STGTY_STREAM;
		folders += one.type == STGTY_STORAGE;
		CoTaskMemFree(one.pwcsName);
	}
	CHECK(files == 2 && !folders);
	IEnumSTATSTG_Release(all);
	IStorage_Release(pages);
	CHECK(IStorage_EnumElements(root, 0, NULL, 0, &all) == S_OK);
	for (files = 0; IEnumSTATSTG_Next(all, 1, &one, NULL) == S_OK; CoTaskMemFree(one.pwcsName)) {
		files += one.type == STGTY_STREAM;
		folders += one.type == STGTY_STORAGE && (!lstrcmpW(one.pwcsName, L"pages") || !lstrcmpW(one.pwcsName, L"data"));
	}
	CHECK(files == 9 && folders == 2);
	IEnumSTATSTG_Release(all);
	CHECK(IStorage_OpenStream(root, L"data/numbers.txt", NULL, STGM_READ, 0, &stream) == S_OK);
	if ((line = check_numbers(stream)))
		return line;
	IStream_Release(stream);
	IStorage_Release(root);
	return 0;
}

static BOOL page_begins(const WCHAR *scheme, const WCHAR *page, const char *text)
{
	WCHAR address[MAX_PATH + 128];
	IStream *stream = NULL;
	BOOL same;
	lstrcpyW(address, scheme);
	lstrcatW(address, book);
	lstrcatW(address, page);
	if (URLOpenBlockingStreamW(NULL, address, &stream, 0, NULL) != S_OK || !stream)
		return FALSE;
	same = begins(stream, text);
	IStream_Release(stream);
	return same;
}

static BOOL joined(const WCHAR *base, const WCHAR *relative, const WCHAR *wanted)
{
	WCHAR made[256];
	DWORD length = 0;
	return CoInternetCombineUrl(base, relative, 0, made, ARRAYSIZE(made), &length, 0) == S_OK && !lstrcmpW(made, wanted);
}

static int check_addresses(void)
{
	static const WCHAR base[] = L"ms-its:C:\\help\\book.chm::/pages/second.htm#end", store[] = L"mk:@MSITStore:C:\\help\\book.chm::/pages/second.htm";
	IStream *stream = NULL;
	CHECK(page_begins(L"ms-its:", L"::/start.htm", "<html><head><title>Start"));
	CHECK(page_begins(L"its:", L"::/pages/../pages/second.htm#end", "<html><head><title>Second"));
	CHECK(page_begins(L"ms-its:", L"::/pages/with%20space.htm", "<html><head><title>Space"));
	CHECK(page_begins(L"mk:@MSITStore:", L"::/pages/second.htm", "<html><head><title>Second"));
	CHECK(!page_begins(L"ms-its:", L"::/missing.htm", ""));
	CHECK(FAILED(URLOpenBlockingStreamW(NULL, L"ms-its:C:\\none.chm::/start.htm", &stream, 0, NULL)));
	CHECK(joined(base, L"third.htm", L"ms-its:C:\\help\\book.chm::/pages/third.htm"));
	CHECK(joined(base, L"../start.htm?a=../b", L"ms-its:C:\\help\\book.chm::/start.htm?a=../b"));
	CHECK(joined(base, L"/start.htm", L"ms-its:C:\\help\\book.chm::/start.htm"));
	CHECK(joined(base, L"#top", L"ms-its:C:\\help\\book.chm::/pages/second.htm#top"));
	CHECK(joined(base, L"ms-its:other.chm::/a.htm", L"ms-its:C:\\help\\other.chm::/a.htm"));
	CHECK(joined(base, L"https://example.org/", L"https://example.org/"));
	CHECK(joined(store, L"third.htm", L"mk:@MSITStore:C:\\help\\book.chm::/pages/third.htm"));
	CHECK(joined(store, L"/start.htm", L"mk:@MSITStore:C:\\help\\book.chm::/start.htm"));
	return 0;
}

int raven_entry(void)
{
	char text[64];
	DWORD done;
	int line;
	GetModuleFileNameW(NULL, self_path, MAX_PATH);
	lstrcpyW(book, self_path);
	PathRemoveFileSpecW(book);
	PathAppendW(book, L"book.chm");
	line = CoInitialize(NULL) != S_OK ? __LINE__ : 0;
	if (!line && !(line = check_storage()))
		line = check_addresses();
	if (line)
		wsprintfA(text, "FAIL at line %d\r\n", line);
	else
		wsprintfA(text, "%d checks passed\r\n", checks);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &done, NULL);
	ExitProcess(line != 0);
}
