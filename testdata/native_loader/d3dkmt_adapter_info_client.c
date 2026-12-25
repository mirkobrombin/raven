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
	struct adapter_information {
		UINT adapter;
		LUID luid;
		ULONG sources;
		BOOL precise;
	};
	struct {
		ULONG count;
		struct adapter_information list[16];
	} all = {0};
	struct {
		ULONG count;
		struct adapter_information *list;
	} asked = {0, NULL};
	typedef LONG (WINAPI *list_function)(void *);
	list_function enumerate = (list_function)GetProcAddress(gdi, "D3DKMTEnumAdapters");
	list_function enumerate2 = (list_function)GetProcAddress(gdi, "D3DKMTEnumAdapters2");
	version = 0;
	if (!enumerate || enumerate(&all) || !all.count || !all.list[0].adapter || ask(all.list[0].adapter, DRIVER_VERSION, &version, sizeof version) || version < 2000)
		return 9;
	if (!enumerate2 || enumerate2(&asked) || asked.count != all.count)
		return 10;
	asked.list = all.list + 8;
	if (enumerate2(&asked) || all.list[8].luid.LowPart != all.list[0].luid.LowPart || all.list[8].luid.HighPart != all.list[0].luid.HighPart)
		return 11;
	if (close(&all.list[0].adapter) || close(&all.list[8].adapter))
		return 12;
	return 0;
}
