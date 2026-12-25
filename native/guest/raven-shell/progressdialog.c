/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the window that shows how far a long operation is (CLSID_ProgressDialog). It lives on a thread of its own, so
 * that it answers while the program works; what the program says is kept under a lock and the window is asked to show it. */
#include "object.h"

#define MARGIN 11
#define LINES 3
#define WM_SHOW_STATE (WM_APP + 1)
#define WM_FINISH (WM_APP + 2)

enum { ID_BAR = 100, ID_LINE = 110 };

typedef struct {
	Object object;
	Face face, place;
	SRWLOCK lock;
	HWND window, owner;
	HANDLE thread, ready;
	DWORD flags;
	ULONGLONG done, total, started, paused, waited;
	WCHAR title[128], lines[LINES][MAX_PATH], refusal[MAX_PATH];
	BOOL compact[LINES], cancelled;
} Progress;

#define SELF(face) OBJECT_OF(Progress, face)

/* ---- the window ---- */

static void place_parts(HWND window)
{
	RECT client;
	GetClientRect(window, &client);
	const int width = client.right - 2 * MARGIN;
	for (int line = 0; line < 2; ++line)
		MoveWindow(GetDlgItem(window, ID_LINE + line), MARGIN, MARGIN + line * 18, width, 16, TRUE);
	MoveWindow(GetDlgItem(window, ID_BAR), MARGIN, MARGIN + 42, width, 16, TRUE);
	MoveWindow(GetDlgItem(window, ID_LINE + 2), MARGIN, MARGIN + 66, width, 16, TRUE);
	MoveWindow(GetDlgItem(window, IDCANCEL), client.right - MARGIN - 80, client.bottom - MARGIN - 24, 80, 24, TRUE);
}

static void make_parts(const Progress *self, HWND window)
{
	const HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(window, GWLP_HINSTANCE);
	const HFONT font = GetStockObject(DEFAULT_GUI_FONT);
	const DWORD bar = self->flags & PROGDLG_NOPROGRESSBAR ? 0 : self->flags & PROGDLG_MARQUEEPROGRESS ? WS_VISIBLE | PBS_MARQUEE : WS_VISIBLE;
	for (int line = 0; line < LINES; ++line)
		CreateWindowExW(0, L"Static", L"", WS_CHILD | WS_VISIBLE | SS_NOPREFIX, 0, 0, 0, 0, window, (HMENU)(INT_PTR)(ID_LINE + line), instance, NULL);
	CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD | bar, 0, 0, 0, 0, window, (HMENU)ID_BAR, instance, NULL);
	if (!(self->flags & PROGDLG_NOCANCEL))
		CreateWindowExW(0, L"Button", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0, window, (HMENU)IDCANCEL, instance, NULL);
	for (HWND part = GetWindow(window, GW_CHILD); part; part = GetWindow(part, GW_HWNDNEXT))
		SendMessageW(part, WM_SETFONT, (WPARAM)font, FALSE);
	SendDlgItemMessageW(window, ID_BAR, PBM_SETRANGE32, 0, 1000);
	if (self->flags & PROGDLG_MARQUEEPROGRESS)
		SendDlgItemMessageW(window, ID_BAR, PBM_SETMARQUEE, TRUE, 50);
	place_parts(window);
}

/* What is left, by how long the part that is done took. */
static void describe_time(const Progress *self, WCHAR *out, UINT capacity)
{
	const ULONGLONG now = self->paused ? self->paused : GetTickCount64(), spent = now - self->started - self->waited;
	ULONGLONG left;
	if (!self->total || self->done < self->total / 100 || !self->done || spent < 2000) {
		lstrcpynW(out, L"Calculating time remaining...", (int)capacity);
		return;
	}
	left = (ULONGLONG)((double)spent * (double)(self->total - min(self->done, self->total)) / (double)self->done / 1000) + 1;
	if (left < 60)
		wnsprintfW(out, capacity, L"About %u seconds remaining", (UINT)left);
	else if (left < 5400)
		wnsprintfW(out, capacity, L"About %u minutes remaining", (UINT)((left + 30) / 60));
	else
		wnsprintfW(out, capacity, L"About %u hours remaining", (UINT)((left + 1800) / 3600));
}

static void show_text(HWND part, const WCHAR *text)
{
	WCHAR shown[MAX_PATH];
	GetWindowTextW(part, shown, MAX_PATH);
	if (lstrcmpW(shown, text))
		SetWindowTextW(part, text);
}

static void show_state(Progress *self)
{
	WCHAR title[128], lines[LINES][MAX_PATH];
	BOOL compact[LINES];
	int filled;
	AcquireSRWLockShared(&self->lock);
	lstrcpynW(title, self->title, ARRAYSIZE(title));
	memcpy(lines, self->lines, sizeof lines);
	memcpy(compact, self->compact, sizeof compact);
	if (self->cancelled && self->refusal[0]) {
		lstrcpynW(lines[2], self->refusal, MAX_PATH);
		lines[0][0] = lines[1][0] = 0;
	} else if ((self->flags & PROGDLG_AUTOTIME) && !(self->flags & PROGDLG_NOTIME)) {
		describe_time(self, lines[2], MAX_PATH);
	}
	filled = self->total ? (int)((double)min(self->done, self->total) * 1000 / (double)self->total) : 0;
	ReleaseSRWLockShared(&self->lock);
	show_text(self->window, title);
	for (int line = 0; line < LINES; ++line) {
		const HWND part = GetDlgItem(self->window, ID_LINE + line);
		if (compact[line]) {
			RECT room;
			const HDC dc = GetDC(part);
			const HGDIOBJ font = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
			GetClientRect(part, &room);
			PathCompactPathW(dc, lines[line], (UINT)room.right);
			SelectObject(dc, font);
			ReleaseDC(part, dc);
		}
		show_text(part, lines[line]);
	}
	if (!(self->flags & PROGDLG_MARQUEEPROGRESS))
		SendDlgItemMessageW(self->window, ID_BAR, PBM_SETPOS, (WPARAM)filled, 0);
}

static LRESULT CALLBACK progress_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	Progress *const self = (Progress *)GetWindowLongPtrW(window, GWLP_USERDATA);
	switch (message) {
	case WM_COMMAND:
		if (LOWORD(wparam) != IDCANCEL)
			break;
		/* fall through */
	case WM_CLOSE:
		if (self->flags & PROGDLG_NOCANCEL)
			return 0;
		self->cancelled = TRUE;
		EnableWindow(GetDlgItem(window, IDCANCEL), FALSE);
		show_state(self);
		return 0;
	case WM_SHOW_STATE:
	case WM_TIMER:
		show_state(self);
		return 0;
	case WM_SIZE:
		place_parts(window);
		return 0;
	case WM_FINISH:
		DestroyWindow(window);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static DWORD CALLBACK progress_thread(void *context)
{
	Progress *const self = context;
	const INITCOMMONCONTROLSEX controls = {sizeof controls, ICC_PROGRESS_CLASS};
	BOOL (WINAPI *start)(const INITCOMMONCONTROLSEX *) = (void *)GetProcAddress(LoadLibraryW(L"comctl32.dll"), "InitCommonControlsEx");
	const WNDCLASSEXW class = {sizeof class, 0, progress_proc, 0, 0, GetModuleHandleW(NULL), NULL, LoadCursorW(NULL, (LPCWSTR)IDC_ARROW),
		(HBRUSH)(COLOR_BTNFACE + 1), NULL, L"RavenProgressDialog", NULL};
	const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | (self->flags & PROGDLG_NOMINIMIZE ? 0 : WS_MINIMIZEBOX);
	RECT frame = {0, 0, 420, 150}, screen;
	MSG message;
	if (start)
		start(&controls);
	RegisterClassExW(&class);
	AdjustWindowRect(&frame, style, FALSE);
	SystemParametersInfoW(SPI_GETWORKAREA, 0, &screen, 0);
	const int width = frame.right - frame.left, height = frame.bottom - frame.top;
	self->window = CreateWindowExW(WS_EX_DLGMODALFRAME, class.lpszClassName, self->title, style, (screen.left + screen.right - width) / 2,
		(screen.top + screen.bottom - height) / 2, width, height, self->owner, NULL, class.hInstance, NULL);
	if (self->window) {
		SetWindowLongPtrW(self->window, GWLP_USERDATA, (LONG_PTR)self);
		make_parts(self, self->window);
		show_state(self);
		if (self->owner && (self->flags & PROGDLG_MODAL))
			EnableWindow(self->owner, FALSE);
		ShowWindow(self->window, SW_SHOWNORMAL);
		SetTimer(self->window, 1, 1000, NULL);
	}
	SetEvent(self->ready);
	while (self->window && GetMessageW(&message, NULL, 0, 0) > 0)
		if (!IsDialogMessageW(self->window, &message)) {
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
	if (self->owner && (self->flags & PROGDLG_MODAL)) {
		EnableWindow(self->owner, TRUE);
		SetForegroundWindow(self->owner);
	}
	return 0;
}

/* ---- the methods ---- */

static void refresh(const Progress *self)
{
	if (self->window)
		PostMessageW(self->window, WM_SHOW_STATE, 0, 0);
}

static HRESULT STDMETHODCALLTYPE progress_start(IProgressDialog *face, HWND owner, IUnknown *modeless, DWORD flags, LPCVOID reserved)
{
	Progress *const self = SELF(face);
	if (self->thread)
		return S_FALSE;
	self->owner = owner ? GetAncestor(owner, GA_ROOT) : NULL;
	self->flags = flags;
	self->cancelled = FALSE;
	self->started = GetTickCount64();
	self->paused = self->waited = 0;
	if (!(self->ready = CreateEventW(NULL, TRUE, FALSE, NULL)))
		return HRESULT_FROM_WIN32(GetLastError());
	if ((self->thread = CreateThread(NULL, 0, progress_thread, self, 0, NULL)))
		WaitForSingleObject(self->ready, INFINITE);
	CloseHandle(self->ready);
	return self->thread ? S_OK : E_FAIL;
}

/* The window's thread may send messages to an owner on this one while it ends, so those are answered meanwhile. */
static HRESULT STDMETHODCALLTYPE progress_stop(IProgressDialog *face)
{
	Progress *const self = SELF(face);
	MSG message;
	if (!self->thread)
		return S_OK;
	PostMessageW(self->window, WM_FINISH, 0, 0);
	while (MsgWaitForMultipleObjects(1, &self->thread, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
		PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
	CloseHandle(self->thread);
	self->thread = NULL;
	self->window = NULL;
	return S_OK;
}

static HRESULT keep(Progress *self, WCHAR *place, UINT capacity, const WCHAR *text)
{
	AcquireSRWLockExclusive(&self->lock);
	lstrcpynW(place, text ? text : L"", (int)capacity);
	ReleaseSRWLockExclusive(&self->lock);
	refresh(self);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE progress_title(IProgressDialog *face, PCWSTR title)
{
	return keep(SELF(face), SELF(face)->title, ARRAYSIZE(SELF(face)->title), title);
}

/* Windows shows no animation either since Vista. */
static HRESULT STDMETHODCALLTYPE progress_animation(IProgressDialog *face, HINSTANCE module, UINT identifier) { return S_OK; }
static WINBOOL STDMETHODCALLTYPE progress_cancelled(IProgressDialog *face) { return SELF(face)->cancelled; }

static HRESULT STDMETHODCALLTYPE progress_set_wide(IProgressDialog *face, ULONGLONG done, ULONGLONG total)
{
	Progress *const self = SELF(face);
	AcquireSRWLockExclusive(&self->lock);
	self->done = done;
	self->total = total;
	ReleaseSRWLockExclusive(&self->lock);
	refresh(self);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE progress_set(IProgressDialog *face, DWORD done, DWORD total) { return progress_set_wide(face, done, total); }

static HRESULT STDMETHODCALLTYPE progress_line(IProgressDialog *face, DWORD line, PCWSTR text, WINBOOL compact, LPCVOID reserved)
{
	Progress *const self = SELF(face);
	if (line < 1 || line > LINES)
		return E_INVALIDARG;
	/* The last line is the window's own when it tells the time. */
	if (line == LINES && (self->flags & PROGDLG_AUTOTIME))
		return S_OK;
	self->compact[line - 1] = compact;
	return keep(self, self->lines[line - 1], MAX_PATH, text);
}

static HRESULT STDMETHODCALLTYPE progress_refusal(IProgressDialog *face, PCWSTR text, LPCVOID reserved)
{
	return keep(SELF(face), SELF(face)->refusal, MAX_PATH, text);
}

static HRESULT STDMETHODCALLTYPE progress_timer(IProgressDialog *face, DWORD action, LPCVOID reserved)
{
	Progress *const self = SELF(face);
	const ULONGLONG now = GetTickCount64();
	AcquireSRWLockExclusive(&self->lock);
	if (action == PDTIMER_RESET) {
		self->started = now;
		self->paused = self->waited = 0;
	} else if (action == PDTIMER_PAUSE && !self->paused) {
		self->paused = now;
	} else if (action == PDTIMER_RESUME && self->paused) {
		self->waited += now - self->paused;
		self->paused = 0;
	}
	ReleaseSRWLockExclusive(&self->lock);
	return action >= PDTIMER_RESET && action <= PDTIMER_RESUME ? S_OK : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE place_window(IOleWindow *face, HWND *window)
{
	if (!window)
		return E_POINTER;
	*window = SELF(face)->window;
	return *window ? S_OK : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE place_help(IOleWindow *face, WINBOOL enter) { return E_NOTIMPL; }

/* The header leaves the methods of IUnknown out of this table. */
static const struct {
	void *unknown[3];
	IProgressDialogVtbl own;
} progress_methods = {{UNKNOWN_METHODS}, {progress_start, progress_stop, progress_title, progress_animation,
	progress_cancelled, progress_set, progress_set_wide, progress_line, progress_refusal, progress_timer}};
static const IOleWindowVtbl place_methods = {UNKNOWN_METHODS, place_window, place_help};
static const FaceEntry progress_faces[] = {FACE(Progress, face, IID_IProgressDialog, progress_methods),
	FACE(Progress, place, IID_IOleWindow, place_methods), NO_FACE};

static void progress_end(Object *object)
{
	progress_stop((IProgressDialog *)&((Progress *)object)->face);
}

HRESULT raven_make_progress_dialog(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Progress), progress_faces, progress_end), iid, out);
}
