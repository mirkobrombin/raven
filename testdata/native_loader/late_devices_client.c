#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>

/* The setup API for a graphical program that does not import it, as when Qt's window plugin, loaded later, asks for the interface of a
   monitor by its path: the same lists of devices as for a program that does. A code that is not zero names the check that failed. */

typedef HDEVINFO (WINAPI *create_list)(const GUID *, HWND);
typedef HDEVINFO (WINAPI *get_devices)(const GUID *, PCWSTR, HWND, DWORD);
typedef BOOL (WINAPI *enumerate)(HDEVINFO, PSP_DEVINFO_DATA, const GUID *, DWORD, PSP_DEVICE_INTERFACE_DATA);
typedef BOOL (WINAPI *get_detail)(HDEVINFO, PSP_DEVICE_INTERFACE_DATA, PSP_DEVICE_INTERFACE_DETAIL_DATA_W, DWORD, PDWORD, PSP_DEVINFO_DATA);
typedef BOOL (WINAPI *open_interface)(HDEVINFO, PCWSTR, DWORD, PSP_DEVICE_INTERFACE_DATA);
typedef BOOL (WINAPI *destroy_list)(HDEVINFO);

/* The interfaces of display adapters and disks. */
static const GUID kinds[] = {{0x5b45201d, 0xf2f2, 0x4f3b, {0x85, 0xbb, 0x30, 0xff, 0x1f, 0x95, 0x35, 0x99}},
	{0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}}};

static union {
	SP_DEVICE_INTERFACE_DETAIL_DATA_W data;
	BYTE bytes[2048];
} detail;

int raven_entry(void)
{
	/* What makes the program a graphical one. */
	if (!GetDesktopWindow())
		return 1;
	const HMODULE setup = LoadLibraryW(L"setupapi.dll");
	const create_list create = (create_list)GetProcAddress(setup, "SetupDiCreateDeviceInfoList");
	const get_devices devices = (get_devices)GetProcAddress(setup, "SetupDiGetClassDevsW");
	const enumerate next = (enumerate)GetProcAddress(setup, "SetupDiEnumDeviceInterfaces");
	const get_detail describe = (get_detail)GetProcAddress(setup, "SetupDiGetDeviceInterfaceDetailW");
	const open_interface open = (open_interface)GetProcAddress(setup, "SetupDiOpenDeviceInterfaceW");
	const destroy_list destroy = (destroy_list)GetProcAddress(setup, "SetupDiDestroyDeviceInfoList");
	if (!setup || !create || !devices || !next || !describe || !open || !destroy)
		return 2;

	const HDEVINFO set = create(NULL, NULL);
	SP_DEVICE_INTERFACE_DATA found = {sizeof found}, opened = {sizeof opened};
	if (set == INVALID_HANDLE_VALUE)
		return 3;
	SetLastError(0);
	if (open(set, L"\\\\?\\DISPLAY#NOTHING#0#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}", 0, &opened) || !GetLastError())
		return 4;
	/* What the computer has of these opens by its path in a set that did not list it. */
	for (unsigned kind = 0; kind < sizeof kinds / sizeof *kinds; ++kind) {
		const HDEVINFO present = devices(&kinds[kind], NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
		if (present == INVALID_HANDLE_VALUE)
			return 5;
		for (DWORD index = 0; next(present, NULL, &kinds[kind], index, &found); ++index) {
			detail.data.cbSize = sizeof detail.data;
			if (!describe(present, &found, &detail.data, sizeof detail, NULL, NULL))
				return 6;
			if (!open(set, detail.data.DevicePath, 0, &opened) || opened.InterfaceClassGuid.Data1 != kinds[kind].Data1)
				return 7;
		}
		if (!destroy(present))
			return 8;
	}
	return destroy(set) ? 0 : 9;
}
