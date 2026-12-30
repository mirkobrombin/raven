/* A film of one second, 64x48 at 10 pictures a second with mono sound, whose path is the last word of the command line, played by the
 * Windows Runtime's MediaPlayer out of an address and out of a stream, its pictures copied into a surface of Direct3D. They are colour
 * bars, light grey at the left and blue at the right. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#define CINTERFACE
#include <windows.h>
#include <winstring.h>
#include <roapi.h>
#include <objidl.h>
#include <d3d11.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { WAIT = 15000, PAUSED = 4 };

static const GUID uri_factory = {0x44a9796f, 0x723e, 0x4fdf, {0xa2, 0x18, 0x03, 0x3e, 0x75, 0xb0, 0xc0, 0x84}};
static const GUID source_statics = {0xf77d6fa4, 0x4652, 0x410e, {0xb1, 0xd8, 0xe9, 0xa5, 0xe2, 0x45, 0xa4, 0x5c}};
static const GUID item_factory = {0x7133fce1, 0x1769, 0x4ff9, {0xa7, 0xc1, 0x38, 0xd2, 0xc4, 0xd4, 0x23, 0x60}};
static const GUID item_statics = {0x4b1be7f4, 0x4345, 0x403c, {0x8a, 0x67, 0xf5, 0xde, 0x91, 0xdf, 0x4c, 0x86}};
static const GUID player_iid = {0x381a83cb, 0x6fff, 0x499b, {0x8d, 0x64, 0x28, 0x85, 0xdf, 0xc1, 0x24, 0x9e}};
static const GUID player3_iid = {0xee0660da, 0x031b, 0x4feb, {0xbd, 0x9b, 0x92, 0xe0, 0xa0, 0xa8, 0xd2, 0x99}};
static const GUID player5_iid = {0xcfe537fd, 0xf86a, 0x4446, {0xbf, 0x4d, 0xc8, 0xe7, 0x92, 0xb7, 0xb4, 0xb3}};
static const GUID player_source2 = {0x82449b9f, 0x7322, 0x4c0b, {0xb0, 0x3b, 0x3e, 0x69, 0xa4, 0x82, 0x60, 0xc5}};
static const GUID closable = {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};
static const GUID random_stream = {0x905a0fe1, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};

/* An interface pointer seen as its table of methods; the first six are IInspectable's. */
typedef struct {
	void **table;
} object;
#define METHOD(self, index, type) ((type)(self)->table[index])
typedef HRESULT (WINAPI *plain_method)(object *);
typedef HRESULT (WINAPI *object_method)(object *, object **);
typedef HRESULT (WINAPI *give_method)(object *, object *);
typedef HRESULT (WINAPI *make_method)(object *, object *, object **);
typedef HRESULT (WINAPI *text_method)(object *, HSTRING, object **);
typedef HRESULT (WINAPI *stream_method)(object *, object *, HSTRING, object **);
typedef HRESULT (WINAPI *event_method)(object *, void *, INT64 *);
typedef HRESULT (WINAPI *flag_method)(object *, BYTE *);
typedef HRESULT (WINAPI *set_flag_method)(object *, BYTE);
typedef HRESULT (WINAPI *number_method)(object *, INT32 *);
typedef HRESULT (WINAPI *time_method)(object *, INT64 *);
typedef HRESULT (WINAPI *real_method)(object *, double *);

static HRESULT query(void *self, const GUID *iid, void *out) { return ((IUnknown *)self)->lpVtbl->QueryInterface((IUnknown *)self, iid, (void **)out); }
static void drop(void *self) { ((IUnknown *)self)->lpVtbl->Release((IUnknown *)self); }

/* ---- Handlers of events, which only count ---- */

struct handler {
	const void *const *table;
	HANDLE heard;
	volatile LONG count;
	void *sender;
};

static HRESULT WINAPI handler_query(void *self, const GUID *iid, void **out) { return *out = self, S_OK; }
static ULONG WINAPI handler_references(void *self) { return 2; }
static HRESULT WINAPI handler_invoke(struct handler *self, void *sender, void *arguments)
{
	self->sender = sender;
	InterlockedIncrement(&self->count);
	SetEvent(self->heard);
	return S_OK;
}
static const void *const handler_table[] = {handler_query, handler_references, handler_references, handler_invoke};
static struct handler opened, ended, failed, frame, changed;

static BOOL wait_for(struct handler *event)
{
	return WaitForSingleObject(event->heard, WAIT) == WAIT_OBJECT_0;
}

static HRESULT listen(object *self, unsigned slot, struct handler *event)
{
	INT64 token = 0;
	event->table = handler_table;
	event->heard = CreateEventW(NULL, FALSE, FALSE, NULL);
	return METHOD(self, slot, event_method)(self, event, &token);
}

/* ---- What is played ---- */

static HSTRING text_of(const WCHAR *text)
{
	HSTRING out = NULL;
	WindowsCreateString(text, lstrlenW(text), &out);
	return out;
}
