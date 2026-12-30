#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* A drawing program that reads a pen through wintab32.dll: it opens a context like the ones of its kind do, with y pointing down, takes the
 * packet of each message, and at last empties the queue it left packets in. */

#define WT_PACKET 0x7ff0
#define WT_PROXIMITY 0x7ff5
enum { CONTEXT = 1, STATUS = 2, CHANGED = 8, SERIAL = 0x10, CURSOR = 0x20, BUTTONS = 0x40, X = 0x80, Y = 0x100, PRESSURE = 0x400, ORIENTATION = 0x1000 };

struct context {
	char name[40];
	UINT options, status, locks, base, device, rate, items, mode, moves;
	DWORD down, up;
	LONG in_origin[3], in_extent[3], out_origin[3], out_extent[3];
	DWORD sensitivity[3];
	int system[5];
	DWORD system_sensitivity[2];
};
struct packet {
	HANDLE context;
	UINT status, changed, serial, cursor;
	DWORD buttons;
	LONG x, y;
	UINT pressure;
	int azimuth, altitude, twist;
};
struct axis {
	LONG least, most;
	UINT unit;
	DWORD resolution;
};

static UINT(WINAPI *info)(UINT, UINT, void *);
static UINT(WINAPI *info_wide)(UINT, UINT, void *);
static HANDLE(WINAPI *open_context)(HWND, struct context *, BOOL);
static BOOL(WINAPI *close_context)(HANDLE);
static BOOL(WINAPI *get_context)(HANDLE, struct context *);
static BOOL(WINAPI *read_packet)(HANDLE, UINT, void *);
static int(WINAPI *take_packets)(HANDLE, int, void *);
static int(WINAPI *peek_packets)(HANDLE, int, void *);
static BOOL(WINAPI *queue_ends)(HANDLE, UINT *, UINT *);

static int failed, seen, near_pen;
static HANDLE drawing, covering;
static HWND window;
static struct context about, second;
static struct packet packet, rest[16];
static WCHAR name[128];

static void check(int value, int code)
{
	if (!value && !failed)
		failed = code;
}

static int find_calls(void)
{
	const HMODULE library = LoadLibraryW(L"wintab32.dll");
	if (!library)
		return 0;
	info = (void *)GetProcAddress(library, "WTInfoA");
	info_wide = (void *)GetProcAddress(library, (const char *)1020);
	open_context = (void *)GetProcAddress(library, "WTOpenA");
	close_context = (void *)GetProcAddress(library, "WTClose");
	get_context = (void *)GetProcAddress(library, "WTGetA");
	read_packet = (void *)GetProcAddress(library, "WTPacket");
	take_packets = (void *)GetProcAddress(library, "WTPacketsGet");
	peek_packets = (void *)GetProcAddress(library, "WTPacketsPeek");
	queue_ends = (void *)GetProcAddress(library, "WTQueuePacketsEx");
	return info && info_wide && open_context && close_context && get_context && read_packet && take_packets && peek_packets && queue_ends;
}

static void check_tablet(void)
{
	struct axis axis;
	UINT value = 0;
	check(info(0, 0, NULL) > 0, 10);
	check(info(1, 4, &value) == 4 && value == 1, 11);
	check(info(1, 5, &value) == 4 && value == 3, 12);
	check(info_wide(100, 1, name) == 26 && name[0] == 'S' && name[11] == 't', 13);
	check(info(100, 15, &axis) == sizeof(axis) && axis.least == 0 && axis.most == 8191, 14);
	check(info(100, 12, &axis) == sizeof(axis) && axis.most == GetSystemMetrics(SM_CXVIRTUALSCREEN) * 32 - 1, 15);
	check(info(202, 20, &value) == 4 && value == 0x80a, 16);
	check(!info(101, 1, name) && !info(203, 2, &value), 17);
	check(info(4, 0, &about) == sizeof(about) && sizeof(about) == 172 && (about.options & 1), 18);
	check(about.out_extent[0] == GetSystemMetrics(SM_CXVIRTUALSCREEN) && about.in_extent[1] == about.out_extent[1] * 32, 19);
}
