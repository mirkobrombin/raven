#include <windows.h>
#include <prsht.h>
#include <wincrypt.h>
#include <cryptuiapi.h>

/* The windows of cryptui.dll that show and choose certificates, answered by a thread that looks at them as a user would, and its wizards without
 * windows, which take certificates to files and back. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

/* Found by name, as not every toolchain has an import library for them. */
static __typeof__(CryptUIDlgViewCertificateW) *view;
static __typeof__(CryptUIDlgSelectCertificateFromStore) *choose;
static __typeof__(CryptUIWizExport) *export_to;
static __typeof__(CryptUIWizImport) *import_from;

struct answer {
	const WCHAR *title, *class_name;
	WORD button;
	/* The text of the window, or the row the user picks. */
	WCHAR text[2048];
	int row, rows;
};

static DWORD WINAPI reply(void *argument)
{
	struct answer *const answer = argument;
	HWND window = NULL, control;
	int turn;

	for (turn = 0; turn < 500 && !((window = FindWindowW(NULL, answer->title)) && IsWindowVisible(window)); ++turn)
		Sleep(10);
	if (!window)
		return 1;
	control = FindWindowExW(window, NULL, answer->class_name, NULL);
	if (answer->class_name[0] == L'E') {
		SendMessageW(control, WM_GETTEXT, ARRAYSIZE(answer->text), (LPARAM)answer->text);
	} else {
		answer->rows = (int)SendMessageW(control, LB_GETCOUNT, 0, 0);
		SendMessageW(control, LB_SETCURSEL, answer->row, 0);
	}
	PostMessageW(window, WM_COMMAND, answer->button, 0);
	return 0;
}

static HANDLE start(struct answer *answer) { return CreateThread(NULL, 0, reply, answer, 0, NULL); }

static void end(HANDLE thread)
{
	WaitForSingleObject(thread, INFINITE);
	CloseHandle(thread);
}

static BOOL contains(const WCHAR *text, const WCHAR *part)
{
	int at;

	for (; *text; ++text) {
		for (at = 0; part[at] && text[at] == part[at]; ++at)
			;
		if (!part[at])
			return TRUE;
	}
	return FALSE;
}

static const CERT_CONTEXT *make(const WCHAR *subject)
{
	CRYPT_KEY_PROV_INFO info = {(LPWSTR)L"raven-cryptui", NULL, PROV_RSA_AES, 0, 0, NULL, AT_KEYEXCHANGE};
	CRYPT_ALGORITHM_IDENTIFIER signature = {(LPSTR)szOID_RSA_SHA256RSA};
	BYTE name[256];
	CERT_NAME_BLOB blob = {sizeof name, name};

	if (!CertStrToNameW(X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, NULL, name, &blob.cbData, NULL))
		return NULL;
	return CertCreateSelfSignCertificate(0, &blob, 0, &info, &signature, NULL, NULL, NULL);
}
