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

static HRESULT hear_event(object *self, unsigned slot, struct handler *event)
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

static object *class_of(const WCHAR *name, const GUID *iid)
{
	object *out = NULL;
	RoGetActivationFactory(text_of(name), iid, (void **)&out);
	return out;
}

/* The path with its slashes the other way, behind file:. */
static object *address_of(const WCHAR *path)
{
	WCHAR text[MAX_PATH + 8] = L"file:///";
	object *factory = class_of(L"Windows.Foundation.Uri", &uri_factory), *out = NULL;
	int length = 8;
	for (; *path && length < MAX_PATH; ++path)
		text[length++] = *path == L'\\' ? L'/' : *path;
	text[length] = 0;
	if (factory)
		METHOD(factory, 6, text_method)(factory, text_of(text), &out);
	return out;
}

static object *player, *source2, *session, *sources;

static int check_item(const WCHAR *path, object **out)
{
	object *factory = class_of(L"Windows.Media.Playback.MediaPlaybackItem", &item_factory);
	object *statics = class_of(L"Windows.Media.Playback.MediaPlaybackItem", &item_statics);
	object *source = NULL, *item = NULL, *other = NULL, *tracks = NULL;
	UINT32 count = 9;
	BYTE open = 9;
	CHECK(factory && statics && METHOD(sources, 13, make_method)(sources, address_of(path), &source) == S_OK);
	CHECK(METHOD(statics, 6, make_method)(statics, source, &item) == S_OK && !item);
	CHECK(METHOD(factory, 6, make_method)(factory, source, &item) == S_OK && item);
	/* A source is in one item at most. */
	CHECK(METHOD(factory, 6, make_method)(factory, source, &other) == E_INVALIDARG && !other);
	CHECK(METHOD(statics, 6, make_method)(statics, source, &other) == S_OK && other == item);
	drop(other);
	CHECK(METHOD(source, 10, flag_method)(source, &open) == S_OK && !open);
	CHECK(METHOD(item, 14, object_method)(item, &tracks) == S_OK && METHOD(tracks, 7, number_method)(tracks, (INT32 *)&count) == S_OK && !count);
	drop(tracks);
	drop(source);
	*out = item;
	return 0;
}

static int check_opened(object *item)
{
	object *tracks, *source;
	INT32 state = 0, count = 0, width = 0, height = 0;
	INT64 length = 0;
	BYTE open = 0;
	CHECK(METHOD(source2, 7, give_method)(source2, item) == S_OK);
	CHECK(wait_for(&changed) && wait_for(&opened) && changed.sender == player && opened.sender == player);
	CHECK(METHOD(session, 27, time_method)(session, &length) == S_OK && length > 9000000 && length < 12000000);
	CHECK(METHOD(session, 39, number_method)(session, &width) == S_OK && METHOD(session, 38, number_method)(session, &height) == S_OK);
	CHECK(width == 64 && height == 48);
	CHECK(METHOD(session, 30, number_method)(session, &state) == S_OK && state == PAUSED);
	CHECK(METHOD(item, 14, object_method)(item, &tracks) == S_OK && METHOD(tracks, 7, number_method)(tracks, &count) == S_OK && count == 1);
	drop(tracks);
	CHECK(METHOD(item, 13, object_method)(item, &tracks) == S_OK && METHOD(tracks, 7, number_method)(tracks, &count) == S_OK && count == 1);
	drop(tracks);
	CHECK(METHOD(item, 12, object_method)(item, &source) == S_OK && METHOD(source, 10, flag_method)(source, &open) == S_OK && open);
	drop(source);
	return 0;
}

/* ---- The pictures ---- */

static BOOL close_to(DWORD value, DWORD wanted) { return value <= wanted + 45 && wanted <= value + 45; }
static BOOL is_colour(DWORD pixel, DWORD red, DWORD green, DWORD blue)
{
	return close_to(pixel >> 16 & 0xff, red) && close_to(pixel >> 8 & 0xff, green) && close_to(pixel & 0xff, blue);
}

static int check_picture(object *player5)
{
	const HMODULE direct = LoadLibraryW(L"d3d11.dll");
	PFN_D3D11_CREATE_DEVICE create = (PFN_D3D11_CREATE_DEVICE)GetProcAddress(direct, "D3D11CreateDevice");
	HRESULT (WINAPI *surface_of)(IDXGISurface *, object **) = (void *)GetProcAddress(direct, "CreateDirect3D11SurfaceFromDXGISurface");
	D3D11_TEXTURE2D_DESC about = {64, 48, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
		D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
	D3D11_MAPPED_SUBRESOURCE bits;
	ID3D11Device *device;
	ID3D11DeviceContext *context;
	ID3D11Texture2D *picture, *copy;
	IDXGISurface *shown;
	object *surface;
	CHECK(create && surface_of);
	CHECK(create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context) == S_OK);
	CHECK(ID3D11Device_CreateTexture2D(device, &about, NULL, &picture) == S_OK && query(picture, &IID_IDXGISurface, &shown) == S_OK);
	CHECK(surface_of(shown, &surface) == S_OK && METHOD(player5, 10, give_method)(player5, surface) == S_OK);
	about.Usage = D3D11_USAGE_STAGING;
	about.BindFlags = 0;
	about.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	CHECK(ID3D11Device_CreateTexture2D(device, &about, NULL, &copy) == S_OK);
	ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)copy, (ID3D11Resource *)picture);
	CHECK(ID3D11DeviceContext_Map(context, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &bits) == S_OK);
	const DWORD *row = (const DWORD *)((const BYTE *)bits.pData + 10 * bits.RowPitch);
	CHECK(is_colour(row[4], 191, 191, 191) && is_colour(row[60], 0, 0, 191));
	ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)copy, 0);
	drop(surface);
	drop(shown);
	drop(copy);
	drop(picture);
	drop(context);
	drop(device);
	return 0;
}

static int check_playing(void)
{
	object *player5;
	INT32 state = 0;
	int line;
	CHECK(query(player, &player5_iid, &player5) == S_OK && hear_event(player5, 6, &frame) == S_OK);
	CHECK(METHOD(player5, 9, set_flag_method)(player5, 1) == S_OK && METHOD(player, 45, plain_method)(player) == S_OK);
	CHECK(wait_for(&frame) && frame.sender == player);
	if ((line = check_picture(player5)))
		return line;
	CHECK(wait_for(&ended) && ended.sender == player && frame.count > 2);
	CHECK(METHOD(player, 12, number_method)(player, &state) == S_OK && state == PAUSED);
	CHECK(METHOD(player5, 9, set_flag_method)(player5, 0) == S_OK);
	drop(player5);
	return 0;
}

/* ---- A stream of a file, which a film is as well and COM can read ---- */

static int check_stream(const WCHAR *path)
{
	const HMODULE shell = LoadLibraryW(L"shcore.dll");
	HRESULT (WINAPI *on_file)(const WCHAR *, DWORD, const GUID *, object **) = (void *)GetProcAddress(shell, "CreateRandomAccessStreamOnFile");
	HRESULT (WINAPI *over)(object *, const GUID *, IStream **) = (void *)GetProcAddress(shell, "CreateStreamOverRandomAccessStream");
	object *stream = NULL, *source = NULL, *given = NULL;
	IStream *bytes = NULL;
	STATSTG about;
	DWORD first = 0;
	ULONG count = 0;
	CHECK(on_file && over && on_file(path, 0, &random_stream, &stream) == S_OK && over(stream, &IID_IStream, &bytes) == S_OK);
	CHECK(IStream_Read(bytes, &first, 4, &count) == S_OK && count == 4 && first == 0x5367674fu);
	CHECK(IStream_Stat(bytes, &about, STATFLAG_NONAME) == S_OK && about.cbSize.QuadPart > 1000);
	drop(bytes);
	CHECK(METHOD(sources, 11, stream_method)(sources, stream, text_of(L"video/ogg"), &source) == S_OK);
	drop(stream);
	CHECK(METHOD(source2, 7, give_method)(source2, source) == S_OK && wait_for(&opened));
	CHECK(METHOD(source2, 6, object_method)(source2, &given) == S_OK && given);
	drop(given);
	drop(source);
	return 0;
}

static int check_failure(void)
{
	object *source, *closing;
	INT32 state = 9;
	double volume = 0;
	CHECK(METHOD(sources, 13, make_method)(sources, address_of(L"C:\\missing\\film.ogg"), &source) == S_OK);
	CHECK(METHOD(source2, 7, give_method)(source2, source) == S_OK && wait_for(&failed));
	CHECK(METHOD(session, 30, number_method)(session, &state) == S_OK && !state);
	drop(source);
	CHECK(METHOD(player, 22, real_method)(player, &volume) == S_OK && volume == 1);
	CHECK(query(player, &closable, &closing) == S_OK && METHOD(closing, 6, plain_method)(closing) == S_OK);
	CHECK(METHOD(player, 45, plain_method)(player) == (HRESULT)0x80000013);
	drop(closing);
	return 0;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW(), *path = line;
	object *made = NULL, *item = NULL, *player3 = NULL;
	int wrong;
	for (; *line; ++line)
		if (*line == L' ')
			path = line + 1;
	CHECK(SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED)));
	CHECK((sources = class_of(L"Windows.Media.Core.MediaSource", &source_statics)));
	CHECK(RoActivateInstance(text_of(L"Windows.Media.Playback.MediaPlayer"), (IInspectable **)&made) == S_OK && query(made, &player_iid, &player) == S_OK);
	CHECK(query(player, &player3_iid, &player3) == S_OK && query(player, &player_source2, &source2) == S_OK);
	CHECK(METHOD(player3, 24, object_method)(player3, &session) == S_OK && hear_event(player3, 8, &changed) == S_OK);
	CHECK(hear_event(player, 25, &opened) == S_OK && hear_event(player, 27, &ended) == S_OK && hear_event(player, 29, &failed) == S_OK);
	if ((wrong = check_item(path, &item)) || (wrong = check_opened(item)) || (wrong = check_playing()) || (wrong = check_stream(path))
		|| (wrong = check_failure()))
		return wrong;
	drop(item);
	drop(player3);
	drop(source2);
	drop(session);
	drop(player);
	drop(made);
	return 0;
}
