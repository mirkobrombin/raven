/* shutdown.exe: SHUTDOWN [/S | /R | /L | /A | /H] [/T seconds] [/F] [/C comment], which setups end with to have the computer start again. In Raven it
   is the programs that end, as InitiateSystemShutdownEx does it. */

#include "tool.h"

static BOOL allow(const WCHAR *name)
{
	HANDLE token;
	TOKEN_PRIVILEGES wanted = {1};
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
		return FALSE;
	wanted.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
	const BOOL done = LookupPrivilegeValueW(NULL, name, &wanted.Privileges[0].Luid) && AdjustTokenPrivileges(token, FALSE, &wanted, 0, NULL, NULL);
	CloseHandle(token);
	return done;
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	WCHAR action = 0, *comment = NULL;
	ULONGLONG wait = 30;
	BOOL force = FALSE, done;
	start_tool();
	read_arguments(&arguments);
	for (DWORD index = 0; index < arguments.count; ++index) {
		const WCHAR *const one = arguments.items[index];
		if (switch_is(one, L"/S") || switch_is(one, L"/R") || switch_is(one, L"/L") || switch_is(one, L"/A") || switch_is(one, L"/H") || switch_is(one, L"/P") || switch_is(one, L"/G"))
			action = folded(one[1]);
		else if (switch_is(one, L"/F"))
			force = TRUE;
		else if (switch_is(one, L"/T") && index + 1 < arguments.count && read_number(arguments.items[index + 1], &wait))
			++index;
		else if (switch_is(one, L"/C") && index + 1 < arguments.count)
			comment = arguments.items[++index];
		else if ((switch_is(one, L"/D") || switch_is(one, L"/M")) && index + 1 < arguments.count)
			++index;
		else {
			action = 0;
			break;
		}
	}
	if (!action) {
		say(L"Usage: shutdown [/s | /r | /l | /a | /p | /h] [/f] [/t xxx] [/c \"comment\"]\r\n");
		ExitProcess(arguments.count && !switch_is(arguments.items[0], L"/?") ? 87 : 0);
	}
	allow(L"SeShutdownPrivilege");
	if (action == L'A')
		done = AbortSystemShutdownW(NULL);
	else if (action == L'L')
		done = ExitWindowsEx(EWX_LOGOFF | (force ? EWX_FORCE : 0), SHTDN_REASON_FLAG_PLANNED);
	else
		done = InitiateSystemShutdownExW(NULL, comment, action == L'P' ? 0 : (DWORD)wait, force || wait, action == L'R' || action == L'G', SHTDN_REASON_FLAG_PLANNED);
	if (!done) {
		const DWORD error = GetLastError();
		struct Text text = {0};
		WCHAR *said = NULL;
		if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, (WCHAR *)&said, 0, NULL))
			text_put(&text, said);
		text_char(&text, L'(');
		put_number(&text, error, FALSE);
		text_put(&text, L")\r\n");
		write_to(error_output, text.data, text.size);
		ExitProcess(error);
	}
	ExitProcess(0);
	return 0;
}
