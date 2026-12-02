// A window program that imports only the Windows Runtime and user32, and loads ole32 later as the Windows App SDK's XAML does, still
// gets COM's memory streams: CreateStreamOnHGlobal writes into its global memory and GetHGlobalFromStream hands that memory back. The
// exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objidl.h>
#include <roapi.h>

typedef HRESULT (WINAPI *create_stream)(HGLOBAL, BOOL, IStream **);
typedef HRESULT (WINAPI *stream_memory)(IStream *, HGLOBAL *);

int raven_entry(void)
{
	if (FAILED(RoInitialize(RO_INIT_MULTITHREADED)) || IsWindow(NULL))
		return 1;
	HMODULE ole32 = LoadLibraryW(L"ole32.dll");
	create_stream create = ole32 ? (create_stream)GetProcAddress(ole32, "CreateStreamOnHGlobal") : NULL;
	stream_memory memory_of = ole32 ? (stream_memory)GetProcAddress(ole32, "GetHGlobalFromStream") : NULL;
	if (!create || !memory_of)
		return 2;
	IStream *stream = NULL;
	if (create(NULL, TRUE, &stream) != S_OK || !stream)
		return 3;
	ULONG written = 0;
	if (stream->lpVtbl->Write(stream, "Raven", 5, &written) != S_OK || written != 5)
		return 4;
	HGLOBAL memory = NULL;
	if (memory_of(stream, &memory) != S_OK || !memory || GlobalSize(memory) < 5)
		return 5;
	const char *bytes = GlobalLock(memory);
	const BOOL same = bytes && bytes[0] == 'R' && bytes[4] == 'n';
	GlobalUnlock(memory);
	if (!same)
		return 6;
	stream->lpVtbl->Release(stream);
	RoUninitialize();
	return 0;
}
