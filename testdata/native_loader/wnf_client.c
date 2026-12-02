// The Windows Notification Facility as a process sees it alone: a state nobody published reads as empty, what the process publishes
// reads back with a new change stamp, a buffer too small is told the size, and a subscription is taken and given back. The exit
// code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef LONG (NTAPI *query_function)(const ULONGLONG *, const void *, const void *, ULONG *, void *, ULONG *);
typedef LONG (NTAPI *update_function)(const ULONGLONG *, const void *, ULONG, const void *, const void *, ULONG, LONG);
typedef LONG (NTAPI *subscribe_function)(void **, ULONGLONG, ULONG, void *, void *, const void *, ULONG, ULONG);
typedef LONG (NTAPI *unsubscribe_function)(void *);

static LONG calls;

static LONG NTAPI on_change(ULONGLONG name, ULONG stamp, const void *type, void *context, const void *buffer, ULONG length)
{
	InterlockedIncrement(&calls);
	return 0;
}

static void *native(const char *name) { return (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name); }

int raven_entry(void)
{
	query_function query = native("NtQueryWnfStateData");
	update_function update = native("NtUpdateWnfStateData");
	subscribe_function subscribe = native("RtlSubscribeWnfStateChangeNotification");
	unsubscribe_function unsubscribe = native("RtlUnsubscribeWnfStateChangeNotification");
	if (!query || !update || !subscribe || !unsubscribe)
		return 1;
	const ULONGLONG state = 0x0d83063ea3be5075ULL;
	ULONG stamp = 7, size = sizeof(ULONGLONG);
	ULONGLONG data = 0;
	if (query(&state, NULL, NULL, &stamp, &data, &size) || stamp || size)
		return 2;
	if (update(&state, "abc", 3, NULL, NULL, 0, FALSE))
		return 3;
	char text[8] = {0};
	size = sizeof text;
	if (query(&state, NULL, NULL, &stamp, text, &size) || stamp != 1 || size != 3 || lstrcmpA(text, "abc"))
		return 4;
	size = 2;
	if (query(&state, NULL, NULL, &stamp, text, &size) != (LONG)0xc0000023 || size != 3)
		return 5;
	// A publication that expects another change stamp is refused.
	size = sizeof text;
	if (update(&state, "xyz", 3, NULL, NULL, 5, TRUE) >= 0 || query(&state, NULL, NULL, &stamp, text, &size) || stamp != 1 ||
		lstrcmpA(text, "abc"))
		return 6;
	void *subscription = NULL;
	if (subscribe(&subscription, state, 1, on_change, NULL, NULL, 0, 0) || !subscription)
		return 7;
	if (unsubscribe(subscription))
		return 8;
	return 0;
}
