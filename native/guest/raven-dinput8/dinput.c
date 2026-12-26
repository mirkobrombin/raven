/* SPDX-License-Identifier: MIT
 *
 * The calls that make DirectInput, its object in its wide and ANSI forms, and the class factories: the devices are the system mouse and
 * keyboard and the host's game controllers.
 */
#include "dinput_private.h"

CRITICAL_SECTION di_lock;
static LONG locks;

void di_trace(const char *what, const char *detail)
{
	static void (WINAPI *raven_trace)(const char *);
	static BOOL looked;
	if (!looked) {
		raven_trace = (void (WINAPI *)(const char *))GetProcAddress(LoadLibraryW(L"ravenhost.dll"), "RavenTrace");
		looked = TRUE;
	}
	if (!raven_trace)
		return;
	char line[256] = "dinput8: ";
	lstrcpynA(line + 9, what, (int)sizeof line - 9);
	const int used = lstrlenA(line);
	lstrcpynA(line + used, detail, (int)sizeof line - used);
	raven_trace(line);
}

HRESULT di_missing(const char *method)
{
	di_trace(method, " is not implemented");
	return DIERR_UNSUPPORTED;
}

static inline directinput *impl_from_w(IDirectInput8W *iface) { return CONTAINING_RECORD(iface, directinput, IDirectInput8W_iface); }
static inline directinput *impl_from_a(IDirectInput8A *iface) { return CONTAINING_RECORD(iface, directinput, IDirectInput8A_iface); }

static HRESULT WINAPI di_QueryInterface(IDirectInput8W *iface, REFIID riid, void **out)
{
	directinput *object = impl_from_w(iface);
	if (!out)
		return E_POINTER;
	if (same_guid(riid, &IID_IUnknown) || IS_INPUT_W(riid))
		*out = &object->IDirectInput8W_iface;
	else if (IS_INPUT_A(riid))
		*out = &object->IDirectInput8A_iface;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&object->ref);
	return S_OK;
}

static ULONG WINAPI di_AddRef(IDirectInput8W *iface) { return InterlockedIncrement(&impl_from_w(iface)->ref); }

static ULONG WINAPI di_Release(IDirectInput8W *iface)
{
	directinput *object = impl_from_w(iface);
	const ULONG ref = InterlockedDecrement(&object->ref);
	if (!ref) {
		FREE(object);
		InterlockedDecrement(&locks);
	}
	return ref;
}

static HRESULT WINAPI di_CreateDevice(IDirectInput8W *iface, REFGUID guid, IDirectInputDevice8W **out, IUnknown *outer)
{
	directinput *object = impl_from_w(iface);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!guid)
		return E_POINTER;
	/* No device is part of another object, and one that asks gets it all the same. */
	(void)outer;
	if (!object->version)
		return DIERR_NOTINITIALIZED;
	device *made;
	const HRESULT result = device_create(object->version, guid, &made);
	if (SUCCEEDED(result))
		*out = &made->IDirectInputDevice8W_iface;
	return result;
}

/* Whether a device of this kind belongs to the class or type EnumDevices asks for. */
static BOOL device_matches(enum device_kind kind, DWORD own, DWORD type)
{
#ifdef OLDER
	return !type || type == LOBYTE(own);
#else
	if (HIWORD(type))
		return FALSE;
	switch (LOBYTE(type)) {
	case DI8DEVCLASS_ALL:
		return TRUE;
	case DI8DEVCLASS_POINTER:
		return kind == DEVICE_MOUSE;
	case DI8DEVCLASS_KEYBOARD:
		return kind == DEVICE_KEYBOARD;
	case DI8DEVCLASS_GAMECTRL:
		return kind == DEVICE_GAMEPAD;
	case DI8DEVCLASS_DEVICE:
		return FALSE;
	default:
		return LOBYTE(type) == LOBYTE(own);
	}
#endif
}

static BOOL known_type(DWORD type)
{
#ifdef OLDER
	return type <= 4;
#else
	return type <= DI8DEVCLASS_GAMECTRL || (type >= DI8DEVTYPE_DEVICE && type <= DI8DEVTYPE_SUPPLEMENTAL);
#endif
}

static const DWORD enum_flags = DIEDFL_ATTACHEDONLY | DIEDFL_FORCEFEEDBACK | DIEDFL_INCLUDEALIASES | DIEDFL_INCLUDEPHANTOMS
#ifndef OLDER
	| DIEDFL_INCLUDEHIDDEN
#endif
	;

static HRESULT WINAPI di_EnumDevices(IDirectInput8W *iface, DWORD type, LPDIENUMDEVICESCALLBACKW callback, void *context, DWORD flags)
{
	if (!callback || (flags & ~enum_flags) || !known_type(LOWORD(type)))
		return DIERR_INVALIDPARAM;
	if (!impl_from_w(iface)->version)
		return DIERR_NOTINITIALIZED;
	/* No device has force feedback. */
	if (flags & DIEDFL_FORCEFEEDBACK)
		return DI_OK;
	for (DWORD index = 0; index < 2 + RAVEN_GAMEPADS; ++index) {
		const enum device_kind kind = index == 0 ? DEVICE_MOUSE : index == 1 ? DEVICE_KEYBOARD : DEVICE_GAMEPAD;
		DIDEVICEINSTANCEW instance;
		if (!device_instance(kind, index < 2 ? 0 : index - 2, &instance) || !device_matches(kind, instance.dwDevType, type))
			continue;
		if (callback(&instance, context) == DIENUM_STOP)
			break;
	}
	return DI_OK;
}

static HRESULT WINAPI di_GetDeviceStatus(IDirectInput8W *iface, REFGUID guid)
{
	enum device_kind kind;
	DWORD place;
	if (!guid)
		return E_POINTER;
	if (!impl_from_w(iface)->version)
		return DIERR_NOTINITIALIZED;
	if (!device_kind_of(guid, &kind, &place))
		return DIERR_DEVICENOTREG;
	/* The other names of the mouse and the keyboard are of devices that are never there by themselves. */
	return kind == DEVICE_GAMEPAD || same_guid(guid, &GUID_SysMouse) || same_guid(guid, &GUID_SysKeyboard) ? DI_OK : DI_NOTATTACHED;
}

static HRESULT WINAPI di_RunControlPanel(IDirectInput8W *iface, HWND owner, DWORD flags)
{
	if (flags)
		return DIERR_INVALIDPARAM;
	if (!impl_from_w(iface)->version)
		return DIERR_NOTINITIALIZED;
	di_trace("RunControlPanel", " has no control panel to show");
	return DI_OK;
}

HRESULT check_version(HINSTANCE instance, DWORD version)
{
	if (!instance && version >= 0x500)
		return DIERR_INVALIDPARAM;
	if (!version)
		return DIERR_NOTINITIALIZED;
#ifdef OLDER
	static const WORD served[] = {0x300, 0x500, 0x50a, 0x5b2, 0x602, 0x61a, 0x700};
	for (DWORD index = 0; index < ARRAYSIZE(served); ++index)
		if (version == served[index])
			return DI_OK;
	return version > 0x700 ? DIERR_OLDDIRECTINPUTVERSION : DIERR_BETADIRECTINPUTVERSION;
#else
	return version == DIRECTINPUT_VERSION ? DI_OK : version > DIRECTINPUT_VERSION ? DIERR_OLDDIRECTINPUTVERSION : DIERR_BETADIRECTINPUTVERSION;
#endif
}

static HRESULT WINAPI di_Initialize(IDirectInput8W *iface, HINSTANCE instance, DWORD version)
{
	const HRESULT result = check_version(instance, version);
	if (SUCCEEDED(result))
		impl_from_w(iface)->version = version;
	return result;
}

static HRESULT WINAPI di_FindDevice(IDirectInput8W *iface, REFGUID guid, LPCWSTR name, GUID *instance)
{
	if (!guid || !name || !instance)
		return E_POINTER;
	/* FindDevice looks for HID devices a notification named; the system mouse and keyboard are no such devices. */
	return DIERR_DEVICENOTREG;
}

#ifndef OLDER
static HRESULT WINAPI di_EnumDevicesBySemantics(IDirectInput8W *iface, LPCWSTR user, DIACTIONFORMATW *format,
	LPDIENUMDEVICESBYSEMANTICSCBW callback, void *context, DWORD flags)
{
	return di_missing("EnumDevicesBySemantics");
}

static HRESULT WINAPI di_ConfigureDevices(IDirectInput8W *iface, LPDICONFIGUREDEVICESCALLBACK callback, DICONFIGUREDEVICESPARAMSW *parameters,
	DWORD flags, void *context)
{
	return di_missing("ConfigureDevices");
}
#endif

#ifdef OLDER
/* The seventh version makes a device with the face the program names; the methods before it are those of every version. */
static HRESULT WINAPI di_CreateDeviceEx(IDirectInput7W *iface, REFGUID guid, REFIID riid, void **out, IUnknown *outer)
{
	IDirectInputDevice8W *made;
	if (!out || !riid)
		return E_POINTER;
	*out = NULL;
	HRESULT result = di_CreateDevice((IDirectInput8W *)iface, guid, &made, outer);
	if (FAILED(result))
		return result;
	result = IDirectInputDevice8_QueryInterface(made, riid, out);
	IDirectInputDevice8_Release(made);
	return result;
}

#define METHOD(name) (void *)name
static void *const di_vtbl[] = {
	METHOD(di_QueryInterface), METHOD(di_AddRef), METHOD(di_Release), METHOD(di_CreateDevice), METHOD(di_EnumDevices),
	METHOD(di_GetDeviceStatus), METHOD(di_RunControlPanel), METHOD(di_Initialize), METHOD(di_FindDevice), METHOD(di_CreateDeviceEx),
};
#else
static const IDirectInput8WVtbl di_vtbl = {
	di_QueryInterface, di_AddRef, di_Release, di_CreateDevice, di_EnumDevices, di_GetDeviceStatus, di_RunControlPanel, di_Initialize,
	di_FindDevice, di_EnumDevicesBySemantics, di_ConfigureDevices,
};
#endif

/* The ANSI form: the same object, with the instances and names it passes in the program's code page. */

static HRESULT WINAPI dia_QueryInterface(IDirectInput8A *iface, REFIID riid, void **out)
{
	return di_QueryInterface(&impl_from_a(iface)->IDirectInput8W_iface, riid, out);
}

static ULONG WINAPI dia_AddRef(IDirectInput8A *iface) { return di_AddRef(&impl_from_a(iface)->IDirectInput8W_iface); }
static ULONG WINAPI dia_Release(IDirectInput8A *iface) { return di_Release(&impl_from_a(iface)->IDirectInput8W_iface); }

static HRESULT WINAPI dia_CreateDevice(IDirectInput8A *iface, REFGUID guid, IDirectInputDevice8A **out, IUnknown *outer)
{
	IDirectInputDevice8W *wide;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const HRESULT result = di_CreateDevice(&impl_from_a(iface)->IDirectInput8W_iface, guid, &wide, outer);
	if (SUCCEEDED(result))
		*out = &CONTAINING_RECORD(wide, device, IDirectInputDevice8W_iface)->IDirectInputDevice8A_iface;
	return result;
}

struct ansi_enumeration {
	LPDIENUMDEVICESCALLBACKA callback;
	void *context;
};

static BOOL CALLBACK enumerate_ansi(const DIDEVICEINSTANCEW *wide, void *context)
{
	const struct ansi_enumeration *enumeration = context;
	DIDEVICEINSTANCEA ansi;
	instance_to_ansi(wide, &ansi);
	return enumeration->callback(&ansi, enumeration->context);
}

static HRESULT WINAPI dia_EnumDevices(IDirectInput8A *iface, DWORD type, LPDIENUMDEVICESCALLBACKA callback, void *context, DWORD flags)
{
	struct ansi_enumeration enumeration = {callback, context};
	if (!callback)
		return DIERR_INVALIDPARAM;
	return di_EnumDevices(&impl_from_a(iface)->IDirectInput8W_iface, type, enumerate_ansi, &enumeration, flags);
}

static HRESULT WINAPI dia_GetDeviceStatus(IDirectInput8A *iface, REFGUID guid)
{
	return di_GetDeviceStatus(&impl_from_a(iface)->IDirectInput8W_iface, guid);
}

static HRESULT WINAPI dia_RunControlPanel(IDirectInput8A *iface, HWND owner, DWORD flags)
{
	return di_RunControlPanel(&impl_from_a(iface)->IDirectInput8W_iface, owner, flags);
}

static HRESULT WINAPI dia_Initialize(IDirectInput8A *iface, HINSTANCE instance, DWORD version)
{
	return di_Initialize(&impl_from_a(iface)->IDirectInput8W_iface, instance, version);
}

static HRESULT WINAPI dia_FindDevice(IDirectInput8A *iface, REFGUID guid, LPCSTR name, GUID *instance)
{
	if (!guid || !name || !instance)
		return E_POINTER;
	return DIERR_DEVICENOTREG;
}

#ifndef OLDER
static HRESULT WINAPI dia_EnumDevicesBySemantics(IDirectInput8A *iface, LPCSTR user, DIACTIONFORMATA *format,
	LPDIENUMDEVICESBYSEMANTICSCBA callback, void *context, DWORD flags)
{
	return di_missing("EnumDevicesBySemantics");
}

static HRESULT WINAPI dia_ConfigureDevices(IDirectInput8A *iface, LPDICONFIGUREDEVICESCALLBACK callback, DICONFIGUREDEVICESPARAMSA *parameters,
	DWORD flags, void *context)
{
	return di_missing("ConfigureDevices");
}
#endif

#ifdef OLDER
static HRESULT WINAPI dia_CreateDeviceEx(IDirectInput7A *iface, REFGUID guid, REFIID riid, void **out, IUnknown *outer)
{
	return di_CreateDeviceEx((IDirectInput7W *)&impl_from_a((IDirectInput8A *)iface)->IDirectInput8W_iface, guid, riid, out, outer);
}

static void *const dia_vtbl[] = {
	METHOD(dia_QueryInterface), METHOD(dia_AddRef), METHOD(dia_Release), METHOD(dia_CreateDevice), METHOD(dia_EnumDevices),
	METHOD(dia_GetDeviceStatus), METHOD(dia_RunControlPanel), METHOD(dia_Initialize), METHOD(dia_FindDevice), METHOD(dia_CreateDeviceEx),
};
#else
static const IDirectInput8AVtbl dia_vtbl = {
	dia_QueryInterface, dia_AddRef, dia_Release, dia_CreateDevice, dia_EnumDevices, dia_GetDeviceStatus, dia_RunControlPanel,
	dia_Initialize, dia_FindDevice, dia_EnumDevicesBySemantics, dia_ConfigureDevices,
};
#endif

void hold_library(void) { InterlockedIncrement(&locks); }
void drop_library(void) { InterlockedDecrement(&locks); }

static directinput *directinput_new(void)
{
	directinput *object = ALLOC(sizeof *object);
	if (!object)
		return NULL;
	object->IDirectInput8W_iface.lpVtbl = (const IDirectInput8WVtbl *)&di_vtbl;
	object->IDirectInput8A_iface.lpVtbl = (const IDirectInput8AVtbl *)&dia_vtbl;
	object->ref = 1;
	InterlockedIncrement(&locks);
	return object;
}

/* A DirectInput of a version, begun, by the face the program names. */
static HRESULT create(HINSTANCE instance, DWORD version, REFIID riid, void **out)
{
	HRESULT result = check_version(instance, version);
	if (FAILED(result))
		return result;
	directinput *object = directinput_new();
	if (!object)
		return DIERR_OUTOFMEMORY;
	object->version = version;
	result = di_QueryInterface(&object->IDirectInput8W_iface, riid, out);
	di_Release(&object->IDirectInput8W_iface);
	return result;
}

#ifdef OLDER
HRESULT WINAPI DirectInputCreateEx(HINSTANCE instance, DWORD version, REFIID riid, void **out, IUnknown *outer)
{
	if (!out || !riid)
		return E_POINTER;
	if (!IS_INPUT_W(riid) && !IS_INPUT_A(riid))
		return DIERR_NOINTERFACE;
	*out = NULL;
	return outer ? DIERR_INVALIDPARAM : create(instance, version, riid, out);
}

HRESULT WINAPI DirectInputCreateW(HINSTANCE instance, DWORD version, IDirectInputW **out, IUnknown *outer)
{
	return DirectInputCreateEx(instance, version, &IID_IDirectInputW, (void **)out, outer);
}

HRESULT WINAPI DirectInputCreateA(HINSTANCE instance, DWORD version, IDirectInputA **out, IUnknown *outer)
{
	return DirectInputCreateEx(instance, version, &IID_IDirectInputA, (void **)out, outer);
}
#else
HRESULT WINAPI DirectInput8Create(HINSTANCE instance, DWORD version, REFIID riid, void **out, IUnknown *outer)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!riid)
		return E_POINTER;
	if (!same_guid(riid, &IID_IUnknown) && !IS_INPUT_W(riid) && !IS_INPUT_A(riid))
		return DIERR_NOINTERFACE;
	return outer ? DIERR_INVALIDPARAM : create(instance, version, riid, out);
}
#endif

/* The class factories, whose objects need Initialize before they serve: one makes DirectInput itself, the other a device. */

static HRESULT WINAPI factory_QueryInterface(IClassFactory *iface, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_guid(riid, &IID_IUnknown) || same_guid(riid, &IID_IClassFactory)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef(IClassFactory *iface) { return 2; }
static ULONG WINAPI factory_Release(IClassFactory *iface) { return 1; }

static IClassFactory device_factory;

static HRESULT WINAPI factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (iface == &device_factory)
		return device_unbegun(riid, out);
	directinput *object = directinput_new();
	if (!object)
		return E_OUTOFMEMORY;
	const HRESULT result = di_QueryInterface(&object->IDirectInput8W_iface, riid, out);
	di_Release(&object->IDirectInput8W_iface);
	return result;
}

static HRESULT WINAPI factory_LockServer(IClassFactory *iface, BOOL lock)
{
	if (lock)
		InterlockedIncrement(&locks);
	else
		InterlockedDecrement(&locks);
	return S_OK;
}

static const IClassFactoryVtbl factory_vtbl = {factory_QueryInterface, factory_AddRef, factory_Release, factory_CreateInstance,
	factory_LockServer};
static IClassFactory factory = {&factory_vtbl}, device_factory = {&factory_vtbl};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
#ifdef OLDER
	const GUID *const input = &CLSID_DirectInput, *const input_device = &CLSID_DirectInputDevice;
#else
	const GUID *const input = &CLSID_DirectInput8, *const input_device = &CLSID_DirectInputDevice8;
#endif
	if (same_guid(clsid, input))
		return factory_QueryInterface(&factory, riid, out);
	return same_guid(clsid, input_device) ? factory_QueryInterface(&device_factory, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return locks ? S_FALSE : S_OK; }

/* The runtime registers the class itself (registry.cpp); there is nothing to write. */
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		InitializeCriticalSection(&di_lock);
		DisableThreadLibraryCalls(instance);
	}
	return TRUE;
}
