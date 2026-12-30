#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* A drawing program that reads a pen through wintab32.dll: it opens a context like the ones of its kind do, with y pointing down, takes the
 * packet of each message, and at last empties the queue it left packets in. */

#define WT_PACKET 0x7ff0
#define WT_PROXIMITY 0x7ff5
enum { PACKET_CONTEXT = 1, STATUS = 2, CHANGED = 8, SERIAL = 0x10, CURSOR = 0x20, BUTTONS = 0x40, X = 0x80, Y = 0x100, PRESSURE = 0x400, ORIENTATION = 0x1000 };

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

static void open_contexts(void)
{
	about.options |= 4;
	about.items = PACKET_CONTEXT | STATUS | CHANGED | SERIAL | CURSOR | BUTTONS | X | Y | PRESSURE | ORIENTATION;
	about.mode = 0;
	about.out_extent[1] = -about.out_extent[1];
	second = about;
	drawing = open_context(window, &about, TRUE);
	check(drawing != NULL && (about.status & 4), 20);
	/* A context on top that is off takes nothing from the one below. */
	covering = open_context(window, &second, FALSE);
	check(covering != NULL && covering != drawing && (second.status & 5) == 5, 21);
	check(get_context(drawing, &second) && second.items == about.items && !(second.status & 7), 22);
	check(!open_context(NULL, &about, TRUE), 23);
}

static void finish(void)
{
	UINT oldest = 0, newest = 0;
	check(queue_ends(drawing, &oldest, &newest) && oldest == 3 && newest == 6, 40);
	check(peek_packets(drawing, 16, rest) == 4 && rest[0].serial == 3 && rest[3].serial == 6, 41);
	check(take_packets(drawing, 2, rest) == 2 && rest[0].pressure == 4999 && rest[1].serial == 4 && (rest[1].changed & X), 42);
	check(read_packet(drawing, 6, &packet) && (packet.status & 1) && !packet.buttons && !packet.pressure && (packet.changed & BUTTONS), 43);
	check(!read_packet(drawing, 5, &packet) && !take_packets(drawing, 16, rest) && !queue_ends(drawing, &oldest, &newest), 44);
	check(!take_packets(covering, 16, rest), 45);
	check(close_context(drawing) && !close_context(drawing) && close_context(covering), 46);
}

static void hear(const MSG *message)
{
	RECT place;
	if (message->message == WT_PROXIMITY) {
		check((HANDLE)message->wParam == drawing && HIWORD(message->lParam) == 1, 30);
		near_pen = LOWORD(message->lParam);
	}
	if (message->message != WT_PACKET)
		return;
	check((HANDLE)message->lParam == drawing && message->wParam == (WPARAM)++seen, 31);
	GetWindowRect(window, &place);
	if (seen == 1) {
		check(near_pen && read_packet(drawing, 1, &packet), 32);
		check(packet.context == drawing && packet.serial == 1 && packet.cursor == 1 && !packet.status && !packet.buttons && !packet.pressure, 33);
		check(packet.x == place.left + 20 && packet.y == place.top + 10, 34);
	} else if (seen == 2) {
		check(read_packet(drawing, 2, &packet) && packet.buttons == 1 && packet.pressure == 4095 && (packet.changed & PRESSURE), 35);
		check(packet.azimuth >= 257 && packet.azimuth <= 260 && packet.altitude >= 679 && packet.altitude <= 681, 36);
	} else if (seen == 6) {
		check(!near_pen, 37);
		finish();
		PostQuitMessage(0);
	}
}

int raven_entry(void)
{
	WNDCLASSW definition = {0};
	MSG message;
	if (!find_calls())
		return 1;
	definition.lpfnWndProc = DefWindowProcW;
	definition.lpszClassName = L"raven.wintab";
	RegisterClassW(&definition);
	window = CreateWindowExW(0, definition.lpszClassName, L"wintab", WS_POPUP | WS_VISIBLE, 0, 0, 64, 96, NULL, NULL, GetModuleHandleW(NULL), NULL);
	if (!window)
		return 2;
	check_tablet();
	open_contexts();
	if (failed)
		return failed;
	SetWindowTextW(window, L"wintab: ready");
	InvalidateRect(window, NULL, TRUE);
	while (GetMessageW(&message, NULL, 0, 0) > 0) {
		hear(&message);
		DispatchMessageW(&message);
	}
	return failed ? failed : seen == 6 ? 0 : 100 + seen;
}
