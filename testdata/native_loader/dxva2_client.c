#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>

/* The device manager players share a Direct3D 9 device through, with a device that only counts, and the monitors behind the displays. The exit
 * code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

struct device {
	IDirect3DDevice9 face;
	LONG references;
	int asked;
};

static HRESULT STDMETHODCALLTYPE query(IDirect3DDevice9 *device, REFIID id, void **out)
{
	++((struct device *)device)->asked;
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE add(IDirect3DDevice9 *device) { return InterlockedIncrement(&((struct device *)device)->references); }
static ULONG STDMETHODCALLTYPE release(IDirect3DDevice9 *device) { return InterlockedDecrement(&((struct device *)device)->references); }

static IDirect3DDeviceManager9 *manager;
static HANDLE first, second;
static HRESULT refused, waited;

static DWORD WINAPI other_part(void *started)
{
	IDirect3DDevice9 *device;

	refused = IDirect3DDeviceManager9_LockDevice(manager, second, &device, FALSE);
	SetEvent(started);
	waited = IDirect3DDeviceManager9_LockDevice(manager, second, &device, TRUE);
	if (waited == S_OK) {
		IDirect3DDevice9_Release(device);
		IDirect3DDeviceManager9_UnlockDevice(manager, second, FALSE);
	}
	return 0;
}

static int check_manager(void)
{
	static const GUID service = {0xfc51a551, 0xd5e7, 0x11d9, {0xaf, 0x55, 0x00, 0x05, 0x4e, 0x43, 0xff, 0x02}};
	static IDirect3DDevice9Vtbl methods;
	struct device one = {{&methods}, 1}, two = {{&methods}, 1};
	const HANDLE started = CreateEventW(NULL, FALSE, FALSE, NULL);
	IDirect3DDevice9 *device;
	HANDLE thread;
	void *made;
	UINT token = 0;

	methods.QueryInterface = query;
	methods.AddRef = add;
	methods.Release = release;
	CHECK(DXVA2CreateDirect3DDeviceManager9(&token, &manager) == S_OK && token);
	CHECK(IDirect3DDeviceManager9_OpenDeviceHandle(manager, &first) == DXVA2_E_NOT_INITIALIZED);
	CHECK(IDirect3DDeviceManager9_ResetDevice(manager, &one.face, token + 1) == E_INVALIDARG);
	CHECK(IDirect3DDeviceManager9_ResetDevice(manager, &one.face, token) == S_OK);
	CHECK(IDirect3DDeviceManager9_OpenDeviceHandle(manager, &first) == S_OK && IDirect3DDeviceManager9_OpenDeviceHandle(manager, &second) == S_OK);
	CHECK(IDirect3DDeviceManager9_TestDevice(manager, first) == S_OK && IDirect3DDeviceManager9_TestDevice(manager, NULL) == E_HANDLE);
	/* A device that decodes nothing says so. */
	CHECK(IDirect3DDeviceManager9_GetVideoService(manager, first, &service, &made) == E_NOINTERFACE && !made && one.asked == 1);
	CHECK(IDirect3DDeviceManager9_LockDevice(manager, first, &device, TRUE) == S_OK && device == &one.face);
	IDirect3DDevice9_Release(device);
	thread = CreateThread(NULL, 0, other_part, started, 0, NULL);
	WaitForSingleObject(started, INFINITE);
	CHECK(refused == DXVA2_E_VIDEO_DEVICE_LOCKED && WaitForSingleObject(thread, 100) == WAIT_TIMEOUT);
	CHECK(IDirect3DDeviceManager9_UnlockDevice(manager, first, FALSE) == S_OK);
	CHECK(WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0 && waited == S_OK);
	CHECK(IDirect3DDeviceManager9_UnlockDevice(manager, first, FALSE) == E_INVALIDARG);
	/* A new device makes the handles of the old one stale, and the old one is let go. */
	CHECK(IDirect3DDeviceManager9_ResetDevice(manager, &two.face, token) == S_OK && one.references == 1);
	CHECK(IDirect3DDeviceManager9_LockDevice(manager, first, &device, TRUE) == DXVA2_E_NEW_VIDEO_DEVICE && !device);
	CHECK(IDirect3DDeviceManager9_CloseDeviceHandle(manager, first) == S_OK && IDirect3DDeviceManager9_CloseDeviceHandle(manager, first) == E_HANDLE);
	CHECK(!IDirect3DDeviceManager9_Release(manager) && two.references == 1);
	return 0;
}

static int check_monitors(void)
{
	const HMONITOR display = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
	PHYSICAL_MONITOR monitor;
	DWORD count = 0, least, now, most;

	CHECK(GetNumberOfPhysicalMonitorsFromHMONITOR(display, &count) && count == 1);
	CHECK(GetPhysicalMonitorsFromHMONITOR(display, 1, &monitor) && monitor.hPhysicalMonitor && monitor.szPhysicalMonitorDescription[0]);
	CHECK(!GetMonitorBrightness(monitor.hPhysicalMonitor, &least, &now, &most) && GetLastError() == 0xc0262580);
	CHECK(DestroyPhysicalMonitors(1, &monitor) && !DestroyPhysicalMonitor(monitor.hPhysicalMonitor));
	CHECK(!GetNumberOfPhysicalMonitorsFromHMONITOR((HMONITOR)0x1234, &count) && !count && GetLastError() == ERROR_INVALID_MONITOR_HANDLE);
	/* What is off the screen is on no monitor. */
	CHECK(!MonitorFromPoint((POINT){-50, -50}, MONITOR_DEFAULTTONULL) && MonitorFromPoint((POINT){-50, -50}, MONITOR_DEFAULTTONEAREST) == display);
	CHECK(MonitorFromPoint((POINT){5, 5}, MONITOR_DEFAULTTONULL) == display && !MonitorFromRect(&(RECT){-20, -20, -10, -10}, MONITOR_DEFAULTTONULL));
	return 0;
}

int raven_entry(void)
{
	const int line = check_manager();

	return line ? line : check_monitors();
}
