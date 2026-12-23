#include <windows.h>
#include <wincred.h>

/* The questions of credui.dll for a user name and a password, answered by a thread that finds the window as a user would, what is kept of the
 * answers, and the authentication buffers. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

struct answer {
	const WCHAR *title, *user, *password;
	BOOL save, seen;
	WCHAR shown[64];
};

/* Types into the first two edit controls, ticks the first check box and presses the button. */
static DWORD WINAPI reply(void *argument)
{
	struct answer *const answer = argument;
	HWND window = NULL, name, password, box;
	int turn;

	for (turn = 0; turn < 500 && !(window = FindWindowW(NULL, answer->title)); ++turn)
		Sleep(10);
	if (!window)
		return 1;
	/* The window is found before it is filled. */
	for (turn = 0; turn < 500 && !IsWindowVisible(window); ++turn)
		Sleep(10);
	name = FindWindowExW(window, NULL, L"Edit", NULL);
	password = FindWindowExW(window, name, L"Edit", NULL);
	SendMessageW(name, WM_GETTEXT, ARRAYSIZE(answer->shown), (LPARAM)answer->shown);
	answer->seen = TRUE;
	if (!answer->user) {
		PostMessageW(window, WM_COMMAND, IDCANCEL, 0);
		return 0;
	}
	SendMessageW(name, WM_SETTEXT, 0, (LPARAM)answer->user);
	SendMessageW(password, WM_SETTEXT, 0, (LPARAM)answer->password);
	if (answer->save && (box = FindWindowExW(window, NULL, L"Button", L"&Remember my password")))
		SendMessageW(box, BM_SETCHECK, BST_CHECKED, 0);
	PostMessageW(window, WM_COMMAND, IDOK, 0);
	return 0;
}

static HANDLE start(struct answer *answer) { return CreateThread(NULL, 0, reply, answer, 0, NULL); }

static void end(HANDLE thread)
{
	WaitForSingleObject(thread, INFINITE);
	CloseHandle(thread);
}

static int check_generic(void)
{
	static const WCHAR target[] = L"raven-credui-test";
	CREDUI_INFOW info = {sizeof info, NULL, L"Who are you?", L"Sign in 1", NULL};
	struct answer answer = {L"Sign in 1", L"mario", L"secret", TRUE};
	WCHAR user[64] = L"luigi", password[64] = L"";
	BOOL save = FALSE;
	CREDENTIALW *stored;
	HANDLE thread = start(&answer);
	const DWORD flags = CREDUI_FLAGS_GENERIC_CREDENTIALS | CREDUI_FLAGS_SHOW_SAVE_CHECK_BOX | CREDUI_FLAGS_EXPECT_CONFIRMATION;

	CHECK(CredUIPromptForCredentialsW(&info, target, NULL, 0, user, 64, password, 64, &save, flags) == ERROR_SUCCESS);
	end(thread);
	CHECK(answer.seen && !lstrcmpW(answer.shown, L"luigi") && save && !lstrcmpW(user, L"mario") && !lstrcmpW(password, L"secret"));
	/* Nothing is kept before the program says it was right, and then it is given without a question. */
	CHECK(!CredReadW(target, CRED_TYPE_GENERIC, 0, &stored));
	CHECK(CredUIConfirmCredentialsW(target, TRUE) == ERROR_SUCCESS && CredUIConfirmCredentialsW(target, TRUE) == ERROR_NOT_FOUND);
	user[0] = password[0] = 0;
	CHECK(CredUIPromptForCredentialsW(&info, target, NULL, 0, user, 64, password, 64, &save, flags) == ERROR_SUCCESS);
	CHECK(!lstrcmpW(user, L"mario") && !lstrcmpW(password, L"secret"));
	/* After a refusal it is asked again, and the user may give up. */
	answer = (struct answer){L"Sign in 1"};
	thread = start(&answer);
	CHECK(CredUIPromptForCredentialsW(&info, target, NULL, ERROR_LOGON_FAILURE, user, 64, password, 64, &save, flags) == ERROR_CANCELLED);
	end(thread);
	CHECK(answer.seen && CredDeleteW(target, CRED_TYPE_GENERIC, 0));
	CHECK(CredUIPromptForCredentialsW(&info, NULL, NULL, 0, user, 64, password, 64, &save, flags) == ERROR_INVALID_PARAMETER);
	return 0;
}
