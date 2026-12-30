/* A film of one second, 64x48 at 10 pictures a second with mono sound, whose path is the last word of the command line, played by the
 * media engine: its pictures are taken into a bitmap, then shown in a window. The pictures are colour bars, light grey at the left and
 * blue at the right. The exit code is the line of the first check that failed. */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#undef WINVER
#define WINVER 0x0A00
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <dxgiformat.h>
#include <wincodec.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfmediaengine.h>
#undef GetCurrentTime

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { WAIT = 15000 };

static IMFMediaEngineClassFactory *makers;
static BSTR film;
static HANDLE changed;
static CRITICAL_SECTION guard;
/* The events up to 22 and those from 1000 on, each with its turn. */
static DWORD turns[64], turn;
static DWORD_PTR failure;

static DWORD *turn_of(DWORD event) { return turns + (event >= 1000 ? event - 1000 + 32 : event); }

static HRESULT WINAPI query(IMFMediaEngineNotify *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFMediaEngineNotify) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI reference(IMFMediaEngineNotify *self) { return 2; }
static ULONG WINAPI release(IMFMediaEngineNotify *self) { return 1; }

static HRESULT WINAPI told(IMFMediaEngineNotify *self, DWORD event, DWORD_PTR first, DWORD second)
{
	EnterCriticalSection(&guard);
	*turn_of(event) = ++turn;
	if (event == MF_MEDIA_ENGINE_EVENT_ERROR)
		failure = first;
	LeaveCriticalSection(&guard);
	if (event == MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE)
		SetEvent((HANDLE)first);
	SetEvent(changed);
	return S_OK;
}

static IMFMediaEngineNotifyVtbl table = {query, reference, release, told};
static IMFMediaEngineNotify callback = {&table};

static BOOL wait_for(DWORD event)
{
	const DWORD end = GetTickCount() + WAIT;
	BOOL seen = FALSE;
	while (!seen && (LONG)(end - GetTickCount()) > 0) {
		EnterCriticalSection(&guard);
		seen = *turn_of(event) != 0;
		LeaveCriticalSection(&guard);
		if (!seen)
			WaitForSingleObject(changed, 100);
	}
	return seen;
}

static void forget(void)
{
	EnterCriticalSection(&guard);
	for (int index = 0; index < 64; ++index)
		turns[index] = 0;
	turn = 0;
	LeaveCriticalSection(&guard);
}

static BOOL close_to(DWORD value, DWORD wanted) { return value <= wanted + 45 && wanted <= value + 45; }
static BOOL is_colour(DWORD pixel, DWORD red, DWORD green, DWORD blue)
{
	return close_to(pixel >> 16 & 0xff, red) && close_to(pixel >> 8 & 0xff, green) && close_to(pixel & 0xff, blue);
}
