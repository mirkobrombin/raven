/* net.exe: NET START | STOP | PAUSE | CONTINUE service, NET USER, NET LOCALGROUP, NET SHARE and NET USE, as NET HELP describes them. The exit code is
   0 on success and 2 otherwise. net1.exe is the same program. */

#include "tool.h"
#include <winsvc.h>
#include <lm.h>
#include <winnetwk.h>

static const WCHAR done[] = L"The command completed successfully.\r\n\r\n";

/* The numbers NET has for its own messages, which programs look for in what it writes. */
static void __attribute__((noreturn)) fail(DWORD error)
{
	struct Text text = {0};
	WCHAR *said = NULL;
	if (error >= NERR_BASE && error <= MAX_NERR) {
		static const struct {
			DWORD error;
			const WCHAR *text;
		} own[] = {{NERR_UserNotFound, L"The user name could not be found.\r\n"}, {NERR_GroupNotFound, L"The group name could not be found.\r\n"},
			{NERR_UserExists, L"The account already exists.\r\n"}, {NERR_GroupExists, L"The group already exists.\r\n"},
			{NERR_PasswordTooShort, L"The password does not meet the password policy requirements.\r\n"},
			{NERR_NetNameNotFound, L"This shared resource does not exist.\r\n"}, {NERR_DuplicateShare, L"The name has already been shared.\r\n"}};
		for (DWORD index = 0; index < sizeof own / sizeof own[0]; ++index)
			if (own[index].error == error)
				text_put(&text, own[index].text);
		text_put(&text, L"\r\nMore help is available by typing NET HELPMSG ");
	} else {
		text_put(&text, L"System error ");
		put_number(&text, error, FALSE);
		text_put(&text, L" has occurred.\r\n\r\n");
		if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, (WCHAR *)&said, 0, NULL))
			text_put(&text, said);
		text_put(&text, L"\r\n");
	}
	if (error >= NERR_BASE && error <= MAX_NERR) {
		put_number(&text, error, FALSE);
		text_put(&text, L".\r\n\r\n");
	}
	write_to(error_output, text.data, text.size);
	ExitProcess(2);
	__builtin_unreachable();
}

static void succeed(void)
{
	say(done);
	ExitProcess(0);
}

/* ---- services ---- */

static WCHAR *shown_name(SC_HANDLE manager, const WCHAR *name)
{
	WCHAR found[512];
	DWORD size = sizeof found / sizeof found[0];
	return copy_of(GetServiceDisplayNameW(manager, name, found, &size) ? found : name);
}

/* A service goes by its own name or by the one users see. */
static SC_HANDLE open_service(SC_HANDLE manager, WCHAR **name, DWORD access)
{
	SC_HANDLE service = OpenServiceW(manager, *name, access);
	WCHAR found[512];
	DWORD size = sizeof found / sizeof found[0];
	if (!service && GetServiceKeyNameW(manager, *name, found, &size)) {
		*name = copy_of(found);
		service = OpenServiceW(manager, *name, access);
	}
	if (!service) {
		if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) {
			complain(L"The service name is invalid.\r\n\r\nMore help is available by typing NET HELPMSG 2185.\r\n\r\n");
			ExitProcess(2);
		}
		fail(GetLastError());
	}
	return service;
}

static void say_service(const WCHAR *before, const WCHAR *name, const WCHAR *after)
{
	struct Text text = {0};
	text_put(&text, before);
	text_put(&text, name);
	text_put(&text, after);
	say_text(&text);
	release(text.data);
}

static BOOL settle(SC_HANDLE service, DWORD wanted, DWORD pending)
{
	SERVICE_STATUS status = {0};
	for (int turn = 0; turn < 300; ++turn) {
		if (!QueryServiceStatus(service, &status) || status.dwCurrentState == wanted)
			break;
		if (status.dwCurrentState != pending && turn > 3)
			break;
		if (turn % 25 == 24)
			say(L".");
		Sleep(100);
	}
	return status.dwCurrentState == wanted;
}

static void list_started(SC_HANDLE manager)
{
	DWORD size = 0, count = 0, resume = 0;
	struct Text text = {0};
	EnumServicesStatusW(manager, SERVICE_WIN32, SERVICE_ACTIVE, NULL, 0, &size, &count, &resume);
	const DWORD room = size + 1024;
	ENUM_SERVICE_STATUSW *const rows = allocate(room);
	resume = 0;
	if (!EnumServicesStatusW(manager, SERVICE_WIN32, SERVICE_ACTIVE, rows, room, &size, &count, &resume))
		fail(GetLastError());
	text_put(&text, L"These Windows services are started:\r\n\r\n");
	for (DWORD index = 0; index < count; ++index) {
		text_put(&text, L"   ");
		text_put(&text, rows[index].lpDisplayName);
		text_put(&text, L"\r\n");
	}
	text_put(&text, L"\r\n");
	say_text(&text);
	succeed();
}

static void start_service(WCHAR *name, WCHAR **given, DWORD count)
{
	const SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);
	if (!manager)
		fail(GetLastError());
	if (!name)
		list_started(manager);
	const SC_HANDLE service = open_service(manager, &name, SERVICE_START | SERVICE_QUERY_STATUS);
	const WCHAR *const shown = shown_name(manager, name);
	if (!StartServiceW(service, count, (const WCHAR **)given)) {
		if (GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) {
			complain(L"The requested service has already been started.\r\n\r\nMore help is available by typing NET HELPMSG 2182.\r\n\r\n");
			ExitProcess(2);
		}
		fail(GetLastError());
	}
	say_service(L"The ", shown, L" service is starting.");
	if (!settle(service, SERVICE_RUNNING, SERVICE_START_PENDING)) {
		say_service(L"\r\nThe ", shown, L" service could not be started.\r\n\r\n");
		ExitProcess(2);
	}
	say_service(L"\r\nThe ", shown, L" service was started successfully.\r\n\r\n");
	ExitProcess(0);
}

static void control_service(WCHAR *name, DWORD code)
{
	const SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
	const BOOL stops = code == SERVICE_CONTROL_STOP, pauses = code == SERVICE_CONTROL_PAUSE;
	SERVICE_STATUS status;
	if (!manager)
		fail(GetLastError());
	const SC_HANDLE service = open_service(manager, &name, (stops ? SERVICE_STOP : SERVICE_PAUSE_CONTINUE) | SERVICE_QUERY_STATUS);
	const WCHAR *const shown = shown_name(manager, name);
	if (!ControlService(service, code, &status)) {
		if (GetLastError() == ERROR_SERVICE_NOT_ACTIVE) {
			say_service(L"The ", shown, L" service is not started.\r\n\r\nMore help is available by typing NET HELPMSG 3521.\r\n\r\n");
			ExitProcess(2);
		}
		fail(GetLastError());
	}
	if (stops)
		say_service(L"The ", shown, L" service is stopping.");
	if (!settle(service, stops ? SERVICE_STOPPED : pauses ? SERVICE_PAUSED : SERVICE_RUNNING,
			stops ? SERVICE_STOP_PENDING : pauses ? SERVICE_PAUSE_PENDING : SERVICE_CONTINUE_PENDING)) {
		say_service(L"\r\nThe ", shown, stops ? L" service could not be stopped.\r\n\r\n" : L" service did not answer.\r\n\r\n");
		ExitProcess(2);
	}
	say_service(L"\r\nThe ", shown, stops ? L" service was stopped successfully.\r\n\r\n" : pauses ? L" service was paused successfully.\r\n\r\n" :
		L" service was continued successfully.\r\n\r\n");
	ExitProcess(0);
}

/* ---- users and groups ---- */

static const WCHAR *found_switch(const struct Arguments *arguments, const WCHAR *name)
{
	const DWORD size = length(name);
	for (DWORD index = 1; index < arguments->count; ++index) {
		const WCHAR *const one = arguments->items[index];
		if (one[0] == L'/' && starts(one + 1, name) && (!one[size + 1] || one[size + 1] == L':'))
			return one[size + 1] ? one + size + 2 : L"";
	}
	return NULL;
}

/* The words that are no switches, after the command. */
static WCHAR *plain_word(const struct Arguments *arguments, DWORD number)
{
	for (DWORD index = 1; index < arguments->count; ++index)
		if (arguments->items[index][0] != L'/' && !number--)
			return arguments->items[index];
	return NULL;
}

static void put_names(struct Text *text, const WCHAR *name, DWORD at)
{
	put_field(text, name, 25, TRUE);
	if (at % 3 == 2)
		text_put(text, L"\r\n");
}

static void put_heading(struct Text *text, const WCHAR *title)
{
	WCHAR machine[MAX_COMPUTERNAME_LENGTH + 1] = L"";
	DWORD size = sizeof machine / sizeof machine[0];
	GetComputerNameW(machine, &size);
	text_put(text, L"\r\n");
	text_put(text, title);
	text_put(text, L"\\\\");
	text_put(text, machine);
	text_put(text, L"\r\n\r\n");
	for (int index = 0; index < 79; ++index)
		text_char(text, L'-');
	text_put(text, L"\r\n");
}

static void list_users(void)
{
	USER_INFO_0 *rows = NULL;
	DWORD count = 0, all = 0;
	struct Text text = {0};
	const NET_API_STATUS status = NetUserEnum(NULL, 0, FILTER_NORMAL_ACCOUNT, (BYTE **)&rows, MAX_PREFERRED_LENGTH, &count, &all, NULL);
	if (status)
		fail(status);
	put_heading(&text, L"User accounts for ");
	for (DWORD index = 0; index < count; ++index)
		put_names(&text, rows[index].usri0_name, index);
	text_put(&text, count % 3 ? L"\r\n" : L"");
	say_text(&text);
	succeed();
}

static void put_line(struct Text *text, const WCHAR *label, const WCHAR *value)
{
	put_field(text, label, 29, TRUE);
	text_put(text, value);
	text_put(text, L"\r\n");
}

static void show_user(const WCHAR *name)
{
	USER_INFO_2 *user = NULL;
	struct Text text = {0};
	const NET_API_STATUS status = NetUserGetInfo(NULL, name, 2, (BYTE **)&user);
	if (status)
		fail(status);
	put_line(&text, L"User name", user->usri2_name);
	put_line(&text, L"Full Name", user->usri2_full_name);
	put_line(&text, L"Comment", user->usri2_comment);
	put_line(&text, L"Account active", user->usri2_flags & UF_ACCOUNTDISABLE ? L"No" : L"Yes");
	put_line(&text, L"Home directory", user->usri2_home_dir);
	LOCALGROUP_USERS_INFO_0 *groups = NULL;
	DWORD count = 0, all = 0;
	if (!NetUserGetLocalGroups(NULL, name, 0, 0, (BYTE **)&groups, MAX_PREFERRED_LENGTH, &count, &all))
		for (DWORD index = 0; index < count; ++index)
			put_line(&text, index ? L"" : L"Local Group Memberships", groups[index].lgrui0_name);
	say_text(&text);
	succeed();
}

static void users(const struct Arguments *arguments)
{
	WCHAR *const name = plain_word(arguments, 0), *const password = plain_word(arguments, 1);
	const WCHAR *const comment = found_switch(arguments, L"COMMENT"), *const full = found_switch(arguments, L"FULLNAME"), *const active = found_switch(arguments, L"ACTIVE");
	NET_API_STATUS status = 0;
	if (!name)
		list_users();
	if (found_switch(arguments, L"DELETE")) {
		status = NetUserDel(NULL, name);
	} else if (found_switch(arguments, L"ADD")) {
		USER_INFO_1 made = {0};
		made.usri1_name = name;
		made.usri1_password = password ? password : (WCHAR *)L"";
		made.usri1_priv = USER_PRIV_USER;
		made.usri1_comment = (WCHAR *)comment;
		made.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT | (active && equal(active, L"NO") ? UF_ACCOUNTDISABLE : 0);
		status = NetUserAdd(NULL, 1, (BYTE *)&made, NULL);
	} else if (password) {
		USER_INFO_1003 changed = {password};
		status = NetUserSetInfo(NULL, name, 1003, (BYTE *)&changed, NULL);
	} else if (!comment && !full && !active) {
		show_user(name);
	}
	if (!status && full) {
		USER_INFO_1011 changed = {(WCHAR *)full};
		status = NetUserSetInfo(NULL, name, 1011, (BYTE *)&changed, NULL);
	}
	if (!status && comment) {
		USER_INFO_1007 changed = {(WCHAR *)comment};
		status = NetUserSetInfo(NULL, name, 1007, (BYTE *)&changed, NULL);
	}
	if (!status && active) {
		USER_INFO_1008 changed = {UF_SCRIPT | UF_NORMAL_ACCOUNT | (equal(active, L"NO") ? UF_ACCOUNTDISABLE : 0)};
		status = NetUserSetInfo(NULL, name, 1008, (BYTE *)&changed, NULL);
	}
	if (status)
		fail(status);
	succeed();
}

static void show_group(const WCHAR *name)
{
	LOCALGROUP_INFO_1 *group = NULL;
	LOCALGROUP_MEMBERS_INFO_3 *members = NULL;
	DWORD count = 0, all = 0;
	struct Text text = {0};
	const NET_API_STATUS status = NetLocalGroupGetInfo(NULL, name, 1, (BYTE **)&group);
	if (status)
		fail(status);
	text_put(&text, L"Alias name     ");
	text_put(&text, group->lgrpi1_name);
	text_put(&text, L"\r\nComment        ");
	text_put(&text, group->lgrpi1_comment);
	text_put(&text, L"\r\n\r\nMembers\r\n\r\n");
	for (int index = 0; index < 79; ++index)
		text_char(&text, L'-');
	text_put(&text, L"\r\n");
	if (!NetLocalGroupGetMembers(NULL, name, 3, (BYTE **)&members, MAX_PREFERRED_LENGTH, &count, &all, NULL))
		for (DWORD index = 0; index < count; ++index) {
			text_put(&text, members[index].lgrmi3_domainandname);
			text_put(&text, L"\r\n");
		}
	say_text(&text);
	succeed();
}

static void groups(const struct Arguments *arguments)
{
	WCHAR *const name = plain_word(arguments, 0);
	const WCHAR *const comment = found_switch(arguments, L"COMMENT");
	const BOOL add = found_switch(arguments, L"ADD") != NULL, delete = found_switch(arguments, L"DELETE") != NULL;
	NET_API_STATUS status = 0;
	if (!name) {
		LOCALGROUP_INFO_0 *rows = NULL;
		DWORD count = 0, all = 0;
		struct Text text = {0};
		if ((status = NetLocalGroupEnum(NULL, 0, (BYTE **)&rows, MAX_PREFERRED_LENGTH, &count, &all, NULL)))
			fail(status);
		put_heading(&text, L"Aliases for ");
		for (DWORD index = 0; index < count; ++index) {
			text_char(&text, L'*');
			text_put(&text, rows[index].lgrpi0_name);
			text_put(&text, L"\r\n");
		}
		say_text(&text);
		succeed();
	}
	if (!plain_word(arguments, 1)) {
		if (add) {
			LOCALGROUP_INFO_1 made = {name, (WCHAR *)(comment ? comment : L"")};
			status = NetLocalGroupAdd(NULL, 1, (BYTE *)&made, NULL);
		} else if (delete) {
			status = NetLocalGroupDel(NULL, name);
		} else {
			show_group(name);
		}
	}
	for (DWORD index = 1; !status && plain_word(arguments, index); ++index) {
		LOCALGROUP_MEMBERS_INFO_3 member = {plain_word(arguments, index)};
		status = delete ? NetLocalGroupDelMembers(NULL, name, 3, (BYTE *)&member, 1) : NetLocalGroupAddMembers(NULL, name, 3, (BYTE *)&member, 1);
	}
	if (status)
		fail(status);
	succeed();
}

/* ---- the network ---- */

static void shares(void)
{
	SHARE_INFO_2 *rows = NULL;
	DWORD count = 0, all = 0;
	struct Text text = {0};
	const NET_API_STATUS status = NetShareEnum(NULL, 2, (BYTE **)&rows, MAX_PREFERRED_LENGTH, &count, &all, NULL);
	if (status)
		fail(status);
	text_put(&text, L"\r\nShare name   Resource                        Remark\r\n\r\n");
	for (int index = 0; index < 79; ++index)
		text_char(&text, L'-');
	text_put(&text, L"\r\n");
	for (DWORD index = 0; index < count; ++index) {
		put_field(&text, rows[index].shi2_netname, 13, TRUE);
		put_field(&text, rows[index].shi2_path ? rows[index].shi2_path : L"", 32, TRUE);
		text_put(&text, rows[index].shi2_remark);
		text_put(&text, L"\r\n");
	}
	say_text(&text);
	succeed();
}

static void connections(const struct Arguments *arguments)
{
	WCHAR *const first = plain_word(arguments, 0), *second = plain_word(arguments, 1);
	const WCHAR *const user = found_switch(arguments, L"USER");
	const BOOL device = first && (first[length(first) - 1] == L':' || equal(first, L"*"));
	DWORD status;
	if (!first) {
		say(L"New connections will be remembered.\r\n\r\nThere are no entries in the list.\r\n\r\n");
		ExitProcess(0);
	}
	if (found_switch(arguments, L"DELETE")) {
		status = WNetCancelConnection2W(first, CONNECT_UPDATE_PROFILE, TRUE);
	} else {
		NETRESOURCEW resource = {0};
		resource.dwType = RESOURCETYPE_ANY;
		resource.lpLocalName = device && !equal(first, L"*") ? first : NULL;
		resource.lpRemoteName = device ? second : first;
		if (!resource.lpRemoteName)
			fail(ERROR_NOT_CONNECTED);
		status = WNetAddConnection2W(&resource, plain_word(arguments, device ? 2 : 1), user, 0);
	}
	if (status)
		fail(status);
	succeed();
}

static void explain(const WCHAR *number)
{
	ULONGLONG value;
	WCHAR *said = NULL;
	if (!number || !read_number(number, &value) ||
		!FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, (DWORD)value, 0, (WCHAR *)&said, 0, NULL)) {
		complain(L"The message number is not known.\r\n\r\n");
		ExitProcess(2);
	}
	say(L"\r\n");
	say(said);
	say(L"\r\n");
	ExitProcess(0);
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	start_tool();
	read_arguments(&arguments);
	const WCHAR *const command = arguments.count ? arguments.items[0] : L"";
	WCHAR *const name = plain_word(&arguments, 0);
	if (equal(command, L"START"))
		start_service(name, arguments.items + 2, arguments.count > 2 ? arguments.count - 2 : 0);
	if (equal(command, L"STOP") && name)
		control_service(name, SERVICE_CONTROL_STOP);
	if (equal(command, L"PAUSE") && name)
		control_service(name, SERVICE_CONTROL_PAUSE);
	if (equal(command, L"CONTINUE") && name)
		control_service(name, SERVICE_CONTROL_CONTINUE);
	if (equal(command, L"USER") || equal(command, L"USERS"))
		users(&arguments);
	if (equal(command, L"LOCALGROUP"))
		groups(&arguments);
	if (equal(command, L"SHARE") && !name)
		shares();
	if (equal(command, L"USE"))
		connections(&arguments);
	if (equal(command, L"HELPMSG"))
		explain(name);
	complain(L"The syntax of this command is:\r\n\r\nNET\r\n    [ CONTINUE | HELPMSG | LOCALGROUP | PAUSE | SHARE | START | STOP | USE | USER ]\r\n\r\n");
	ExitProcess(1);
	return 0;
}
