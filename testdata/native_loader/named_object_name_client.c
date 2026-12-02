#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef LONG (WINAPI *query_object)(HANDLE, ULONG, void *, ULONG, ULONG *);

struct counted_text {
	USHORT length, maximum;
	WCHAR *buffer;
};

static query_object query;
static WCHAR session_directory[64];

/* Whether the handle's name in the object manager is the directory followed by the name. */
static BOOL named(HANDLE handle, const WCHAR *directory, const WCHAR *name)
{
	ULONG_PTR record[128];
	ULONG used = 0;
	if (query(handle, 1, record, sizeof(record), &used))
		return FALSE;
	const struct counted_text *text = (const struct counted_text *)record;
	WCHAR expected[160];
	lstrcatW(lstrcpyW(expected, directory), name);
	const int length = lstrlenW(expected);
	if (text->length != length * 2 || !text->buffer)
		return FALSE;
	for (int index = 0; index < length; ++index)
		if (text->buffer[index] != expected[index])
			return FALSE;
	return TRUE;
}

int raven_entry(void)
{
	query = (query_object)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject");
	DWORD session = 0;
	if (!query || !ProcessIdToSessionId(GetCurrentProcessId(), &session))
		return 1;
	WCHAR digits[12], *digit = digits + 11;
	*digit = 0;
	do
		*--digit = (WCHAR)(L'0' + session % 10);
	while (session /= 10);
	lstrcatW(lstrcatW(lstrcpyW(session_directory, L"\\Sessions\\"), digit), L"\\BaseNamedObjects\\");

	WCHAR event_name[] = L"RavenNamedEvent-00000000", mutex_name[] = L"Local\\RavenNamedMutex-00000000";
	WCHAR semaphore_name[] = L"Global\\RavenNamedSemaphore-00000000";
	DWORD pid = GetCurrentProcessId();
	for (unsigned index = 0; index < 8; ++index, pid >>= 4) {
		const WCHAR hex = L"0123456789abcdef"[pid & 15];
		event_name[ARRAYSIZE(event_name) - 2 - index] = hex;
		mutex_name[ARRAYSIZE(mutex_name) - 2 - index] = hex;
		semaphore_name[ARRAYSIZE(semaphore_name) - 2 - index] = hex;
	}

	HANDLE event = CreateEventW(NULL, TRUE, FALSE, event_name), copy = NULL;
	if (!event || !named(event, session_directory, event_name))
		return 2;
	if (!DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS) ||
		!named(copy, session_directory, event_name))
		return 3;
	HANDLE mutex = CreateMutexW(NULL, FALSE, mutex_name);
	if (!mutex || !named(mutex, session_directory, mutex_name + 6))
		return 4;
	HANDLE semaphore = CreateSemaphoreW(NULL, 0, 1, semaphore_name);
	if (!semaphore || !named(semaphore, L"\\BaseNamedObjects\\", semaphore_name + 7))
		return 5;

	/* A name without a namespace is one in the session's: Local\ opens the same event. */
	WCHAR local[64];
	lstrcatW(lstrcpyW(local, L"Local\\"), event_name);
	HANDLE alias = OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, local);
	if (!alias || !SetEvent(alias) || WaitForSingleObject(event, 0) != WAIT_OBJECT_0)
		return 6;

	HANDLE unnamed = CreateEventW(NULL, TRUE, FALSE, NULL);
	ULONG_PTR record[16];
	if (!unnamed || query(unnamed, 1, record, sizeof(record), NULL) || ((const struct counted_text *)record)->length)
		return 7;
	CloseHandle(unnamed);

	WCHAR section_name[] = L"Local\\RavenNamedSection-00000000";
	for (unsigned index = 0; index < 8; ++index)
		section_name[ARRAYSIZE(section_name) - 2 - index] = event_name[ARRAYSIZE(event_name) - 2 - index];
	HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 4096, section_name);
	if (!section || !named(section, session_directory, section_name + 6))
		return 8;
	HANDLE opened = OpenFileMappingW(FILE_MAP_READ, FALSE, section_name + 6);
	if (!opened || !named(opened, session_directory, section_name + 6))
		return 9;
	CloseHandle(opened);
	CloseHandle(section);
	CloseHandle(alias);
	CloseHandle(semaphore);
	CloseHandle(mutex);
	CloseHandle(copy);
	CloseHandle(event);
	return 0;
}
