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

static int check_windows(const CERT_CONTEXT *first, const CERT_CONTEXT *second)
{
	static struct answer look = {L"Look at this", L"Edit", IDCANCEL}, pick = {L"Pick one", L"ListBox", IDOK, L"", 1};
	const HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
	CRYPTUI_VIEWCERTIFICATE_STRUCTW info = {0};
	const CERT_CONTEXT *chosen, *row;
	HANDLE thread;

	info.dwSize = sizeof info;
	info.dwFlags = CRYPTUI_ACCEPT_DECLINE_STYLE;
	info.szTitle = look.title;
	info.pCertContext = first;
	thread = start(&look);
	CHECK(!view(&info, NULL) && GetLastError() == ERROR_CANCELLED);
	end(thread);
	CHECK(contains(look.text, L"Raven One") && contains(look.text, L"is not trusted") && contains(look.text, L"Thumbprint: "));
	CHECK(CertAddCertificateContextToStore(store, first, CERT_STORE_ADD_NEW, NULL) && CertAddCertificateContextToStore(store, second, CERT_STORE_ADD_NEW, NULL));
	row = CertEnumCertificatesInStore(store, CertEnumCertificatesInStore(store, NULL));
	thread = start(&pick);
	chosen = choose(store, NULL, pick.title, NULL, 0, 0, NULL);
	end(thread);
	CHECK(pick.rows == 2 && chosen && CertCompareCertificate(X509_ASN_ENCODING, chosen->pCertInfo, row->pCertInfo));
	CertFreeCertificateContext(chosen);
	pick.button = IDCANCEL;
	thread = start(&pick);
	CHECK(!choose(store, NULL, pick.title, NULL, 0, 0, NULL));
	end(thread);
	CHECK(!choose(NULL, NULL, NULL, NULL, 0, 0, NULL) && GetLastError() == ERROR_INVALID_PARAMETER);
	CertFreeCertificateContext(row);
	CertCloseStore(store, 0);
	return 0;
}

static int check_files(const CERT_CONTEXT *certificate)
{
	static const DWORD formats[] = {CRYPTUI_WIZ_EXPORT_FORMAT_DER, CRYPTUI_WIZ_EXPORT_FORMAT_BASE64, CRYPTUI_WIZ_EXPORT_FORMAT_PKCS7, CRYPTUI_WIZ_EXPORT_FORMAT_PFX};
	CRYPTUI_WIZ_EXPORT_INFO what = {0};
	CRYPTUI_WIZ_EXPORT_CERTCONTEXT_INFO how = {0};
	CRYPTUI_WIZ_IMPORT_SRC_INFO from = {0};
	WCHAR path[MAX_PATH];
	HCERTSTORE store;
	DWORD index, size;

	GetTempPathW(MAX_PATH, path);
	lstrcatW(path, L"raven-cryptui.bin");
	what.dwSize = sizeof what;
	what.pwszExportFileName = path;
	what.dwSubjectChoice = CRYPTUI_WIZ_EXPORT_CERT_CONTEXT;
	what.pCertContext = certificate;
	how.dwSize = sizeof how;
	how.pwszPassword = L"secret";
	how.fExportPrivateKeys = TRUE;
	from.dwSize = sizeof from;
	from.dwSubjectChoice = CRYPTUI_WIZ_IMPORT_SUBJECT_FILE;
	from.pwszFileName = path;
	from.pwszPassword = L"secret";
	for (index = 0; index < ARRAYSIZE(formats); ++index) {
		const CERT_CONTEXT *read;

		how.dwExportFormat = formats[index];
		CHECK(export_to(CRYPTUI_WIZ_NO_UI, NULL, NULL, &what, &how));
		store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
		CHECK(import_from(CRYPTUI_WIZ_NO_UI, NULL, NULL, &from, store));
		read = CertEnumCertificatesInStore(store, NULL);
		CHECK(read && CertCompareCertificate(X509_ASN_ENCODING, read->pCertInfo, certificate->pCertInfo));
		/* Only the last form takes the key along. */
		size = 0;
		CHECK(CertGetCertificateContextProperty(read, CERT_KEY_PROV_INFO_PROP_ID, NULL, &size) == (formats[index] == CRYPTUI_WIZ_EXPORT_FORMAT_PFX));
		CertFreeCertificateContext(read);
		CertCloseStore(store, 0);
	}
	from.pwszPassword = L"wrong";
	CHECK(!import_from(CRYPTUI_WIZ_NO_UI, NULL, NULL, &from, NULL) && GetLastError() == ERROR_INVALID_PASSWORD);
	DeleteFileW(path);
	CHECK(!import_from(CRYPTUI_WIZ_NO_UI, NULL, NULL, &from, NULL) && GetLastError() == ERROR_FILE_NOT_FOUND);
	return 0;
}

/* Without a store of the program's, a certificate of nobody known goes to those of other people. */
static int check_place(const CERT_CONTEXT *certificate)
{
	const CERT_CONTEXT *const bare = CertCreateCertificateContext(X509_ASN_ENCODING, certificate->pbCertEncoded, certificate->cbCertEncoded), *found;
	CRYPTUI_WIZ_IMPORT_SRC_INFO from = {0};
	HCERTSTORE store;

	from.dwSize = sizeof from;
	from.dwSubjectChoice = CRYPTUI_WIZ_IMPORT_SUBJECT_CERT_CONTEXT;
	from.pCertContext = bare;
	CHECK(bare && import_from(CRYPTUI_WIZ_NO_UI, NULL, NULL, &from, NULL));
	store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_CURRENT_USER, L"AddressBook");
	found = CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, bare, NULL);
	CHECK(found && CertDeleteCertificateFromStore(found));
	CertCloseStore(store, 0);
	CertFreeCertificateContext(bare);
	return 0;
}

int raven_entry(void)
{
	const CERT_CONTEXT *const first = make(L"CN=Raven One"), *const second = make(L"CN=Raven Two");
	const HMODULE library = LoadLibraryW(L"cryptui.dll");
	int line;

	CHECK(first && second && library);
	view = (void *)GetProcAddress(library, "CryptUIDlgViewCertificateW");
	choose = (void *)GetProcAddress(library, "CryptUIDlgSelectCertificateFromStore");
	export_to = (void *)GetProcAddress(library, "CryptUIWizExport");
	import_from = (void *)GetProcAddress(library, "CryptUIWizImport");
	CHECK(view && choose && export_to && import_from);
	line = check_windows(first, second);
	if (!line)
		line = check_files(first);
	return line ? line : check_place(second);
}
