/* What a program learns of the display adapter through D3DKMTQueryAdapterInfo: the WDDM version of its driver, that it renders and
   displays, and that no driver update is under way. A type it does not serve, a wrong size and an unknown adapter are refused.
   Returns 0, or the number of the check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct open_adapter {
	LUID luid;
	UINT adapter;
};

struct query_adapter {
	UINT adapter;
	UINT type;
	void *data;
	UINT size;
};

typedef LONG (WINAPI *open_function)(struct open_adapter *);
typedef LONG (WINAPI *query_function)(struct query_adapter *);
typedef LONG (WINAPI *close_function)(UINT *);

enum { CHECK_DRIVER_UPDATE_STATUS = 11, DRIVER_VERSION = 13, ADAPTER_TYPE = 15, ADAPTER_GUID = 4 };

static query_function query;

static LONG ask(UINT adapter, UINT type, void *data, UINT size)
{
	struct query_adapter request = {adapter, type, data, size};
	return query(&request);
}

int raven_entry(void)
{
	HMODULE gdi = LoadLibraryW(L"gdi32.dll");
	open_function open = (open_function)GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid");
	close_function close = (close_function)GetProcAddress(gdi, "D3DKMTCloseAdapter");
	query = (query_function)GetProcAddress(gdi, "D3DKMTQueryAdapterInfo");
	struct open_adapter opened = {{0x52415645, 0}, 0};
	if (!open || !close || !query || open(&opened) || !opened.adapter)
		return 1;
	UINT version = 0;
	if (ask(opened.adapter, DRIVER_VERSION, &version, sizeof version) || version < 2000)
		return 2;
	UINT type = 0;
	if (ask(opened.adapter, ADAPTER_TYPE, &type, sizeof type) || (type & 3) != 3 || (type & 4))
		return 3;
	BOOL updating = TRUE;
	if (ask(opened.adapter, CHECK_DRIVER_UPDATE_STATUS, &updating, sizeof updating) || updating)
		return 4;
	BYTE wide[8] = {0};
	if (!ask(opened.adapter, DRIVER_VERSION, wide, sizeof wide) || !ask(opened.adapter, DRIVER_VERSION, NULL, sizeof version))
		return 5;
	if (!ask(0x7fffffc0, DRIVER_VERSION, &version, sizeof version))
		return 6;
	GUID guid;
	if (!ask(opened.adapter, ADAPTER_GUID, &guid, sizeof guid))
		return 7;
	if (close(&opened.adapter))
		return 8;
	return 0;
}
