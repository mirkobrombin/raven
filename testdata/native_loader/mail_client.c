/* mapi32.dll: messages go to the mail program of the host, for which testdata/native_loader/mail_tool.sh stands, or to the mail client of
 * Windows that is installed. The exit code is the line of the first check that failed. */
#include <windows.h>
#include <mapix.h>
#include <mapi.h>
#include <mapiutil.h>

#ifdef PROGRAM

/* A mail client with a single function. */
__declspec(dllexport) ULONG WINAPI MAPISendMail(LHANDLE session, ULONG_PTR parent, lpMapiMessage message, FLAGS flags, ULONG reserved)
{
	return message->nFileCount + 70;
}

#else

ULONG WINAPI MAPISendMail(LHANDLE session, ULONG_PTR parent, lpMapiMessage message, FLAGS flags, ULONG reserved);
ULONG WINAPI MAPISendDocuments(ULONG_PTR parent, LPSTR separator, LPSTR paths, LPSTR names, ULONG reserved);
ULONG WINAPI MAPILogon(ULONG_PTR parent, LPSTR profile, LPSTR password, FLAGS flags, ULONG reserved, LPLHANDLE session);
ULONG WINAPI MAPILogoff(LHANDLE session, ULONG_PTR parent, FLAGS flags, ULONG reserved);
ULONG WINAPI MAPIResolveName(LHANDLE session, ULONG_PTR parent, LPSTR name, FLAGS flags, ULONG reserved, lpMapiRecipDesc *out);
typedef ULONG(WINAPI *send_wide)(LHANDLE session, ULONG_PTR parent, lpMapiMessageW message, FLAGS flags, ULONG reserved);

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static char log_file[MAX_PATH], folder[MAX_PATH];

/* Whether the tool was started with these lines; it may still be on its way. */
static BOOL started_with(const char *wanted)
{
	char found[2048];
	DWORD length = 0, written;
	int tries;
	for (tries = 0; tries < 100; ++tries) {
		const HANDLE file = CreateFileA(log_file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
		if (file != INVALID_HANDLE_VALUE) {
			ReadFile(file, found, sizeof found - 1, &length, NULL);
			CloseHandle(file);
			break;
		}
		Sleep(100);
	}
	found[length] = 0;
	DeleteFileA(log_file);
	if (!lstrcmpA(found, wanted))
		return TRUE;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), found, length, &written, NULL);
	return FALSE;
}

static BOOL write_file(const char *path, const char *text)
{
	DWORD written;
	const HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	const BOOL done = file != INVALID_HANDLE_VALUE && WriteFile(file, text, lstrlenA(text), &written, NULL);
	CloseHandle(file);
	return done;
}

static int check_mail(void)
{
	MapiRecipDesc recipients[] = {{0, MAPI_TO, "Anna", "SMTP:anna@example.org"}, {0, MAPI_CC, "Carl", "carl@example.org"}, {0, MAPI_TO, "Bea", "bea@example.org"},
		{0, MAPI_BCC, "dora@example.org", NULL}};
	MapiMessage message = {0};
	message.lpszSubject = "Caf\xe9 & more";
	message.lpszNoteText = "One\nTwo?";
	message.nRecipCount = 4;
	message.lpRecips = recipients;
	CHECK(MAPISendMail(0, 0, &message, MAPI_DIALOG, 0) == SUCCESS_SUCCESS);
	CHECK(started_with("xdg-open\nmailto:anna@example.org,bea@example.org?cc=carl@example.org&bcc=dora@example.org&subject=Caf%C3%A9%20%26%20more"
		"&body=One%0D%0ATwo%3F\nend\n"));
	recipients[0].ulRecipClass = 9;
	CHECK(MAPISendMail(0, 0, &message, 0, 0) == MAPI_E_BAD_RECIPTYPE);
	return 0;
}

static int check_files(void)
{
	char first[MAX_PATH], second[MAX_PATH], both[2 * MAX_PATH];
	WCHAR wide[MAX_PATH];
	MapiFileDescW file = {0};
	MapiMessageW message = {0};
	send_wide send;
	GetTempPathA(MAX_PATH, folder);
	wsprintfA(first, "%smapi one.txt", folder);
	wsprintfA(second, "%smapi-two.txt", folder);
	CHECK(write_file(first, "first") && write_file(second, "second"));
	/* The files are there for the mail program even when their program deletes them. */
	wsprintfA(both, "%s;%s", first, second);
	CHECK(MAPISendDocuments(0, ";", both, "Report.txt;", 0) == SUCCESS_SUCCESS);
	CHECK(started_with("xdg-email\n--utf8\n--attach\nReport.txt=first\n--attach\nmapi-two.txt=second\nmailto:\nend\n"));
	MultiByteToWideChar(CP_ACP, 0, first, -1, wide, MAX_PATH);
	file.lpszPathName = wide;
	message.lpszSubject = L"\x65e5\x672c";
	message.nFileCount = 1;
	message.lpFiles = &file;
	CHECK((send = (send_wide)(void *)GetProcAddress(GetModuleHandleW(L"mapi32.dll"), "MAPISendMailW")));
	CHECK(send(0, 0, &message, 0, 0) == SUCCESS_SUCCESS);
	CHECK(started_with("xdg-email\n--utf8\n--attach\nmapi one.txt=first\nmailto:?subject=%E6%97%A5%E6%9C%AC\nend\n"));
	DeleteFileA(first);
	DeleteFileA(second);
	CHECK(send(0, 0, &message, 0, 0) == MAPI_E_ATTACHMENT_NOT_FOUND);
	return 0;
}

static int check_rest(void)
{
	MapiRecipDesc *found = NULL;
	SPropValue values[2] = {{0}}, *copy;
	IMAPISession *session = (IMAPISession *)1;
	LHANDLE simple = 0;
	ULONG size = 0;
	void *block, *more;
	CHECK(MAPILogon(0, NULL, NULL, 0, 0, &simple) == SUCCESS_SUCCESS && simple && MAPILogoff(simple, 0, 0, 0) == SUCCESS_SUCCESS);
	CHECK(MAPIResolveName(0, 0, "nobody", 0, 0, &found) == MAPI_E_UNKNOWN_RECIPIENT && !found);
	CHECK(MAPIResolveName(0, 0, "a@example.org", 0, 0, &found) == SUCCESS_SUCCESS && !lstrcmpA(found->lpszAddress, "SMTP:a@example.org"));
	CHECK(MAPIFreeBuffer(found) == S_OK && MAPIFreeBuffer(NULL) == S_OK);
	CHECK(MAPIAllocateBuffer(100, &block) == S_OK && MAPIAllocateMore(200, block, &more) == S_OK && MAPIAllocateMore(9, block, &more) == S_OK);
	CHECK(MAPIFreeBuffer(block) == S_OK);
	CHECK(MAPIInitialize(NULL) == S_OK && MAPILogonEx(0, NULL, NULL, 0, &session) == MAPI_E_LOGON_FAILED && !session);
	values[0].ulPropTag = PROP_TAG(PT_UNICODE, 0x3001);
	values[0].Value.lpszW = L"name";
	values[1].ulPropTag = PROP_TAG(PT_LONG, 0x3002);
	values[1].Value.l = 7;
	CHECK(ScCountProps(2, values, &size) == S_OK && size >= 2 * sizeof *values + 10 && MAPIAllocateBuffer(size, (void **)&copy) == S_OK);
	CHECK(ScCopyProps(2, values, copy, &size) == S_OK && copy[0].Value.lpszW != values[0].Value.lpszW && !lstrcmpW(copy[0].Value.lpszW, L"name"));
	CHECK(PpropFindProp(copy, 2, PROP_TAG(PT_LONG, 0x3002)) == copy + 1 && copy[1].Value.l == 7 && !PpropFindProp(copy, 2, PROP_TAG(PT_LONG, 0x3001)));
	MAPIFreeBuffer(copy);
	MAPIUninitialize();
	/* What needs a mail client says that there is none. */
	CHECK(OpenStreamOnFile(NULL, NULL, 0, NULL, NULL, NULL) == MAPI_E_NO_SUPPORT);
	return 0;
}

/* The same program once more, with a mail client installed. */
static int check_client(void)
{
	static const char clients[] = "Software\\Clients\\Mail", client[] = "Software\\Clients\\Mail\\Test mail";
	char path[MAX_PATH], program[MAX_PATH], command[MAX_PATH + 16];
	STARTUPINFOA startup = {sizeof startup};
	PROCESS_INFORMATION process;
	DWORD code = 1;
	int length = GetModuleFileNameA(NULL, program, MAX_PATH);
	lstrcpyA(path, program);
	while (length && path[length - 1] != '\\')
		--length;
	lstrcpyA(path + length, "mail-program.dll");
	CHECK(!RegSetKeyValueA(HKEY_CURRENT_USER, clients, NULL, REG_SZ, "Test mail", 10));
	CHECK(!RegSetKeyValueA(HKEY_LOCAL_MACHINE, client, "DLLPath", REG_SZ, path, lstrlenA(path) + 1));
	wsprintfA(command, "\"%s\" client", program);
	CHECK(CreateProcessA(program, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process));
	CHECK(!WaitForSingleObject(process.hProcess, 30000) && GetExitCodeProcess(process.hProcess, &code));
	RegDeleteTreeA(HKEY_CURRENT_USER, clients);
	RegDeleteTreeA(HKEY_LOCAL_MACHINE, client);
	return code;
}

static int use_client(void)
{
	MapiMessage message = {0};
	message.nFileCount = 3;
	LHANDLE session = 0;
	CHECK(MAPISendMail(0, 0, &message, 0, 0) == 73);
	/* What the client does not have stays ours. */
	CHECK(MAPILogon(0, NULL, NULL, 0, 0, &session) == SUCCESS_SUCCESS && session);
	return 0;
}

int raven_entry(void)
{
	const char *command = GetCommandLineA();
	int result, length = GetModuleFileNameA(NULL, log_file, MAX_PATH);
	const int whole = lstrlenA(command);
	if (whole > 7 && !lstrcmpA(command + whole - 7, " client"))
		ExitProcess(use_client());
	while (length && log_file[length - 1] != '\\')
		--length;
	lstrcpyA(log_file + length, "mail.log");
	DeleteFileA(log_file);
	if (!(result = check_mail()) && !(result = check_files()) && !(result = check_rest()))
		result = check_client();
	ExitProcess(result);
}

#endif
