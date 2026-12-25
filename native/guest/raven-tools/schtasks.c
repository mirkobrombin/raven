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

static void add_trigger(ITaskDefinition *task, const struct Arguments *arguments)
{
	const WCHAR *const schedule = option(arguments, L"/SC"), *const every = option(arguments, L"/MO");
	ULONGLONG step = 1;
	ITriggerCollection *triggers;
	ITrigger *trigger;
	TASK_TRIGGER_TYPE2 kind;
	IDailyTrigger *daily;
	IWeeklyTrigger *weekly;
	IMonthlyTrigger *monthly;
	if (!schedule || !*schedule)
		fail(L"Invalid syntax. Mandatory option 'sc' is missing.\r\nType \"SCHTASKS /CREATE /?\" for usage.");
	if (every && *every && !read_number(every, &step))
		step = 1;
	const BOOL minutes = equal(schedule, L"MINUTE"), hours = equal(schedule, L"HOURLY"), once = equal(schedule, L"ONCE");
	if (minutes || hours || once)
		kind = TASK_TRIGGER_TIME;
	else if (equal(schedule, L"DAILY"))
		kind = TASK_TRIGGER_DAILY;
	else if (equal(schedule, L"WEEKLY"))
		kind = TASK_TRIGGER_WEEKLY;
	else if (equal(schedule, L"MONTHLY"))
		kind = TASK_TRIGGER_MONTHLY;
	else if (equal(schedule, L"ONLOGON"))
		kind = TASK_TRIGGER_LOGON;
	else if (equal(schedule, L"ONSTART"))
		kind = TASK_TRIGGER_BOOT;
	else if (equal(schedule, L"ONIDLE"))
		kind = TASK_TRIGGER_IDLE;
	else
		fail(L"Invalid syntax. Invalid schedule type specified.\r\nType \"SCHTASKS /CREATE /?\" for usage.");
	check(ITaskDefinition_get_Triggers(task, &triggers));
	check(ITriggerCollection_Create(triggers, kind, &trigger));
	if (kind == TASK_TRIGGER_TIME || kind == TASK_TRIGGER_DAILY || kind == TASK_TRIGGER_WEEKLY || kind == TASK_TRIGGER_MONTHLY)
		check(ITrigger_put_StartBoundary(trigger, start_of(option(arguments, L"/ST"), option(arguments, L"/SD"))));
	if (minutes || hours) {
		IRepetitionPattern *again;
		struct Text text = {0};
		text_put(&text, L"PT");
		put_number(&text, step, FALSE);
		text_char(&text, minutes ? L'M' : L'H');
		if (SUCCEEDED(ITrigger_get_Repetition(trigger, &again)) && again)
			IRepetitionPattern_put_Interval(again, SysAllocString(text.data));
	}
	if (kind == TASK_TRIGGER_DAILY && SUCCEEDED(ITrigger_QueryInterface(trigger, &IID_IDailyTrigger, (void **)&daily)))
		IDailyTrigger_put_DaysInterval(daily, (short)step);
	if (kind == TASK_TRIGGER_WEEKLY && SUCCEEDED(ITrigger_QueryInterface(trigger, &IID_IWeeklyTrigger, (void **)&weekly))) {
		IWeeklyTrigger_put_WeeksInterval(weekly, (short)step);
		IWeeklyTrigger_put_DaysOfWeek(weekly, days_of(option(arguments, L"/D")));
	}
	if (kind == TASK_TRIGGER_MONTHLY && SUCCEEDED(ITrigger_QueryInterface(trigger, &IID_IMonthlyTrigger, (void **)&monthly))) {
		ULONGLONG day = 1;
		const WCHAR *const given = option(arguments, L"/D");
		if (given && (!read_number(given, &day) || day < 1 || day > 31))
			day = 1;
		IMonthlyTrigger_put_DaysOfMonth(monthly, (LONG)(1u << (day - 1)));
		IMonthlyTrigger_put_MonthsOfYear(monthly, 0xfff);
	}
}

/* "\"C:\some program.exe\" arguments" taken apart; a path with blanks and no quotes ends where a file is. */
static void split_command(const WCHAR *line, BSTR *path, BSTR *rest)
{
	DWORD size = 0;
	if (*line == L'"') {
		while (line[size + 1] && line[size + 1] != L'"')
			++size;
		*path = SysAllocStringLen(line + 1, size);
		line += size + 1 + (line[size + 1] == L'"');
	} else {
		do {
			while (line[size] && !(size && blank(line[size])))
				++size;
			WCHAR *const part = duplicate(line, size);
			const BOOL there = GetFileAttributesW(part) != INVALID_FILE_ATTRIBUTES && !is_folder(part);
			release(part);
			if (there || !line[size])
				break;
			++size;
		} while (line[size]);
		if (!line[size] && GetFileAttributesW(line) == INVALID_FILE_ATTRIBUTES)
			for (size = 0; line[size] && !blank(line[size]); ++size)
				;
		*path = SysAllocStringLen(line, size);
		line += size;
	}
	while (blank(*line))
		++line;
	*rest = *line ? SysAllocString(line) : NULL;
}

static void create(const struct Arguments *arguments)
{
	const WCHAR *const name = option(arguments, L"/TN"), *const run = option(arguments, L"/TR"), *const file = option(arguments, L"/XML"),
		*const user = option(arguments, L"/RU"), *const password = option(arguments, L"/RP"), *const level = option(arguments, L"/RL");
	const WCHAR *task;
	const BOOL system = user && (!*user || equal(user, L"SYSTEM") || equal(user, L"NT AUTHORITY\\SYSTEM"));
	ITaskDefinition *made;
	IRegisteredTask *kept = NULL;
	IPrincipal *principal;
	struct Text text = {0};
	if (!name || !*name)
		fail(L"Invalid syntax. Mandatory option 'tn' is missing.\r\nType \"SCHTASKS /CREATE /?\" for usage.");
	ITaskFolder *const folder = folder_of(name, &task, TRUE);
	check(ITaskService_NewTask(scheduler, 0, &made));
	if (file) {
		DWORD size;
		WCHAR *const definition = read_file_text(file, &size);
		if (!definition)
			fail(L"The system cannot find the file specified.");
		check(ITaskDefinition_put_XmlText(made, SysAllocStringLen(definition, size)));
	} else {
		IActionCollection *actions;
		IAction *action;
		IExecAction *program;
		BSTR path, rest;
		if (!run || !*run)
			fail(L"Invalid syntax. Mandatory option 'tr' is missing.\r\nType \"SCHTASKS /CREATE /?\" for usage.");
		split_command(run, &path, &rest);
		check(ITaskDefinition_get_Actions(made, &actions));
		check(IActionCollection_Create(actions, TASK_ACTION_EXEC, &action));
		check(IAction_QueryInterface(action, &IID_IExecAction, (void **)&program));
		IExecAction_put_Path(program, path);
		if (rest)
			IExecAction_put_Arguments(program, rest);
		add_trigger(made, arguments);
	}
	if (level && equal(level, L"HIGHEST") && SUCCEEDED(ITaskDefinition_get_Principal(made, &principal)))
		IPrincipal_put_RunLevel(principal, TASK_RUNLEVEL_HIGHEST);
	check(ITaskFolder_RegisterTaskDefinition(folder, SysAllocString(task), made, option(arguments, L"/F") ? TASK_CREATE_OR_UPDATE : TASK_CREATE,
		text_value(system ? L"SYSTEM" : user), text_value(system ? NULL : password),
		system ? TASK_LOGON_SERVICE_ACCOUNT : password ? TASK_LOGON_PASSWORD : TASK_LOGON_INTERACTIVE_TOKEN, nothing(), &kept));
	text_put(&text, L"SUCCESS: The scheduled task \"");
	text_put(&text, name);
	text_put(&text, L"\" has successfully been created.\r\n");
	say_text(&text);
	ExitProcess(0);
}

/* ---- showing ---- */

static const WCHAR *state_of(IRegisteredTask *task)
{
	TASK_STATE state = TASK_STATE_UNKNOWN;
	IRegisteredTask_get_State(task, &state);
	return state == TASK_STATE_RUNNING ? L"Running" : state == TASK_STATE_DISABLED ? L"Disabled" : state == TASK_STATE_QUEUED ? L"Queued" : L"Ready";
}

static void next_run(IRegisteredTask *task, WCHAR *out)
{
	DATE next = 0;
	SYSTEMTIME time;
	lstrcpyW(out, L"N/A");
	if (SUCCEEDED(IRegisteredTask_get_NextRunTime(task, &next)) && next && VariantTimeToSystemTime(next, &time)) {
		GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &time, NULL, out, 40);
		lstrcatW(out, L" ");
		GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &time, NULL, out + length(out), 40);
	}
}

static void put_task(struct Text *text, IRegisteredTask *task, const WCHAR *format, BOOL bare)
{
	WCHAR next[100];
	BSTR path = NULL, name = NULL;
	IRegisteredTask_get_Path(task, &path);
	IRegisteredTask_get_Name(task, &name);
	next_run(task, next);
	if (equal(format, L"XML")) {
		BSTR whole = NULL;
		IRegisteredTask_get_Xml(task, &whole);
		text_put(text, whole);
		text_put(text, L"\r\n");
	} else if (equal(format, L"LIST")) {
		text_put(text, L"\r\nTaskName:      ");
		text_put(text, path);
		text_put(text, L"\r\nNext Run Time: ");
		text_put(text, next);
		text_put(text, L"\r\nStatus:        ");
		text_put(text, state_of(task));
		text_put(text, L"\r\n");
	} else if (equal(format, L"CSV")) {
		text_char(text, L'"');
		text_put(text, path);
		text_put(text, L"\",\"");
		text_put(text, next);
		text_put(text, L"\",\"");
		text_put(text, state_of(task));
		text_put(text, L"\"\r\n");
	} else {
		put_field(text, name, 40, TRUE);
		text_char(text, L' ');
		put_field(text, next, 22, TRUE);
		text_char(text, L' ');
		text_put(text, state_of(task));
		text_put(text, L"\r\n");
	}
	(void)bare;
}

static void put_folder(struct Text *text, ITaskFolder *folder, const WCHAR *format, BOOL bare)
{
	static const WCHAR rule[] = L"======================================== ====================== ===============\r\n";
	IRegisteredTaskCollection *tasks = NULL;
	ITaskFolderCollection *folders = NULL;
	LONG count = 0;
	BSTR path = NULL;
	if (SUCCEEDED(ITaskFolder_GetTasks(folder, TASK_ENUM_HIDDEN, &tasks)))
		IRegisteredTaskCollection_get_Count(tasks, &count);
	ITaskFolder_get_Path(folder, &path);
	if (count && !bare && equal(format, L"TABLE")) {
		text_put(text, L"\r\nFolder: ");
		text_put(text, path);
		text_put(text, L"\r\nTaskName                                 Next Run Time          Status\r\n");
		text_put(text, rule);
	}
	for (LONG index = 1; index <= count; ++index) {
		IRegisteredTask *task;
		VARIANT at = nothing();
		at.vt = VT_I4;
		at.lVal = index;
		if (SUCCEEDED(IRegisteredTaskCollection_get_Item(tasks, at, &task)))
			put_task(text, task, format, bare);
	}
	count = 0;
	if (SUCCEEDED(ITaskFolder_GetFolders(folder, 0, &folders)))
		ITaskFolderCollection_get_Count(folders, &count);
	for (LONG index = 1; index <= count; ++index) {
		ITaskFolder *inner;
		VARIANT at = nothing();
		at.vt = VT_I4;
		at.lVal = index;
		if (SUCCEEDED(ITaskFolderCollection_get_Item(folders, at, &inner)))
			put_folder(text, inner, format, bare);
	}
}

static void query(const struct Arguments *arguments)
{
	const WCHAR *const name = option(arguments, L"/TN"), *const given = option(arguments, L"/FO");
	const WCHAR *const format = option(arguments, L"/XML") ? L"XML" : given && *given ? given : L"TABLE";
	const BOOL bare = option(arguments, L"/NH") != NULL;
	struct Text text = {0};
	if (equal(format, L"CSV") && !bare)
		text_put(&text, L"\"TaskName\",\"Next Run Time\",\"Status\"\r\n");
	if (name && *name) {
		put_task(&text, task_of(name), format, bare);
	} else {
		ITaskFolder *root;
		check(ITaskService_GetFolder(scheduler, SysAllocString(L"\\"), &root));
		put_folder(&text, root, format, bare);
	}
	say_text(&text);
	ExitProcess(0);
}

/* ---- the rest ---- */

static void told(const WCHAR *before, const WCHAR *name, const WCHAR *after)
{
	struct Text text = {0};
	text_put(&text, before);
	text_put(&text, name);
	text_put(&text, after);
	say_text(&text);
	ExitProcess(0);
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	start_tool();
	read_arguments(&arguments);
	const WCHAR *const command = arguments.count ? arguments.items[0] : L"/QUERY", *const name = option(&arguments, L"/TN"), *task;
	if (switch_is(command, L"/?") || !is_switch(command)) {
		say(L"SCHTASKS /parameter [arguments]\r\n\r\nParameter List:\r\n    /Create         Creates a new scheduled task.\r\n    /Delete         Deletes the scheduled task(s).\r\n"
			L"    /Query          Displays all scheduled tasks.\r\n    /Change         Changes the properties of scheduled task.\r\n"
			L"    /Run            Runs the scheduled task on demand.\r\n    /End            Stops the currently running scheduled task.\r\n");
		ExitProcess(!switch_is(command, L"/?"));
	}
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	check(CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&scheduler));
	check(ITaskService_Connect(scheduler, nothing(), nothing(), nothing(), nothing()));
	if (switch_is(command, L"/CREATE"))
		create(&arguments);
	if (switch_is(command, L"/QUERY"))
		query(&arguments);
	if (switch_is(command, L"/DELETE")) {
		task_of(name);
		ITaskFolder *const folder = folder_of(name, &task, FALSE);
		check(ITaskFolder_DeleteTask(folder, SysAllocString(task), 0));
		told(L"SUCCESS: The scheduled task \"", name, L"\" was successfully deleted.\r\n");
	}
	if (switch_is(command, L"/RUN")) {
		IRunningTask *running = NULL;
		check(IRegisteredTask_Run(task_of(name), nothing(), &running));
		told(L"SUCCESS: Attempted to run the scheduled task \"", name, L"\".\r\n");
	}
	if (switch_is(command, L"/END")) {
		check(IRegisteredTask_Stop(task_of(name), 0));
		told(L"SUCCESS: The scheduled task \"", name, L"\" has been terminated successfully.\r\n");
	}
	if (switch_is(command, L"/CHANGE") && (option(&arguments, L"/ENABLE") || option(&arguments, L"/DISABLE"))) {
		check(IRegisteredTask_put_Enabled(task_of(name), option(&arguments, L"/ENABLE") ? VARIANT_TRUE : VARIANT_FALSE));
		told(L"SUCCESS: The parameters of scheduled task \"", name, L"\" have been changed.\r\n");
	}
	fail(L"Invalid syntax.\r\nType \"SCHTASKS /?\" for usage.");
	return 0;
}
