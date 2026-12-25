/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: threads that hold what started them, memory shared between processes, and the small calls on COM objects. */
#include "items.h"
#include <docobj.h>

#undef IStream_Read
#undef IStream_Write
HRESULT WINAPI IStream_Read(IStream *stream, void *data, ULONG size);
HRESULT WINAPI IStream_Write(IStream *stream, const void *data, ULONG size);
UINT WINAPI GetDpiForSystem(void);

/* ---- references of threads and of the process ---- */

static volatile LONG reference_slot = -1;
static IUnknown *volatile process_reference;

static DWORD slot(void)
{
	if (reference_slot == -1) {
		const DWORD made = TlsAlloc();
		if (InterlockedCompareExchange(&reference_slot, made, -1) != -1)
			TlsFree(made);
	}
	return reference_slot;
}

HRESULT WINAPI SHSetThreadRef(IUnknown *object)
{
	return TlsSetValue(slot(), object) ? S_OK : E_FAIL;
}

HRESULT WINAPI SHGetThreadRef(IUnknown **out)
{
	IUnknown *const object = TlsGetValue(slot());
	*out = object;
	if (!object)
		return E_NOINTERFACE;
	IUnknown_AddRef(object);
	return S_OK;
}

/* Nothing to do: a thread lets its own reference go. */
HRESULT WINAPI SHReleaseThreadRef(void) { return S_OK; }

void WINAPI SetProcessReference(IUnknown *object) { process_reference = object; }

HRESULT WINAPI GetProcessReference(IUnknown **out)
{
	if (!(*out = process_reference))
		return E_FAIL;
	IUnknown_AddRef(*out);
	return S_OK;
}

/* An object that counts into the caller's number and wakes the thread it was made on when nobody holds it. */
typedef struct {
	IUnknown face;
	LONG *count;
	DWORD thread;
} ThreadReference;

static HRESULT WINAPI reference_query(IUnknown *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (!IsEqualIID(iid, &IID_IUnknown)) {
		*out = NULL;
		return E_NOINTERFACE;
	}
	*out = face;
	IUnknown_AddRef(face);
	return S_OK;
}

static ULONG WINAPI reference_add(IUnknown *face)
{
	return InterlockedIncrement(((ThreadReference *)face)->count);
}

static ULONG WINAPI reference_release(IUnknown *face)
{
	ThreadReference *const self = (ThreadReference *)face;
	const LONG left = InterlockedDecrement(self->count);
	if (!left) {
		PostThreadMessageW(self->thread, WM_NULL, 0, 0);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static const IUnknownVtbl reference_calls = {reference_query, reference_add, reference_release};

HRESULT WINAPI SHCreateThreadRef(LONG *count, IUnknown **out)
{
	if (!count || !out)
		return E_INVALIDARG;
	*out = NULL;
	ThreadReference *const self = HeapAlloc(GetProcessHeap(), 0, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = (IUnknownVtbl *)&reference_calls;
	self->count = count;
	self->thread = GetCurrentThreadId();
	*count = 1;
	*out = &self->face;
	return S_OK;
}

typedef struct {
	LPTHREAD_START_ROUTINE run, first;
	void *data;
	DWORD flags;
	HANDLE ready;
	IUnknown *thread, *process;
	HMODULE library;
} ThreadStart;

static HRESULT enter_com(DWORD flags)
{
	if (flags & CTF_OLEINITIALIZE)
		return OleInitialize(NULL);
	if (flags & (CTF_COINIT | CTF_COINIT_MTA)) {
		/* A thread that already has the other model goes without its old features only. */
		const HRESULT status = CoInitializeEx(NULL, (flags & CTF_COINIT_MTA ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED) | COINIT_DISABLE_OLE1DDE);
		return status;
	}
	return E_FAIL;
}

static DWORD WINAPI started(void *argument)
{
	ThreadStart start = *(ThreadStart *)argument;
	const HRESULT com = enter_com(start.flags);
	/* The one who started the thread waits until the first call is over. */
	if (start.first)
		start.first(start.data);
	SetEvent(start.ready);
	const DWORD result = start.run(start.data);
	if (SUCCEEDED(com)) {
		if (start.flags & CTF_OLEINITIALIZE)
			OleUninitialize();
		else
			CoUninitialize();
	}
	if (start.thread)
		IUnknown_Release(start.thread);
	if (start.process)
		IUnknown_Release(start.process);
	if (start.library)
		FreeLibraryAndExitThread(start.library, result);
	return result;
}

BOOL WINAPI SHCreateThreadWithHandle(LPTHREAD_START_ROUTINE run, void *data, SHCT_FLAGS flags, LPTHREAD_START_ROUTINE first, HANDLE *handle)
{
	ThreadStart start = {run, first, data, flags};
	HANDLE thread;
	if (handle)
		*handle = NULL;
	if (!(start.ready = CreateEventW(NULL, TRUE, FALSE, NULL)))
		return FALSE;
	if (flags & CTF_THREAD_REF)
		SHGetThreadRef(&start.thread);
	else if (flags & CTF_REF_COUNTED)
		SHGetThreadRef(&start.thread);
	if (flags & CTF_PROCESS_REF)
		GetProcessReference(&start.process);
	if (flags & CTF_FREELIBANDEXIT)
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)run, &start.library);
	if ((thread = CreateThread(NULL, 0, started, &start, 0, NULL))) {
		WaitForSingleObject(start.ready, INFINITE);
		CloseHandle(start.ready);
		if (handle)
			*handle = thread;
		else
			CloseHandle(thread);
		return TRUE;
	}
	CloseHandle(start.ready);
	if (start.thread)
		IUnknown_Release(start.thread);
	if (start.process)
		IUnknown_Release(start.process);
	if (start.library)
		FreeLibrary(start.library);
	if (!(flags & CTF_INSIST))
		return FALSE;
	/* The work is done all the same, here. */
	if (first)
		first(data);
	run(data);
	return TRUE;
}

BOOL WINAPI SHCreateThread(LPTHREAD_START_ROUTINE run, void *data, SHCT_FLAGS flags, LPTHREAD_START_ROUTINE first)
{
	return SHCreateThreadWithHandle(run, data, flags, first, NULL);
}

/* ---- memory shared between processes ---- */

typedef struct {
	DWORD size, reserved;
} SharedHeader;

/* A handle of one process as another one holds it. */
static HANDLE handed(HANDLE handle, DWORD from, DWORD to, DWORD options)
{
	const DWORD self = GetCurrentProcessId();
	const HANDLE giver = from == self ? GetCurrentProcess() : OpenProcess(PROCESS_DUP_HANDLE, FALSE, from);
	const HANDLE taker = to == self ? GetCurrentProcess() : OpenProcess(PROCESS_DUP_HANDLE, FALSE, to);
	HANDLE copy = NULL;
	if (giver && taker && !DuplicateHandle(giver, handle, taker, &copy, FILE_MAP_ALL_ACCESS, FALSE, options))
		copy = NULL;
	if (giver && from != self)
		CloseHandle(giver);
	if (taker && to != self)
		CloseHandle(taker);
	return copy;
}

HANDLE WINAPI SHAllocShared(const void *data, DWORD size, DWORD process)
{
	const HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, size + sizeof(SharedHeader), NULL);
	SharedHeader *const block = map ? MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0) : NULL;
	HANDLE result = NULL;
	if (block) {
		block->size = size;
		if (data)
			memcpy(block + 1, data, size);
		UnmapViewOfFile(block);
		result = handed(map, GetCurrentProcessId(), process, 0);
	}
	if (map)
		CloseHandle(map);
	return result;
}

void *WINAPI SHLockShared(HANDLE handle, DWORD process)
{
	const HANDLE map = handed(handle, process, GetCurrentProcessId(), 0);
	SharedHeader *const block = map ? MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0) : NULL;
	if (map)
		CloseHandle(map);
	return block ? block + 1 : NULL;
}

BOOL WINAPI SHUnlockShared(void *data)
{
	return UnmapViewOfFile((SharedHeader *)data - 1);
}

BOOL WINAPI SHFreeShared(HANDLE handle, DWORD process)
{
	if (!handle)
		return TRUE;
	const HANDLE map = handed(handle, process, GetCurrentProcessId(), DUPLICATE_CLOSE_SOURCE);
	return map && CloseHandle(map);
}

/* ---- calls on objects ---- */

void WINAPI IUnknown_AtomicRelease(void **place)
{
	IUnknown *const object = place ? InterlockedExchangePointer(place, NULL) : NULL;
	if (object)
		IUnknown_Release(object);
}

void WINAPI IUnknown_Set(IUnknown **place, IUnknown *object)
{
	if (object)
		IUnknown_AddRef(object);
	object = InterlockedExchangePointer((void **)place, object);
	if (object)
		IUnknown_Release(object);
}

HRESULT WINAPI IUnknown_SetSite(IUnknown *object, IUnknown *site)
{
	IObjectWithSite *sited;
	IInternetSecurityManager *manager;
	HRESULT status;
	if (!object)
		return E_FAIL;
	if (SUCCEEDED(status = IUnknown_QueryInterface(object, &IID_IObjectWithSite, (void **)&sited))) {
		status = sited->lpVtbl->SetSite(sited, site);
		sited->lpVtbl->Release(sited);
	} else if (SUCCEEDED(IUnknown_QueryInterface(object, &IID_IInternetSecurityManager, (void **)&manager))) {
		status = manager->lpVtbl->SetSecuritySite(manager, (IInternetSecurityMgrSite *)site);
		manager->lpVtbl->Release(manager);
	}
	return status;
}

HRESULT WINAPI IUnknown_GetSite(IUnknown *object, REFIID iid, void **out)
{
	IObjectWithSite *sited;
	HRESULT status;
	if (!object)
		return E_FAIL;
	if (FAILED(status = IUnknown_QueryInterface(object, &IID_IObjectWithSite, (void **)&sited)))
		return status;
	status = sited->lpVtbl->GetSite(sited, iid, out);
	sited->lpVtbl->Release(sited);
	return status;
}

HRESULT WINAPI IUnknown_GetWindow(IUnknown *object, HWND *window)
{
	/* Each of these has the window right after the calls of every object. */
	const IID *const kinds[] = {&IID_IOleWindow, &IID_IInternetSecurityMgrSite};
	IOleWindow *holder;
	HRESULT status = E_FAIL;
	*window = NULL;
	for (int at = 0; object && at < ARRAYSIZE(kinds); ++at)
		if (SUCCEEDED(status = IUnknown_QueryInterface(object, kinds[at], (void **)&holder))) {
			status = holder->lpVtbl->GetWindow(holder, window);
			holder->lpVtbl->Release(holder);
			break;
		}
	return status;
}

HRESULT WINAPI ConnectToConnectionPoint(IUnknown *sink, REFIID iid, BOOL connect, IUnknown *source, DWORD *cookie, IConnectionPoint **out)
{
	IConnectionPointContainer *container;
	IConnectionPoint *point;
	HRESULT status;
	if (out)
		*out = NULL;
	if (!source || (connect && !sink))
		return E_FAIL;
	if (FAILED(status = IUnknown_QueryInterface(source, &IID_IConnectionPointContainer, (void **)&container)))
		return status;
	if (SUCCEEDED(status = container->lpVtbl->FindConnectionPoint(container, iid, &point))) {
		status = connect ? point->lpVtbl->Advise(point, sink, cookie) : point->lpVtbl->Unadvise(point, *cookie);
		if (FAILED(status) && connect)
			*cookie = 0;
		if (SUCCEEDED(status) && out)
			*out = point;
		else
			point->lpVtbl->Release(point);
	}
	container->lpVtbl->Release(container);
	return status;
}

HRESULT WINAPI IStream_WritePidl(IStream *stream, PCUIDLIST_RELATIVE list)
{
	const ULONG size = ILGetSize(list);
	const HRESULT status = IStream_Write(stream, &size, sizeof size);
	return FAILED(status) ? status : IStream_Write(stream, list, size);
}

HRESULT WINAPI IStream_ReadPidl(IStream *stream, PIDLIST_RELATIVE *out)
{
	ULONG size, at = 0;
	HRESULT status = IStream_Read(stream, &size, sizeof size);
	BYTE *list;
	*out = NULL;
	if (FAILED(status))
		return status;
	if (size < sizeof(USHORT) || size > 0x100000)
		return E_FAIL;
	if (!(list = CoTaskMemAlloc(size)))
		return E_OUTOFMEMORY;
	status = IStream_Read(stream, list, size);
	/* A list that does not end where its bytes do is no list. */
	while (SUCCEEDED(status) && at + sizeof(USHORT) <= size && *(const USHORT *)(list + at))
		at += *(const USHORT *)(list + at);
	if (SUCCEEDED(status) && at + sizeof(USHORT) != size)
		status = E_FAIL;
	if (FAILED(status))
		CoTaskMemFree(list);
	else
		*out = (PIDLIST_RELATIVE)list;
	return status;
}

/* Whether the context says the class is not to be bound through, as one being bound already is. */
BOOL WINAPI SHSkipJunction(IBindCtx *context, const CLSID *wanted)
{
	IUnknown *object;
	IPersist *kind;
	CLSID found;
	BOOL skip = FALSE;
	if (!context || FAILED(context->lpVtbl->GetObjectParam(context, (LPOLESTR)L"Skip Binding CLSID", &object)))
		return FALSE;
	if (SUCCEEDED(IUnknown_QueryInterface(object, &IID_IPersist, (void **)&kind))) {
		skip = SUCCEEDED(kind->lpVtbl->GetClassID(kind, &found)) && IsEqualCLSID(&found, wanted);
		kind->lpVtbl->Release(kind);
	}
	IUnknown_Release(object);
	return skip;
}

HRESULT WINAPI SHCreateStreamWrapper(BYTE *data, DWORD size, DWORD reserved, IStream **out)
{
	*out = NULL;
	if (reserved || (size && !data))
		return E_INVALIDARG;
	*out = SHCreateMemStream(data, size);
	return *out ? S_OK : E_OUTOFMEMORY;
}

/* There are no folder views that keep their state. */
HRESULT WINAPI SHGetViewStatePropertyBag(LPCITEMIDLIST list, LPCWSTR name, DWORD flags, REFIID iid, void **out)
{
	*out = NULL;
	return E_NOTIMPL;
}

/* ---- windows, menus and modules ---- */

HMODULE WINAPI MLLoadLibraryW(LPCWSTR name, HMODULE near_module, DWORD pages) { return LoadLibraryW(name); }
HMODULE WINAPI MLLoadLibraryA(LPCSTR name, HMODULE near_module, DWORD pages) { return LoadLibraryA(name); }
BOOL WINAPI MLFreeLibrary(HMODULE library) { return FreeLibrary(library); }

LRESULT WINAPI SHSendMessageBroadcastW(UINT message, WPARAM first, LPARAM second)
{
	DWORD_PTR result = 0;
	return SendMessageTimeoutW(HWND_BROADCAST, message, first, second, SMTO_ABORTIFHUNG, 2000, &result) ? result : 0;
}

LRESULT WINAPI SHSendMessageBroadcastA(UINT message, WPARAM first, LPARAM second)
{
	DWORD_PTR result = 0;
	return SendMessageTimeoutA(HWND_BROADCAST, message, first, second, SMTO_ABORTIFHUNG, 2000, &result) ? result : 0;
}

int WINAPI GetMenuPosFromID(HMENU menu, UINT id)
{
	MENUITEMINFOW item = {sizeof item, MIIM_ID};
	for (int at = GetMenuItemCount(menu) - 1; at >= 0; --at)
		if (GetMenuItemInfoW(menu, at, TRUE, &item) && item.wID == id)
			return at;
	return -1;
}

/* S_OK for the window itself and those in it. */
HRESULT WINAPI SHIsChildOrSelf(HWND parent, HWND window)
{
	return parent && window && (parent == window || IsChild(parent, window)) ? S_OK : S_FALSE;
}

HPALETTE WINAPI SHCreateShellPalette(HDC context) { return CreateHalftonePalette(context); }

/* ---- the scale of the screen ---- */

UINT WINAPI GetDpiForShellUIComponent(int component) { return GetDpiForSystem(); }

/* The scale is that of the start all along, so what is registered here is never told anything. */
HRESULT WINAPI RegisterScaleChangeEvent(HANDLE event, DWORD_PTR *cookie)
{
	if (!event || !cookie)
		return E_INVALIDARG;
	*cookie = 1;
	return S_OK;
}

HRESULT WINAPI UnregisterScaleChangeEvent(DWORD_PTR cookie) { return S_OK; }

HRESULT WINAPI RegisterScaleChangeNotifications(int device, HWND window, UINT message, DWORD *cookie)
{
	if (!window || !cookie)
		return E_INVALIDARG;
	*cookie = 1;
	return S_OK;
}

HRESULT WINAPI RevokeScaleChangeNotifications(int device, DWORD cookie) { return S_OK; }
