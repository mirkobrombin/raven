/* icacls.exe and cacls.exe, from one source: who may do what with files and folders. ICACLS name [/GRANT[:R] who:rights] [/DENY who:rights]
   [/REMOVE[:G|:D] who] [/INHERITANCE:E|D|R] [/SETOWNER who] [/RESET] [/T] [/C] [/L] [/Q], and CACLS name [/T] [/E] [/C] [/G who:right] [/R who]
   [/P who:right] [/D who], as their help describes them. The exit code is 0 when all files were done. */

#include "tool.h"
#include <aclapi.h>
#include <sddl.h>

enum { GRANT, REPLACE, DENY, REMOVE, REMOVE_GRANTS, REMOVE_DENIALS };

typedef struct {
	int kind;
	PSID who;
	const WCHAR *name;
	DWORD rights, inherit;
} change;

static change changes[64];
static DWORD change_count, handled, failed;
static BOOL below, go_on, quiet, reset, fresh;
static WCHAR inheritance;
static PSID owner;

static const struct {
	const WCHAR *name;
	DWORD rights;
} simple[] = {{L"F", FILE_ALL_ACCESS}, {L"M", FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE},
	{L"RX", FILE_GENERIC_READ | FILE_GENERIC_EXECUTE}, {L"R", FILE_GENERIC_READ}, {L"W", FILE_GENERIC_WRITE}, {L"D", DELETE}, {L"N", 0}},
	single[] = {{L"DE", DELETE}, {L"RC", READ_CONTROL}, {L"WDAC", WRITE_DAC}, {L"WO", WRITE_OWNER}, {L"S", SYNCHRONIZE},
		{L"AS", ACCESS_SYSTEM_SECURITY}, {L"MA", MAXIMUM_ALLOWED}, {L"GR", GENERIC_READ}, {L"GW", GENERIC_WRITE}, {L"GE", GENERIC_EXECUTE},
		{L"GA", GENERIC_ALL}, {L"RD", FILE_READ_DATA}, {L"WD", FILE_WRITE_DATA}, {L"AD", FILE_APPEND_DATA}, {L"REA", FILE_READ_EA},
		{L"WEA", FILE_WRITE_EA}, {L"X", FILE_EXECUTE}, {L"DC", FILE_DELETE_CHILD}, {L"RA", FILE_READ_ATTRIBUTES}, {L"WA", FILE_WRITE_ATTRIBUTES}};

static void put_error(const WCHAR *name, DWORD error)
{
	struct Text text = {0};
	WCHAR *said = NULL;
	text_put(&text, name);
	text_put(&text, L": ");
	if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, (WCHAR *)&said, 0, NULL))
		text_put(&text, said);
	write_to(error_output, text.data, text.size);
	release(text.data);
}

static void __attribute__((noreturn)) refuse(const WCHAR *argument)
{
	struct Text text = {0};
	text_put(&text, L"Invalid parameter \"");
	text_put(&text, argument);
	text_put(&text, L"\"\r\n");
	write_to(error_output, text.data, text.size);
	ExitProcess(ERROR_INVALID_PARAMETER);
	__builtin_unreachable();
}

/* A name, or "*S-1-..." for one given by its number. */
static PSID who_is(const WCHAR *name)
{
	PSID made = NULL;
	if (*name == L'*' || starts(name, L"S-1-")) {
		if (ConvertStringSidToSidW(name + (*name == L'*'), &made))
			return made;
	} else {
		WCHAR domain[256];
		DWORD size = 256, room = 256;
		SID_NAME_USE use;
		made = allocate(size);
		if (LookupAccountNameW(NULL, name, made, &size, domain, &room, &use))
			return made;
	}
	put_error(name, ERROR_NONE_MAPPED);
	ExitProcess(ERROR_NONE_MAPPED);
	return NULL;
}

/* "(OI)(CI)F" or "(IO)(RD,WD)": how it goes on to what is inside, then one of the simple rights or a list of single ones. */
static DWORD rights_of(const WCHAR *text, DWORD *inherit)
{
	DWORD rights = 0;
	BOOL found = FALSE;
	*inherit = 0;
	while (*text) {
		if (*text == L'(' || *text == L')' || *text == L',') {
			++text;
			continue;
		}
		DWORD size = 0, index;
		while (text[size] && text[size] != L')' && text[size] != L',' && text[size] != L'(')
			++size;
		WCHAR *const each = duplicate(text, size);
		text += size;
		if (equal(each, L"OI"))
			*inherit |= OBJECT_INHERIT_ACE;
		else if (equal(each, L"CI"))
			*inherit |= CONTAINER_INHERIT_ACE;
		else if (equal(each, L"IO"))
			*inherit |= INHERIT_ONLY_ACE;
		else if (equal(each, L"NP"))
			*inherit |= NO_PROPAGATE_INHERIT_ACE;
		else if (!equal(each, L"I")) {
			for (index = 0; index < sizeof simple / sizeof simple[0] && !equal(each, simple[index].name); ++index)
				;
			if (index < sizeof simple / sizeof simple[0]) {
				rights |= simple[index].rights;
				found = TRUE;
			} else {
				for (index = 0; index < sizeof single / sizeof single[0] && !equal(each, single[index].name); ++index)
					;
				if (index == sizeof single / sizeof single[0])
					refuse(each);
				rights |= single[index].rights;
				found = TRUE;
			}
		}
		release(each);
	}
	if (!found)
		refuse(text);
	return rights;
}

static void add_change(int kind, WCHAR *argument, BOOL with_rights)
{
	change *const made = &changes[change_count];
	DWORD colon = length(argument);
	if (change_count == sizeof changes / sizeof changes[0])
		refuse(argument);
	made->kind = kind;
	if (with_rights) {
		while (colon && argument[colon] != L':')
			--colon;
		if (!colon)
			refuse(argument);
		made->rights = rights_of(argument + colon + 1, &made->inherit);
	}
	made->name = duplicate(argument, colon);
	made->who = who_is(made->name);
	++change_count;
}

/* ---- showing ---- */

static void put_rights(struct Text *text, DWORD rights)
{
	for (DWORD index = 0; index < sizeof simple / sizeof simple[0]; ++index)
		if (rights == simple[index].rights) {
			text_char(text, L'(');
			text_put(text, simple[index].name);
			text_char(text, L')');
			return;
		}
	text_char(text, L'(');
	BOOL first = TRUE;
	for (DWORD index = 0; index < sizeof single / sizeof single[0]; ++index)
		if ((rights & single[index].rights) == single[index].rights) {
			if (!first)
				text_char(text, L',');
			text_put(text, single[index].name);
			first = FALSE;
		}
	text_char(text, L')');
}

static void put_who(struct Text *text, PSID who)
{
	WCHAR name[256], domain[256], *number = NULL;
	DWORD size = 256, room = 256;
	SID_NAME_USE use;
	if (LookupAccountSidW(NULL, who, name, &size, domain, &room, &use)) {
		if (*domain) {
			text_put(text, domain);
			text_char(text, L'\\');
		}
		text_put(text, name);
	} else if (ConvertSidToStringSidW(who, &number)) {
		text_put(text, number);
	}
}

static DWORD show(const WCHAR *path)
{
	PACL list = NULL;
	PSECURITY_DESCRIPTOR descriptor = NULL;
	struct Text text = {0};
	const DWORD status = GetNamedSecurityInfoW((WCHAR *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &list, NULL, &descriptor);
	if (status)
		return status;
	text_put(&text, path);
	for (DWORD index = 0; list && index < list->AceCount; ++index) {
		ACCESS_ALLOWED_ACE *one;
		if (!GetAce(list, index, (void **)&one))
			continue;
		const BYTE flags = one->Header.AceFlags;
		if (index)
			for (DWORD pad = length(path); pad; --pad)
				text_char(&text, L' ');
		text_char(&text, L' ');
		put_who(&text, &one->SidStart);
		text_char(&text, L':');
		if (flags & INHERITED_ACE)
			text_put(&text, L"(I)");
		if (flags & OBJECT_INHERIT_ACE)
			text_put(&text, L"(OI)");
		if (flags & CONTAINER_INHERIT_ACE)
			text_put(&text, L"(CI)");
		if (flags & INHERIT_ONLY_ACE)
			text_put(&text, L"(IO)");
		if (flags & NO_PROPAGATE_INHERIT_ACE)
			text_put(&text, L"(NP)");
		if (one->Header.AceType == ACCESS_DENIED_ACE_TYPE)
			text_put(&text, L"(DENY)");
		put_rights(&text, one->Mask);
		text_put(&text, L"\r\n");
	}
	if (!list || !list->AceCount)
		text_put(&text, L" Everyone:(F)\r\n");
	text_put(&text, L"\r\n");
	say_text(&text);
	release(text.data);
	LocalFree(descriptor);
	return 0;
}

/* ---- changing ---- */

static BOOL taken_out(const ACCESS_ALLOWED_ACE *one)
{
	const BOOL denies = one->Header.AceType == ACCESS_DENIED_ACE_TYPE;
	for (DWORD index = 0; index < change_count; ++index) {
		const change *const each = &changes[index];
		if (!EqualSid(each->who, (PSID)&one->SidStart))
			continue;
		if (each->kind == REMOVE || (each->kind == REMOVE_GRANTS && !denies) || (each->kind == REMOVE_DENIALS && denies) || (each->kind == REPLACE && !denies))
			return TRUE;
	}
	return FALSE;
}

/* The list as it is to be: denials first, then what is granted, then what comes from the folder above. */
static DWORD apply(const WCHAR *path)
{
	PACL list = NULL;
	PSECURITY_DESCRIPTOR descriptor = NULL;
	SECURITY_INFORMATION what = 0;
	const BOOL folder = is_folder(path);
	DWORD status = GetNamedSecurityInfoW((WCHAR *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &list, NULL, &descriptor);
	if (status)
		return status;
	const DWORD room = (list ? list->AclSize : 0) + 1024 + change_count * 128;
	ACL *const made = allocate(room);
	InitializeAcl(made, room, ACL_REVISION);
	for (int pass = 0; pass < 3; ++pass) {
		for (DWORD index = 0; pass < 2 && index < change_count; ++index) {
			const change *const each = &changes[index];
			const DWORD inherit = folder ? each->inherit : 0;
			if (pass == 0 && each->kind == DENY)
				AddAccessDeniedAceEx(made, ACL_REVISION, inherit, each->rights, each->who);
			if (pass == 1 && (each->kind == GRANT || each->kind == REPLACE) && each->rights)
				AddAccessAllowedAceEx(made, ACL_REVISION, inherit, each->rights, each->who);
		}
		for (DWORD index = 0; !fresh && !reset && list && index < list->AceCount; ++index) {
			ACCESS_ALLOWED_ACE *one;
			if (!GetAce(list, index, (void **)&one))
				continue;
			const BOOL inherited = (one->Header.AceFlags & INHERITED_ACE) != 0, denies = one->Header.AceType == ACCESS_DENIED_ACE_TYPE;
			if ((inherited ? 2 : denies ? 0 : 1) != pass || taken_out(one) || (inherited && inheritance == L'R'))
				continue;
			if (inherited && inheritance == L'D')
				one->Header.AceFlags &= (BYTE)~INHERITED_ACE;
			AddAce(made, ACL_REVISION, MAXDWORD, one, one->Header.AceSize);
		}
	}
	if (change_count || inheritance || reset)
		what |= DACL_SECURITY_INFORMATION;
	if (inheritance)
		what |= inheritance == L'E' ? UNPROTECTED_DACL_SECURITY_INFORMATION : PROTECTED_DACL_SECURITY_INFORMATION;
	if (reset)
		what |= UNPROTECTED_DACL_SECURITY_INFORMATION;
	if (owner)
		what |= OWNER_SECURITY_INFORMATION;
	status = SetNamedSecurityInfoW((WCHAR *)path, SE_FILE_OBJECT, what, owner, NULL, made, NULL);
	release(made);
	LocalFree(descriptor);
	return status;
}

static void handle(const WCHAR *path)
{
	const BOOL changing = change_count || inheritance || owner || reset;
	const DWORD status = changing ? apply(path) : show(path);
	if (status) {
		++failed;
		put_error(path, status);
		if (!go_on)
			ExitProcess(status);
		return;
	}
	++handled;
	if (changing && !quiet) {
		struct Text text = {0};
		text_put(&text, L"processed file: ");
		text_put(&text, path);
		text_put(&text, L"\r\n");
		say_text(&text);
		release(text.data);
	}
}

/* The files of a folder that match, and with /T those in the folders below. */
static DWORD walk(const WCHAR *folder, const WCHAR *pattern, BOOL deeper)
{
	WIN32_FIND_DATAW about;
	WCHAR *const all = joined(folder, L"*");
	DWORD found = 0;
	const HANDLE search = FindFirstFileW(all, &about);
	release(all);
	if (search == INVALID_HANDLE_VALUE)
		return 0;
	do {
		if (equal(about.cFileName, L".") || equal(about.cFileName, L".."))
			continue;
		WCHAR *const path = joined(folder, about.cFileName);
		if (matches(pattern, about.cFileName)) {
			++found;
			handle(path);
		}
		if (deeper && about.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY && !(about.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
			found += walk(path, pattern, TRUE);
		release(path);
	} while (FindNextFileW(search, &about));
	FindClose(search);
	return found;
}

static void read_switches(const struct Arguments *arguments)
{
	int kind = -1;
	BOOL with_rights = FALSE;
	for (DWORD index = 1; index < arguments->count; ++index) {
		WCHAR *const one = arguments->items[index];
		if (one[0] != L'/') {
			if (kind < 0)
				refuse(one);
			add_change(kind, one, with_rights);
			continue;
		}
		kind = -1;
		with_rights = TRUE;
		if (switch_is(one, L"/T"))
			below = TRUE;
		else if (switch_is(one, L"/C"))
			go_on = TRUE;
#ifdef RAVEN_CACLS
		else if (switch_is(one, L"/E"))
			fresh = FALSE;
		else if (switch_is(one, L"/G"))
			kind = GRANT;
		else if (switch_is(one, L"/P"))
			kind = REPLACE;
		else if (switch_is(one, L"/R"))
			kind = REMOVE, with_rights = FALSE;
		else if (switch_is(one, L"/D") && index + 1 < arguments->count) {
			add_change(DENY, arguments->items[index + 1], FALSE);
			changes[change_count - 1].rights = FILE_ALL_ACCESS;
			++index;
		}
#else
		else if (switch_is(one, L"/Q"))
			quiet = TRUE;
		else if (switch_is(one, L"/L"))
			continue;
		else if (switch_is(one, L"/RESET"))
			reset = TRUE;
		else if (switch_is(one, L"/GRANT"))
			kind = GRANT;
		else if (switch_is(one, L"/GRANT:R"))
			kind = REPLACE;
		else if (switch_is(one, L"/DENY"))
			kind = DENY;
		else if (switch_is(one, L"/REMOVE") || switch_is(one, L"/REMOVE:G") || switch_is(one, L"/REMOVE:D")) {
			kind = !one[7] ? REMOVE : folded(one[8]) == L'G' ? REMOVE_GRANTS : REMOVE_DENIALS;
			with_rights = FALSE;
		} else if (starts(one, L"/INHERITANCE:") && one[13] && !one[14]) {
			inheritance = folded(one[13]);
			if (inheritance != L'E' && inheritance != L'D' && inheritance != L'R')
				refuse(one);
		} else if (switch_is(one, L"/SETOWNER") && index + 1 < arguments->count)
			owner = who_is(arguments->items[++index]);
#endif
		else
			refuse(one);
	}
}

int raven_tool_entry(void)
{
	struct Arguments arguments;
	WCHAR *folder, *name;
	start_tool();
	read_arguments(&arguments);
	if (!arguments.count || switch_is(arguments.items[0], L"/?")) {
#ifdef RAVEN_CACLS
		say(L"Displays or modifies access control lists (ACLs) of files\r\n\r\nCACLS filename [/T] [/E] [/C] [/G user:perm] [/R user [...]]\r\n"
			L"               [/P user:perm [...]] [/D user [...]]\r\n");
#else
		say(L"ICACLS name [/grant[:r] Sid:perm[...]] [/deny Sid:perm [...]]\r\n   [/remove[:g|:d]] Sid[...]] [/inheritance:e|d|r] [/setowner user] [/reset]\r\n"
			L"   [/T] [/C] [/L] [/Q]\r\n");
#endif
		ExitProcess(arguments.count ? 0 : ERROR_INVALID_PARAMETER);
	}
#ifdef RAVEN_CACLS
	fresh = TRUE;
	quiet = FALSE;
#endif
	read_switches(&arguments);
	WCHAR *const whole = full_path(arguments.items[0]);
	split_path(whole, &folder, &name);
	if (wild(name)) {
		if (!walk(folder, name, below)) {
			put_error(whole, ERROR_FILE_NOT_FOUND);
			++failed;
		}
	} else {
		if (length(whole) > 3 && whole[length(whole) - 1] == L'\\')
			whole[length(whole) - 1] = 0;
		if (GetFileAttributesW(whole) == INVALID_FILE_ATTRIBUTES) {
			const DWORD error = GetLastError();
			put_error(whole, error);
			ExitProcess(error);
		}
		handle(whole);
		if (below && is_folder(whole))
			walk(whole, L"*", TRUE);
	}
#ifndef RAVEN_CACLS
	struct Text text = {0};
	text_put(&text, L"Successfully processed ");
	put_number(&text, handled, FALSE);
	text_put(&text, L" files; Failed processing ");
	put_number(&text, failed, FALSE);
	text_put(&text, L" files\r\n");
	say_text(&text);
#endif
	ExitProcess(failed ? ERROR_ACCESS_DENIED : 0);
	return 0;
}
