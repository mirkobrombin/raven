/* schtasks.exe: SCHTASKS /CREATE | /DELETE | /QUERY | /RUN | /END | /CHANGE over the task scheduler's own objects, as its help describes. The exit code
   is 0 on success and 1 otherwise. */

#define COBJMACROS
#include "tool.h"
#include <initguid.h>
#include <ole2.h>
#include <taskschd.h>

static ITaskService *scheduler;

static void __attribute__((noreturn)) fail(const WCHAR *message)
{
	complain(L"ERROR: ");
	complain(message);
	complain(L"\r\n");
	ExitProcess(1);
	__builtin_unreachable();
}

static void check(HRESULT status)
{
	WCHAR *said = NULL;
	if (SUCCEEDED(status))
		return;
	if (status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || status == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
		fail(L"The system cannot find the file specified.");
	if (!FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, (DWORD)status, 0, (WCHAR *)&said, 0, NULL))
		fail(L"The task scheduler refused the request.");
	fail(said);
}

static const WCHAR *option(const struct Arguments *arguments, const WCHAR *name)
{
	for (DWORD index = 1; index < arguments->count; ++index)
		if (switch_is(arguments->items[index], name))
			return index + 1 < arguments->count && !is_switch(arguments->items[index + 1]) ? arguments->items[index + 1] : L"";
	return NULL;
}

static VARIANT nothing(void)
{
	VARIANT none;
	VariantInit(&none);
	return none;
}

static VARIANT text_value(const WCHAR *text)
{
	VARIANT made = nothing();
	if (text) {
		made.vt = VT_BSTR;
		made.bstrVal = SysAllocString(text);
	}
	return made;
}

/* The folder of a task's name and the rest of it; folders on the way are made when the task is. */
static ITaskFolder *folder_of(const WCHAR *name, const WCHAR **task, BOOL make)
{
	ITaskFolder *root = NULL, *found = NULL;
	DWORD slash = length(name);
	while (slash && name[slash - 1] != L'\\')
		--slash;
	*task = name + slash;
	WCHAR *const path = slash > 1 ? duplicate(name, slash - 1) : copy_of(L"\\");
	const BSTR whole = SysAllocString(path);
	HRESULT status = ITaskService_GetFolder(scheduler, whole, &found);
	if (FAILED(status) && make && SUCCEEDED(ITaskService_GetFolder(scheduler, SysAllocString(L"\\"), &root)))
		status = ITaskFolder_CreateFolder(root, SysAllocString(*path == L'\\' ? path + 1 : path), nothing(), &found);
	check(status);
	return found;
}

static IRegisteredTask *task_of(const WCHAR *name)
{
	const WCHAR *task;
	IRegisteredTask *found = NULL;
	if (!name || !*name)
		fail(L"Invalid syntax. Mandatory option 'tn' is missing.\r\nType \"SCHTASKS /?\" for usage.");
	ITaskFolder *const folder = folder_of(name, &task, FALSE);
	check(ITaskFolder_GetTask(folder, SysAllocString(task), &found));
	return found;
}

/* ---- making ---- */

static void put_two(struct Text *text, DWORD value)
{
	text_char(text, (WCHAR)(L'0' + value / 10 % 10));
	text_char(text, (WCHAR)(L'0' + value % 10));
}

/* "2024-05-31T14:30:00" from the options, today and now when they do not say. */
static BSTR start_of(const WCHAR *time, const WCHAR *date)
{
	SYSTEMTIME now;
	ULONGLONG parts[3];
	struct Text text = {0};
	GetLocalTime(&now);
	now.wSecond = 0;
	if (date && *date) {
		int part = 0;
		parts[0] = parts[1] = parts[2] = 0;
		for (; *date && part < 3; ++date)
			if (digit(*date))
				parts[part] = parts[part] * 10 + (ULONGLONG)(*date - L'0');
			else
				++part;
		/* Month first, or the day where the user's language has it so. */
		WCHAR order[4] = L"0";
		GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_IDATE, order, 4);
		now.wDay = (WORD)parts[order[0] == L'0' ? 1 : order[0] == L'1' ? 0 : 2];
		now.wMonth = (WORD)parts[order[0] == L'0' ? 0 : 1];
		now.wYear = (WORD)parts[order[0] == L'2' ? 0 : 2];
	}
	if (time && digit(time[0]) && digit(time[1]) && time[2] == L':' && digit(time[3]) && digit(time[4])) {
		now.wHour = (WORD)((time[0] - L'0') * 10 + time[1] - L'0');
		now.wMinute = (WORD)((time[3] - L'0') * 10 + time[4] - L'0');
	}
	put_number(&text, now.wYear, FALSE);
	text_char(&text, L'-');
	put_two(&text, now.wMonth);
	text_char(&text, L'-');
	put_two(&text, now.wDay);
	text_char(&text, L'T');
	put_two(&text, now.wHour);
	text_char(&text, L':');
	put_two(&text, now.wMinute);
	text_put(&text, L":00");
	return SysAllocString(text.data);
}

static short days_of(const WCHAR *given)
{
	static const WCHAR *const names[] = {L"SUN", L"MON", L"TUE", L"WED", L"THU", L"FRI", L"SAT"};
	SYSTEMTIME now;
	short days = 0;
	GetLocalTime(&now);
	if (!given || !*given)
		return (short)(1 << now.wDayOfWeek);
	if (*given == L'*')
		return 0x7f;
	for (; *given; ++given)
		for (int index = 0; index < 7; ++index)
			if (starts(given, names[index]))
				days |= (short)(1 << index);
	return days ? days : (short)(1 << now.wDayOfWeek);
}
