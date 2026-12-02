// The interfaces of DirectComposition's device that Windows does not document, as the compositor of the Windows App SDK uses them on
// Windows 10: the number of the batch of changes being built and of the last one done, an event set when a commit is done, and a
// shared visual opened by its handle, and the target that hosts content inside that visual, opened by the same handle. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const GUID iid_desktop = {0x5f4633fe, 0x1e08, 0x4cb8, {0x8c, 0x75, 0xce, 0x24, 0x33, 0x3f, 0x56, 0x02}};
static const GUID iid_device = {0xc37ea93a, 0xe7aa, 0x450d, {0xb1, 0x6f, 0x97, 0x46, 0xcb, 0x04, 0x07, 0xf3}};
static const GUID iid_batches = {0x28d6ad3d, 0xee2a, 0x4bcd, {0x94, 0x19, 0x7d, 0x54, 0x80, 0x04, 0x35, 0xb1}};
static const GUID iid_commits = {0x6b556968, 0x2d25, 0x11e2, {0x99, 0xf6, 0x8b, 0xc3, 0x60, 0x88, 0x70, 0x9b}};
static const GUID iid_shared = {0xd14b6158, 0xc3fa, 0x4bce, {0x9c, 0x1f, 0xb6, 0x1d, 0x86, 0x65, 0xea, 0xb0}};
static const GUID iid_target = {0xeacdd04c, 0x117e, 0x4e17, {0x88, 0xf4, 0xd1, 0xb1, 0x2b, 0x0e, 0x3d, 0x89}};
static const GUID iid_visual = {0x4d93059d, 0x097b, 0x4651, {0x9a, 0x60, 0xf0, 0xf2, 0x51, 0x16, 0xe2, 0xf3}};

typedef struct object {
	void **vtbl;
} object;

typedef HRESULT (WINAPI *create_device)(void *, const GUID *, void **);
typedef HRESULT (WINAPI *create_handle)(HANDLE *);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, object **);
typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *plain_method)(object *);
typedef HRESULT (WINAPI *number_method)(object *, UINT *);
typedef HRESULT (WINAPI *event_method)(object *, HANDLE);
typedef HRESULT (WINAPI *open_method)(object *, HANDLE, const GUID *, object **);
typedef HRESULT (WINAPI *make_method)(object *, object **);
typedef HRESULT (WINAPI *child_method)(object *, object *);

static HRESULT query(object *self, const GUID *iid, object **out) { return ((query_method)self->vtbl[0])(self, iid, out); }
static ULONG release(object *self) { return ((release_method)self->vtbl[2])(self); }

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"dcomp.dll");
	if (!library)
		return 1;
	create_device create = (create_device)GetProcAddress(library, "DCompositionCreateDevice3");
	create_handle shared_handle = (create_handle)GetProcAddress(library, MAKEINTRESOURCEA(1040));
	if (!create || !shared_handle)
		return 2;
	object *desktop = NULL, *batches = NULL, *commits = NULL;
	if (create(NULL, &iid_desktop, (void **)&desktop) != S_OK)
		return 3;
	if (query(desktop, &iid_batches, &batches) != S_OK || query(desktop, &iid_commits, &commits) != S_OK)
		return 4;
	// The batch being built is the one after the last one done; a commit hands it over and starts the next.
	UINT building = 0, done = 0;
	if (((number_method)batches->vtbl[46])(batches, &building) != S_OK || ((number_method)batches->vtbl[45])(batches, &done) != S_OK ||
		building != done + 1)
		return 5;
	HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (((event_method)commits->vtbl[8])(commits, event) != S_OK)
		return 6;
	if (WaitForSingleObject(event, 0) != WAIT_TIMEOUT)
		return 7;
	if (((plain_method)desktop->vtbl[3])(desktop) != S_OK || WaitForSingleObject(event, 1000) != WAIT_OBJECT_0)
		return 8;
	UINT after = 0;
	if (((number_method)batches->vtbl[46])(batches, &after) != S_OK || after != building + 1 ||
		((number_method)batches->vtbl[45])(batches, &done) != S_OK || done != building)
		return 9;
	// Another device opens the visual a shared handle stands for.
	object *device = NULL, *shared = NULL, *visual = NULL, *face = NULL;
	HANDLE handle = NULL;
	if (create(NULL, &iid_device, (void **)&device) != S_OK || query(device, &iid_shared, &shared) != S_OK)
		return 10;
	if (shared_handle(&handle) != S_OK || !handle)
		return 11;
	if (((open_method)shared->vtbl[29])(shared, handle, &iid_visual, &visual) != S_OK || !visual || query(visual, &iid_visual, &face) != S_OK)
		return 12;
	// The same handle as a target: its root is the shared visual's content, and no root leaves the visual empty.
	object *target = NULL, *root = NULL;
	if (((open_method)shared->vtbl[29])(shared, handle, &iid_target, &target) != S_OK || !target)
		return 15;
	if (((make_method)device->vtbl[7])(device, &root) != S_OK || ((child_method)target->vtbl[3])(target, root) != S_OK)
		return 16;
	if (((child_method)visual->vtbl[17])(visual, root) != S_OK || ((child_method)target->vtbl[3])(target, root) != S_OK)
		return 17;
	if (((child_method)target->vtbl[3])(target, NULL) != S_OK || ((child_method)visual->vtbl[17])(visual, root) != E_INVALIDARG)
		return 18;
	release(root);
	release(target);
	object *none = NULL;
	if (((open_method)shared->vtbl[29])(shared, NULL, &iid_visual, &none) != E_INVALIDARG || none)
		return 13;
	release(face);
	release(visual);
	release(shared);
	release(device);
	release(commits);
	release(batches);
	if (release(desktop) != 0)
		return 14;
	CloseHandle(event);
	CloseHandle(handle);
	return 0;
}
