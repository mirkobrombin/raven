/* A film of one second, 64x48 at 10 pictures a second with mono sound, whose path is the last word of the command line, played by the
 * player of mfplay.dll in a window: it tells of each step, is paused, moved and played to its end. The exit code is the line of the first
 * check that failed. */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#undef WINVER
#define WINVER 0x0A00
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfplay.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { TENTH = 1000000, WAIT = 15000 };

static IMFPMediaPlayer *player;
static IMFPMediaItem *made;
static DWORD thread, seen, elsewhere;
static HRESULT results[16];
static MFP_MEDIAPLAYER_STATE states[16];
static DWORD_PTR given;

static HRESULT WINAPI query(IMFPMediaPlayerCallback *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFPMediaPlayerCallback) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI reference(IMFPMediaPlayerCallback *self) { return 2; }
static ULONG WINAPI release(IMFPMediaPlayerCallback *self) { return 1; }

static void WINAPI told(IMFPMediaPlayerCallback *self, MFP_EVENT_HEADER *event)
{
	if (GetCurrentThreadId() != thread || (player && event->pMediaPlayer != player))
		++elsewhere;
	if ((unsigned)event->eEventType >= ARRAYSIZE(results))
		return;
	if (event->eEventType == MFP_EVENT_TYPE_MEDIAITEM_CREATED) {
		const MFP_MEDIAITEM_CREATED_EVENT *const created = (MFP_MEDIAITEM_CREATED_EVENT *)event;
		given = created->dwUserData;
		if ((made = created->pMediaItem))
			IMFPMediaItem_AddRef(made);
	}
	results[event->eEventType] = event->hrEvent;
	states[event->eEventType] = event->eState;
	seen |= 1u << event->eEventType;
}

static IMFPMediaPlayerCallbackVtbl table = {query, reference, release, told};
static IMFPMediaPlayerCallback callback = {&table};

/* Events come as messages of this thread. */
static BOOL wait_for(MFP_EVENT_TYPE type)
{
	const DWORD end = GetTickCount() + WAIT;
	MSG message;
	while (!(seen & 1u << type) && (LONG)(end - GetTickCount()) > 0) {
		MsgWaitForMultipleObjects(0, NULL, FALSE, 100, QS_ALLINPUT);
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
	}
	if (!(seen & 1u << type) || FAILED(results[type]))
		return FALSE;
	seen &= ~(1u << type);
	return TRUE;
}

static LONGLONG position(void)
{
	PROPVARIANT value;
	return IMFPMediaPlayer_GetPosition(player, &MFP_POSITIONTYPE_100NS, &value) == S_OK && value.vt == VT_UI8 ? value.hVal.QuadPart : -1;
}

static int check_item(const WCHAR *path)
{
	PROPVARIANT value;
	WINBOOL any = FALSE, chosen = FALSE;
	WCHAR *address = NULL;
	DWORD count = 0;
	IMFPMediaItem *other;
	MFP_MEDIAITEM_CHARACTERISTICS features = 0;
	CHECK(IMFPMediaPlayer_CreateMediaItemFromURL(player, path, FALSE, 1234, NULL) == S_OK && wait_for(MFP_EVENT_TYPE_MEDIAITEM_CREATED));
	CHECK(made && given == 1234);
	CHECK(IMFPMediaItem_GetURL(made, &address) == S_OK && !lstrcmpW(address, path));
	CoTaskMemFree(address);
	CHECK(IMFPMediaItem_GetNumberOfStreams(made, &count) == S_OK && count == 2);
	CHECK(IMFPMediaItem_HasVideo(made, &any, &chosen) == S_OK && any && chosen && IMFPMediaItem_HasAudio(made, &any, &chosen) == S_OK && any && chosen);
	CHECK(IMFPMediaItem_GetDuration(made, &MFP_POSITIONTYPE_100NS, &value) == S_OK && value.vt == VT_UI8);
	CHECK(value.uhVal.QuadPart >= 9 * TENTH && value.uhVal.QuadPart <= 12 * TENTH);
	CHECK(IMFPMediaItem_GetCharacteristics(made, &features) == S_OK && (features & MFP_MEDIAITEM_CAN_SEEK));
	CHECK(IMFPMediaPlayer_CreateMediaItemFromURL(player, L"C:\\missing\\film.mp4", TRUE, 0, &other) != S_OK && !other);
	return 0;
}

static int check_playing(HWND window)
{
	MFP_MEDIAPLAYER_STATE state;
	IMFPMediaItem *current;
	PROPVARIANT to;
	SIZE size = {0}, aspect;
	WINBOOL mute = TRUE;
	float number = 0;
	HWND shown = NULL;
	CHECK(IMFPMediaPlayer_Play(player) == MF_E_INVALIDREQUEST);
	CHECK(IMFPMediaPlayer_GetMediaItem(player, &current) == MF_E_NOT_FOUND);
	CHECK(IMFPMediaPlayer_SetVolume(player, 0.5f) == S_OK && IMFPMediaPlayer_GetVolume(player, &number) == S_OK && number == 0.5f);
	CHECK(IMFPMediaPlayer_SetVolume(player, 1.5f) == MF_E_OUT_OF_RANGE);
	CHECK(IMFPMediaPlayer_SetMediaItem(player, made) == S_OK && wait_for(MFP_EVENT_TYPE_MEDIAITEM_SET));
	CHECK(IMFPMediaPlayer_GetMediaItem(player, &current) == S_OK && current == made);
	IMFPMediaItem_Release(current);
	CHECK(IMFPMediaPlayer_GetState(player, &state) == S_OK && state == MFP_MEDIAPLAYER_STATE_STOPPED);
	CHECK(IMFPMediaPlayer_GetNativeVideoSize(player, &size, &aspect) == S_OK && size.cx == 64 && size.cy == 48);
	CHECK(IMFPMediaPlayer_GetVideoWindow(player, &shown) == S_OK && shown == window);
	CHECK(IMFPMediaPlayer_GetMute(player, &mute) == S_OK && !mute);
	CHECK(IMFPMediaPlayer_Play(player) == S_OK && wait_for(MFP_EVENT_TYPE_PLAY) && states[MFP_EVENT_TYPE_PLAY] == MFP_MEDIAPLAYER_STATE_PLAYING);
	CHECK(IMFPMediaPlayer_Pause(player) == S_OK && wait_for(MFP_EVENT_TYPE_PAUSE) && states[MFP_EVENT_TYPE_PAUSE] == MFP_MEDIAPLAYER_STATE_PAUSED);
	to.vt = VT_I8;
	to.hVal.QuadPart = 5 * TENTH;
	CHECK(IMFPMediaPlayer_SetPosition(player, &MFP_POSITIONTYPE_100NS, &to) == S_OK && wait_for(MFP_EVENT_TYPE_POSITION_SET));
	CHECK(IMFPMediaPlayer_GetState(player, &state) == S_OK && state == MFP_MEDIAPLAYER_STATE_PAUSED);
	CHECK(position() >= 5 * TENTH);
	to.hVal.QuadPart = 5000 * (LONGLONG)TENTH;
	CHECK(IMFPMediaPlayer_SetPosition(player, &MFP_POSITIONTYPE_100NS, &to) == MF_E_OUT_OF_RANGE);
	CHECK(IMFPMediaPlayer_Play(player) == S_OK && wait_for(MFP_EVENT_TYPE_PLAY) && wait_for(MFP_EVENT_TYPE_PLAYBACK_ENDED));
	CHECK(IMFPMediaPlayer_GetState(player, &state) == S_OK && state == MFP_MEDIAPLAYER_STATE_STOPPED);
	CHECK(IMFPMediaPlayer_Play(player) == S_OK && wait_for(MFP_EVENT_TYPE_PLAY));
	CHECK(IMFPMediaPlayer_Stop(player) == S_OK && wait_for(MFP_EVENT_TYPE_STOP) && !position());
	CHECK(IMFPMediaPlayer_ClearMediaItem(player) == S_OK && wait_for(MFP_EVENT_TYPE_MEDIAITEM_CLEARED));
	return 0;
}

/* A film taken away while it plays, whose source closes with the last reference to it, leaves no error to the film that follows. */
static int check_changes(const WCHAR *path)
{
	IMFPMediaItem *film;
	seen &= ~(1u << MFP_EVENT_TYPE_ERROR);
	for (int round = 0; round < 8; ++round) {
		CHECK(IMFPMediaPlayer_CreateMediaItemFromURL(player, path, TRUE, 0, &film) == S_OK && film);
		CHECK(IMFPMediaPlayer_SetMediaItem(player, film) == S_OK && wait_for(MFP_EVENT_TYPE_MEDIAITEM_SET));
		CHECK(IMFPMediaPlayer_Play(player) == S_OK && wait_for(MFP_EVENT_TYPE_PLAY));
		/* One film goes at a call of its own, the next as another takes its place. */
		CHECK(round % 2 || (IMFPMediaPlayer_ClearMediaItem(player) == S_OK && wait_for(MFP_EVENT_TYPE_MEDIAITEM_CLEARED)));
		IMFPMediaItem_Release(film);
	}
	CHECK(IMFPMediaPlayer_ClearMediaItem(player) == S_OK && wait_for(MFP_EVENT_TYPE_MEDIAITEM_CLEARED));
	CHECK(!(seen & 1u << MFP_EVENT_TYPE_ERROR));
	return 0;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW(), *path = line;
	HWND window;
	int failed;
	for (; *line; ++line)
		if (*line == L' ')
			path = line + 1;
	thread = GetCurrentThreadId();
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)));
	CHECK((window = CreateWindowExW(0, L"static", L"Film", WS_POPUP | WS_VISIBLE, 0, 0, 160, 120, NULL, NULL, NULL, NULL)));
	CHECK(MFPCreateMediaPlayer(NULL, FALSE, 0, &callback, window, &player) == S_OK && player);
	if ((failed = check_item(path)) || (failed = check_playing(window)) || (failed = check_changes(path)))
		return failed;
	IMFPMediaItem_Release(made);
	CHECK(IMFPMediaPlayer_Shutdown(player) == S_OK && IMFPMediaPlayer_Play(player) == MF_E_SHUTDOWN && !elsewhere);
	IMFPMediaPlayer_Release(player);
	DestroyWindow(window);
	CoUninitialize();
	return 0;
}
