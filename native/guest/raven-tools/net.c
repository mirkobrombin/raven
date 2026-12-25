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
