// The core UI object of core messaging, as the Windows App SDK opens its visual diagnostics port with it: the object, its channel
// and port, a callback registered for the port's clients, and the channel opened. No client connects, so the callback is never
// called. The exit code names the first check that failed.
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const GUID iid_unknown = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID iid_core_ui = {0x4b2edab9, 0x129b, 0x4733, {0xbe, 0x15, 0x35, 0x68, 0x53, 0xd5, 0x5a, 0xce}};
static const GUID iid_port = {0xfcd9d50d, 0x0902, 0x4a2d, {0xac, 0x94, 0xb9, 0x5c, 0x33, 0x16, 0xf6, 0xa0}};
static const GUID iid_channel = {0x37a94c05, 0x1aa6, 0x4cea, {0x90, 0x49, 0x08, 0x3b, 0xba, 0x05, 0x5c, 0xec}};

typedef struct object {
	void **vtbl;
} object;

typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *channel_method)(object *, object **);
typedef HRESULT (WINAPI *port_method)(object *, void *, object **);
typedef HRESULT (WINAPI *listen_method)(object *, void *, void *, object *, void *);
typedef HRESULT (WINAPI *open_method)(object *, void *, void *, UINT32);
typedef HRESULT (WINAPI *create_function)(object **);

static LONG connections;

static HRESULT WINAPI on_client(void *context, void *client)
{
	InterlockedIncrement(&connections);
	return S_OK;
}

static HRESULT query(object *self, const GUID *iid, object **out)
{
	return ((query_method)self->vtbl[0])(self, iid, (void **)out);
}

static ULONG release(object *self) { return ((release_method)self->vtbl[2])(self); }

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"coremessaging.dll");
	if (!library)
		return 1;
	create_function create = (create_function)GetProcAddress(library, "CoreUICreate");
	if (!create)
		return 2;
	object *core = NULL, *unknown = NULL, *ui = NULL, *missing = (object *)1;
	if (create(&core) != S_OK || !core)
		return 3;
	if (query(core, &iid_unknown, &unknown) != S_OK || unknown != core || query(core, &iid_core_ui, &ui) != S_OK || ui != core)
		return 4;
	if (query(core, &iid_port, &missing) != E_NOINTERFACE || missing)
		return 5;
	object *port = NULL, *port_face = NULL, *channel = NULL, *channel_face = NULL;
	if (((port_method)ui->vtbl[8])(ui, (void *)L"port", &port) != S_OK || !port || query(port, &iid_port, &port_face) != S_OK)
		return 6;
	int registration = 0;
	if (((listen_method)ui->vtbl[12])(ui, on_client, &registration, port_face, &registration) != S_OK)
		return 7;
	if (((listen_method)ui->vtbl[12])(ui, NULL, NULL, port_face, NULL) != E_INVALIDARG)
		return 8;
	if (((channel_method)ui->vtbl[3])(ui, &channel) != S_OK || !channel || query(channel, &iid_channel, &channel_face) != S_OK)
		return 9;
	if (((open_method)channel_face->vtbl[5])(channel_face, &registration, NULL, 2) != S_OK)
		return 10;
	// Nothing connects, so the callback has not run.
	Sleep(50);
	if (connections)
		return 11;
	if (release(channel_face) != 1 || release(channel) != 0 || release(port_face) != 1 || release(port) != 0)
		return 12;
	if (release(ui) != 2 || release(unknown) != 1 || release(core) != 0)
		return 13;
	return 0;
}
