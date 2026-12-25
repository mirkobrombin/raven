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
