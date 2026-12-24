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
