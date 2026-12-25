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
