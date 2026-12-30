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

static int check_ranges(void)
{
	IMFMediaTimeRange *range;
	double at = 0;
	CHECK(IMFMediaEngineClassFactory_CreateTimeRange(makers, &range) == S_OK && !IMFMediaTimeRange_GetLength(range));
	CHECK(IMFMediaTimeRange_AddRange(range, 4, 5) == S_OK && IMFMediaTimeRange_AddRange(range, 1, 2) == S_OK && IMFMediaTimeRange_GetLength(range) == 2);
	CHECK(IMFMediaTimeRange_GetStart(range, 0, &at) == S_OK && at == 1 && IMFMediaTimeRange_GetEnd(range, 1, &at) == S_OK && at == 5);
	CHECK(IMFMediaTimeRange_ContainsTime(range, 1.5) && !IMFMediaTimeRange_ContainsTime(range, 3));
	CHECK(IMFMediaTimeRange_AddRange(range, 2, 4.5) == S_OK && IMFMediaTimeRange_GetLength(range) == 1);
	CHECK(IMFMediaTimeRange_GetEnd(range, 0, &at) == S_OK && at == 5 && IMFMediaTimeRange_GetEnd(range, 1, &at) == E_INVALIDARG);
	IMFMediaTimeRange_Release(range);
	return 0;
}

static HRESULT make_engine(DWORD flags, HWND window, IMFMediaEngine **out)
{
	IMFAttributes *attributes;
	HRESULT status = MFCreateAttributes(&attributes, 2);
	if (FAILED(status))
		return status;
	if (window)
		IMFAttributes_SetUINT64(attributes, &MF_MEDIA_ENGINE_PLAYBACK_HWND, (UINT64)(ULONG_PTR)window);
	else
		IMFAttributes_SetUINT32(attributes, &MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);
	if (IMFMediaEngineClassFactory_CreateInstance(makers, flags, attributes, out) != MF_E_ATTRIBUTENOTFOUND)
		status = E_FAIL;
	IMFAttributes_SetUnknown(attributes, &MF_MEDIA_ENGINE_CALLBACK, (IUnknown *)&callback);
	if (SUCCEEDED(status))
		status = IMFMediaEngineClassFactory_CreateInstance(makers, flags, attributes, out);
	IMFAttributes_Release(attributes);
	return status;
}

/* The film twice as wide as the bitmap needs it, so a border stands at its left and right. */
static int check_picture(IMFMediaEngine *engine)
{
	static const MFARGB green = {0, 255, 0, 255};
	IWICImagingFactory *imaging;
	IWICBitmap *bitmap;
	DWORD pixels[128 * 48];
	CHECK(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&imaging) == S_OK);
	CHECK(IWICImagingFactory_CreateBitmap(imaging, 128, 48, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap) == S_OK);
	CHECK(IMFMediaEngine_TransferVideoFrame(engine, (IUnknown *)bitmap, NULL, NULL, &green) == S_OK);
	CHECK(IWICBitmap_CopyPixels(bitmap, NULL, 512, sizeof pixels, (BYTE *)pixels) == S_OK);
	CHECK(pixels[10 * 128 + 31] == 0xff00ff00u && pixels[10 * 128 + 96] == 0xff00ff00u);
	CHECK(is_colour(pixels[10 * 128 + 36], 191, 191, 191) && is_colour(pixels[10 * 128 + 92], 0, 0, 191) && pixels[10 * 128 + 36] >> 24 == 255);
	IWICBitmap_Release(bitmap);
	IWICImagingFactory_Release(imaging);
	return 0;
}

static int check_surfaces(void)
{
	IMFMediaEngine *engine;
	IMFMediaTimeRange *range;
	MF_MEDIA_ENGINE_CANPLAY answer;
	DWORD width = 0, height = 0;
	LONGLONG time = -1;
	double at = 0;
	int failed;
	CHECK(make_engine(MF_MEDIA_ENGINE_WAITFORSTABLE_STATE, NULL, &engine) == S_OK && engine);
	CHECK(IMFMediaEngine_IsPaused(engine) && IMFMediaEngine_GetReadyState(engine) == MF_MEDIA_ENGINE_READY_HAVE_NOTHING);
	CHECK(IMFMediaEngine_SetSource(engine, film) == S_OK && wait_for(MF_MEDIA_ENGINE_EVENT_CANPLAYTHROUGH));
	CHECK(*turn_of(MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE) == 1 && *turn_of(MF_MEDIA_ENGINE_EVENT_LOADSTART) == 2);
	CHECK(*turn_of(MF_MEDIA_ENGINE_EVENT_DURATIONCHANGE) < *turn_of(MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA));
	CHECK(*turn_of(MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA) < *turn_of(MF_MEDIA_ENGINE_EVENT_LOADEDDATA));
	CHECK(*turn_of(MF_MEDIA_ENGINE_EVENT_LOADEDDATA) < *turn_of(MF_MEDIA_ENGINE_EVENT_CANPLAY) && !*turn_of(MF_MEDIA_ENGINE_EVENT_PLAY));
	CHECK(IMFMediaEngine_HasVideo(engine) && IMFMediaEngine_HasAudio(engine) && IMFMediaEngine_IsPaused(engine));
	CHECK(IMFMediaEngine_GetNativeVideoSize(engine, &width, &height) == S_OK && width == 64 && height == 48);
	CHECK(IMFMediaEngine_GetVideoAspectRatio(engine, &width, &height) == S_OK && width == 4 && height == 3);
	CHECK(IMFMediaEngine_GetDuration(engine) > 0.8 && IMFMediaEngine_GetDuration(engine) < 1.3 && IMFMediaEngine_GetCurrentTime(engine) == 0);
	CHECK(IMFMediaEngine_OnVideoStreamTick(engine, &time) == S_OK && time >= 0 && time <= 1000000 && IMFMediaEngine_OnVideoStreamTick(engine, &time) == S_FALSE);
	if ((failed = check_picture(engine)))
		return failed;
	/* A film that stands shows the picture of the place it is moved to. */
	forget();
	CHECK(IMFMediaEngine_SetCurrentTime(engine, 0.5) == S_OK && wait_for(MF_MEDIA_ENGINE_EVENT_SEEKED) && IMFMediaEngine_GetCurrentTime(engine) == 0.5);
	CHECK(IMFMediaEngine_OnVideoStreamTick(engine, &time) == S_OK && time >= 3900000 && time <= 7100000);
	forget();
	CHECK(IMFMediaEngine_Play(engine) == S_OK && wait_for(MF_MEDIA_ENGINE_EVENT_PLAYING) && wait_for(MF_MEDIA_ENGINE_EVENT_ENDED));
	CHECK(IMFMediaEngine_IsEnded(engine) && IMFMediaEngine_GetCurrentTime(engine) == IMFMediaEngine_GetDuration(engine));
	CHECK(IMFMediaEngine_GetSeekable(engine, &range) == S_OK && IMFMediaTimeRange_GetEnd(range, 0, &at) == S_OK && at == IMFMediaEngine_GetDuration(engine));
	IMFMediaTimeRange_Release(range);
	forget();
	CHECK(IMFMediaEngine_SetVolume(engine, 0.5) == S_OK && wait_for(MF_MEDIA_ENGINE_EVENT_VOLUMECHANGE) && IMFMediaEngine_SetVolume(engine, 2) == E_INVALIDARG);
	CHECK(IMFMediaEngine_Play(engine) == S_OK && wait_for(MF_MEDIA_ENGINE_EVENT_PLAYING) && !IMFMediaEngine_IsEnded(engine));
	CHECK(IMFMediaEngine_Pause(engine) == S_OK && wait_for(MF_MEDIA_ENGINE_EVENT_PAUSE) && IMFMediaEngine_GetCurrentTime(engine) < 0.9);
	CHECK(IMFMediaEngine_CanPlayType(engine, film, &answer) == S_OK && answer == MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED);
	CHECK(IMFMediaEngine_Shutdown(engine) == S_OK && IMFMediaEngine_Play(engine) == MF_E_SHUTDOWN);
	IMFMediaEngine_Release(engine);
	return 0;
}

static int check_window(void)
{
	static const RECT place = {0, 0, 128, 96};
	const HWND window = CreateWindowExW(0, L"static", L"Film", WS_POPUP | WS_VISIBLE, 0, 0, 160, 96, NULL, NULL, NULL, NULL);
	IMFMediaEngine *engine;
	IMFMediaEngineEx *more;
	IMFMediaError *error;
	COLORREF left, right;
	HDC shown;
	CHECK(window && make_engine(0, window, &engine) == S_OK);
	forget();
	CHECK(IMFMediaEngine_SetSource(engine, film) == S_OK && wait_for(MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY));
	CHECK(IMFMediaEngine_QueryInterface(engine, &IID_IMFMediaEngineEx, (void **)&more) == S_OK);
	CHECK(IMFMediaEngineEx_UpdateVideoStream(more, NULL, &place, NULL) == S_OK && (shown = GetDC(window)));
	left = GetPixel(shown, 8, 20);
	right = GetPixel(shown, 120, 20);
	ReleaseDC(window, shown);
	CHECK(close_to(GetRValue(left), 191) && close_to(GetBValue(left), 191) && close_to(GetRValue(right), 0) && close_to(GetBValue(right), 191));
	IMFMediaEngineEx_Release(more);
	/* What cannot be opened says so with an error, and the engine can still be used. */
	forget();
	BSTR missing = SysAllocString(L"C:\\missing\\film.mp4");
	CHECK(IMFMediaEngine_SetSource(engine, missing) == S_OK && wait_for(MF_MEDIA_ENGINE_EVENT_ERROR) && failure == MF_MEDIA_ENGINE_ERR_SRC_NOT_SUPPORTED);
	SysFreeString(missing);
	CHECK(IMFMediaEngine_GetError(engine, &error) == S_OK && error && IMFMediaError_GetErrorCode(error) == MF_MEDIA_ENGINE_ERR_SRC_NOT_SUPPORTED);
	IMFMediaError_Release(error);
	forget();
	CHECK(IMFMediaEngine_SetSource(engine, film) == S_OK && wait_for(MF_MEDIA_ENGINE_EVENT_CANPLAY) && IMFMediaEngine_GetError(engine, &error) == S_OK && !error);
	CHECK(IMFMediaEngine_Shutdown(engine) == S_OK);
	IMFMediaEngine_Release(engine);
	DestroyWindow(window);
	return 0;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW(), *path = line;
	int failed;
	for (; *line; ++line)
		if (*line == L' ')
			path = line + 1;
	InitializeCriticalSection(&guard);
	CHECK((film = SysAllocString(path)) && (changed = CreateEventW(NULL, FALSE, FALSE, NULL)));
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	CHECK(CoCreateInstance(&CLSID_MFMediaEngineClassFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IMFMediaEngineClassFactory, (void **)&makers) == S_OK);
	if ((failed = check_ranges()) || (failed = check_surfaces()) || (failed = check_window()))
		return failed;
	return 0;
}
