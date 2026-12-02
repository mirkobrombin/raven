#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* A counted string, as UNICODE_STRING lays it out. */
typedef struct {
	USHORT length, capacity;
	WCHAR *text;
} counted;

int raven_entry(void)
{
	HMODULE threads = LoadLibraryW(L"api-ms-win-core-processthreads-l1-1-0.dll");
	HMODULE loader = LoadLibraryW(L"api-ms-win-core-libraryloader-l1-2-0.dll");
	if (!threads || !loader)
		return 1;

	BOOL (WINAPI *open_process_token)(HANDLE, DWORD, HANDLE *) = (void *)GetProcAddress(threads, "OpenProcessToken");
	BOOL (WINAPI *open_thread_token)(HANDLE, DWORD, BOOL, HANDLE *) = (void *)GetProcAddress(threads, "OpenThreadToken");
	int (WINAPI *load_ansi)(HINSTANCE, UINT, char *, int) = (void *)GetProcAddress(loader, "LoadStringA");
	int (WINAPI *load_wide)(HINSTANCE, UINT, WCHAR *, int) = (void *)GetProcAddress(loader, "LoadStringW");
	if (!open_process_token || !open_thread_token || !load_ansi || !load_wide)
		return 16 + !open_process_token + 2 * !open_thread_token + 4 * !load_ansi + 8 * !load_wide;

	HANDLE token = NULL;
	if (!open_process_token(GetCurrentProcess(), TOKEN_QUERY, &token) || !token || !CloseHandle(token))
		return 2;
	token = NULL;
	if (open_thread_token(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) || GetLastError() != ERROR_NO_TOKEN || token)
		return 3;

	HINSTANCE instance = GetModuleHandleW(NULL);
	char text[8];
	WCHAR wide[8];
	if (load_ansi(instance, 2, text, ARRAYSIZE(text)) != 4 || lstrcmpA(text, "tail"))
		return 4;
	if (load_wide(instance, 2, wide, ARRAYSIZE(wide)) != 4 || lstrcmpW(wide, L"tail"))
		return 5;
	if (load_ansi(instance, 1234, text, ARRAYSIZE(text)) || load_wide(instance, 1234, wide, ARRAYSIZE(wide)))
		return 6;

	HMODULE base = LoadLibraryW(L"kernelbase.dll");
	HMODULE sync = LoadLibraryW(L"api-ms-win-core-synch-l1-2-0.dll");
	if (!base || base == GetModuleHandleW(L"kernel32.dll") || sync != base)
		return 7;
	BOOL (WINAPI *wait_on_address)(volatile void *, void *, SIZE_T, DWORD) =
		(void *)GetProcAddress(sync, "WaitOnAddress");
	if (!wait_on_address)
		return 8;
	volatile LONG address = 1;
	LONG compare = 0;
	if (!wait_on_address(&address, &compare, sizeof address, 0))
		return 9;
	compare = 1;
	if (wait_on_address(&address, &compare, sizeof address, 0) || GetLastError() != ERROR_TIMEOUT)
		return 10;

	HMODULE query_contract = LoadLibraryW(L"api-ms-win-core-apiquery-l2-1-0.dll");
	BOOL (WINAPI *available)(const char *) = query_contract ? (void *)GetProcAddress(query_contract, "IsApiSetImplemented") : NULL;
	if (!available)
		return 11;
	if (!available("api-ms-win-core-apiquery-l2-1-0") || !available("API-MS-WIN-CORE-SYNCH-L1-2-0") ||
		!available("api-ms-win-core-console-l1-1-0"))
		return 12;
	if (available("api-ms-win-core-synch-l1-2-0.dll") || available("api-ms-win-core-synch-l1-2-9") ||
		available("kernel32.dll") || available("api-ms-win-core-raven-absent-l1-1-0") || available(""))
		return 13;
	// The presence of a contract, as ntdll answers it through the first query contract.
	HMODULE presence_contract = LoadLibraryW(L"api-ms-win-core-apiquery-l1-1-0.dll");
	LONG (WINAPI *presence)(const counted *, BOOLEAN *) = presence_contract ? (void *)GetProcAddress(presence_contract, "ApiSetQueryApiSetPresence") : NULL;
	WCHAR known[] = L"api-ms-win-core-apiquery-l2-1-0", absent[] = L"api-ms-win-core-raven-absent-l1-1-0";
	const counted known_name = {sizeof known - 2, sizeof known, known}, absent_name = {sizeof absent - 2, sizeof absent, absent};
	BOOLEAN present = FALSE, missing = TRUE;
	if (!presence || presence(&known_name, &present) || !present || presence(&absent_name, &missing) || missing)
		return 14;
	// Feature staging: no feature changes state here, so each is in its default state and a subscription is never called.
	HMODULE staging = LoadLibraryW(L"api-ms-win-core-featurestaging-l1-1-0.dll");
	int (WINAPI *feature_state)(UINT32, int) = staging ? (void *)GetProcAddress(staging, "GetFeatureEnabledState") : NULL;
	void (WINAPI *record_usage)(UINT32, UINT32, UINT32, const char *) = staging ? (void *)GetProcAddress(staging, "RecordFeatureUsage") : NULL;
	void (WINAPI *subscribe)(void **, void *, void *) = staging ? (void *)GetProcAddress(staging, "SubscribeFeatureStateChangeNotification") : NULL;
	void (WINAPI *unsubscribe)(void *) = staging ? (void *)GetProcAddress(staging, "UnsubscribeFeatureStateChangeNotification") : NULL;
	if (!feature_state || !record_usage || !subscribe || !unsubscribe || feature_state(12345, 0) != 0)
		return 15;
	void *subscription = NULL;
	record_usage(12345, 0, 1, "raven");
	subscribe(&subscription, (void *)feature_state, NULL);
	if (!subscription)
		return 15;
	unsubscribe(subscription);
	// Developer mode is off until the AppModelUnlock policy turns it on.
	HMODULE unlock = LoadLibraryW(L"api-ms-win-appmodel-unlock-l1-1-0.dll");
	HRESULT (WINAPI *developer_mode)(BOOL *) = unlock ? (void *)GetProcAddress(unlock, "IsDeveloperModeEnabled") : NULL;
	BOOL enabled = TRUE;
	if (!developer_mode || developer_mode(&enabled) != S_OK || enabled)
		return 16;
	// The user interface contracts of the Windows Runtime core are hosted by user32, the pointer and DPI functions among them.
	HMODULE pointer = LoadLibraryW(L"api-ms-win-rtcore-ntuser-wmpointer-l1-1-0.dll");
	HMODULE dpi = LoadLibraryW(L"ext-ms-win-rtcore-ntuser-dpi-l1-2-0.dll");
	HMODULE user = LoadLibraryW(L"user32.dll");
	if (!pointer || !dpi || !user || GetProcAddress(pointer, "GetPointerInfo") != GetProcAddress(user, "GetPointerInfo"))
		return 17;
	UINT (WINAPI *system_dpi)(void) = (void *)GetProcAddress(dpi, "GetDpiForSystem");
	if (!system_dpi || system_dpi() < 96 || (void *)system_dpi != (void *)GetProcAddress(user, "GetDpiForSystem"))
		return 18;
	// A power setting subscription with a callback is taken and given back through the power setting contract.
	HMODULE power = LoadLibraryW(L"api-ms-win-power-setting-l1-1-0.dll");
	DWORD (WINAPI *subscribe_power)(const GUID *, DWORD, HANDLE, void **) = power ? (void *)GetProcAddress(power, "PowerSettingRegisterNotification") : NULL;
	DWORD (WINAPI *unsubscribe_power)(void *) = power ? (void *)GetProcAddress(power, "PowerSettingUnregisterNotification") : NULL;
	static const GUID display_state = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};
	struct { void *callback, *context; } recipient = {(void *)feature_state, NULL};
	void *registration = NULL;
	if (!subscribe_power || !unsubscribe_power || subscribe_power(&display_state, 2, &recipient, &registration) || !registration ||
		unsubscribe_power(registration) || subscribe_power(&display_state, 2, &recipient, NULL) != ERROR_INVALID_PARAMETER)
		return 19;
	// The private user contract hands out the window manager exports the input frameworks import by number only.
	HMODULE user_private = LoadLibraryW(L"api-ms-win-rtcore-ntuser-private-l1-1-10.dll");
	void (WINAPI *input_thread)(DWORD) = user_private ? (void *)GetProcAddress(user_private, MAKEINTRESOURCEA(2546)) : NULL;
	if (!input_thread || !GetProcAddress(user_private, MAKEINTRESOURCEA(2503)) || !GetProcAddress(user_private, MAKEINTRESOURCEA(2505)))
		return 20;
	input_thread(1);
	// One more is looked up in user32 itself by number.
	if (!GetProcAddress(GetModuleHandleW(L"user32.dll"), MAKEINTRESOURCEA(2561)))
		return 21;
	// Windowing and input convert a point between two DPI awareness contexts by number, in place; every context here sees 96 DPI.
	BOOL (WINAPI *convert_point)(POINT *, HANDLE, HANDLE) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), MAKEINTRESOURCEA(2557));
	POINT point = {123, -45};
	if (!convert_point || !convert_point(&point, (HANDLE)(LONG_PTR)-4, (HANDLE)(LONG_PTR)-1) || point.x != 123 || point.y != -45 ||
		convert_point(NULL, (HANDLE)(LONG_PTR)-4, (HANDLE)(LONG_PTR)-1))
		return 21;
	// A number user32 does not publish finds nothing, never an unrelated function: these are numbers Windows gives private exports.
	for (WORD number = 2575; number < 3000; number++)
		if (number != 2582 && number != 2546 && number != 2561 && number != 2574 && GetProcAddress(GetModuleHandleW(L"user32.dll"), MAKEINTRESOURCEA(number)))
			return 22;
	// Core messaging asks user32, by number, how to wake a window of its thread: by a timer, or nothing for no window.
	UINT (WINAPI *wake_kind)(HWND) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), MAKEINTRESOURCEA(2582));
	HWND (WINAPI *create_window)(DWORD, const WCHAR *, const WCHAR *, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, void *) =
		(void *)GetProcAddress(user, "CreateWindowExW");
	BOOL (WINAPI *destroy_window)(HWND) = (void *)GetProcAddress(user, "DestroyWindow");
	ATOM (WINAPI *register_class)(const WNDCLASSW *) = (void *)GetProcAddress(user, "RegisterClassW");
	WNDCLASSW wake_class = {0};
	wake_class.lpfnWndProc = (WNDPROC)GetProcAddress(user, "DefWindowProcW");
	wake_class.lpszClassName = L"RavenWakeWindow";
	HWND message_window = create_window && register_class && register_class(&wake_class) ?
		create_window(0, L"RavenWakeWindow", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL) : NULL;
	if (!wake_kind || !message_window || wake_kind(message_window) != 2)
		return 23;
	if (wake_kind(NULL) || GetLastError() != ERROR_INVALID_WINDOW_HANDLE)
		return 24;
	destroy_window(message_window);
	return 0;
}
