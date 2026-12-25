/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the small windows and programs the shell opens for others, the counts of unread mail it keeps, and folders and
 * lists put together. */
#include "items.h"
#include <commdlg.h>

/* ---- windows ---- */

/* "title#line" names the program and what stands above its own text. */
int WINAPI ShellAboutW(HWND window, LPCWSTR about, LPCWSTR other, HICON icon)
{
	WCHAR title[256], line[256] = L"", text[1024];
	lstrcpynW(title, about ? about : L"", ARRAYSIZE(title));
	WCHAR *const split = StrChrW(title, '#');
	if (split) {
		lstrcpynW(line, split + 1, ARRAYSIZE(line));
		*split = 0;
	}
	lstrcpynW(text, *line ? line : title, ARRAYSIZE(line));
	if (other) {
		lstrcatW(text, L"\n\n");
		lstrcpynW(text + lstrlenW(text), other, ARRAYSIZE(text) - lstrlenW(text));
	}
	return MessageBoxW(window, text, title, MB_OK | (icon ? 0 : MB_ICONINFORMATION)) != 0;
}

static WCHAR *widened(LPCSTR text, WCHAR *out, int room)
{
	out[0] = 0;
	if (!text)
		return NULL;
	MultiByteToWideChar(CP_ACP, 0, text, -1, out, room);
	out[room - 1] = 0;
	return out;
}

int WINAPI ShellAboutA(HWND window, LPCSTR about, LPCSTR other, HICON icon)
{
	WCHAR title[512], text[512];
	return ShellAboutW(window, widened(about, title, ARRAYSIZE(title)), widened(other, text, ARRAYSIZE(text)), icon);
}

/* What rundll32.exe is told to open: a page of the control panel, or a file whose program is still to be chosen. */
void WINAPI Control_RunDLLW(HWND window, HINSTANCE module, LPCWSTR command, int show)
{
	HINSTANCE (WINAPI *run)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT) = raven_system_call("ShellExecuteW");
	if (run)
		run(window, NULL, L"control.exe", command && *command ? command : NULL, NULL, show);
}

void WINAPI Control_RunDLLA(HWND window, HINSTANCE module, LPCSTR command, int show)
{
	WCHAR wide[1024];
	Control_RunDLLW(window, module, widened(command, wide, ARRAYSIZE(wide)), show);
}

#undef Control_RunDLL
void WINAPI Control_RunDLL(HWND window, HINSTANCE module, LPCSTR command, int show) { Control_RunDLLA(window, module, command, show); }

void WINAPI OpenAs_RunDLLW(HWND window, HINSTANCE module, LPCWSTR file, int show)
{
	const OPENASINFO request = {file, NULL, OAIF_ALLOW_REGISTRATION | OAIF_EXEC};
	SHOpenWithDialog(window, &request);
}

void WINAPI OpenAs_RunDLLA(HWND window, HINSTANCE module, LPCSTR file, int show)
{
	WCHAR wide[MAX_PATH];
	OpenAs_RunDLLW(window, module, widened(file, wide, ARRAYSIZE(wide)), show);
}

#undef OpenAs_RunDLL
void WINAPI OpenAs_RunDLL(HWND window, HINSTANCE module, LPCSTR file, int show) { OpenAs_RunDLLA(window, module, file, show); }

int WINAPI RestartDialogEx(HWND window, PCWSTR prompt, DWORD how, DWORD reason)
{
	WCHAR text[1024];
	lstrcpynW(text, prompt ? prompt : L"", ARRAYSIZE(text) - 64);
	lstrcatW(text, how & (EWX_SHUTDOWN | EWX_POWEROFF) ? L"Do you want to shut down now?" : L"Do you want to restart your computer now?");
	const int answer = MessageBoxW(window, text, L"System Settings Change", MB_YESNO | MB_ICONQUESTION);
	if (answer == IDYES)
		ExitWindowsEx(how, reason);
	return answer;
}

int WINAPI RestartDialog(HWND window, PCWSTR prompt, DWORD how) { return RestartDialogEx(window, prompt, how, 0); }

BOOL WINAPI GetFileNameFromBrowse(HWND window, PWSTR path, UINT room, PCWSTR folder, PCWSTR extension, PCWSTR filters, PCWSTR title)
{
	OPENFILENAMEW request = {.lStructSize = sizeof request, .hwndOwner = window, .lpstrFile = path, .nMaxFile = room, .lpstrInitialDir = folder,
		.lpstrDefExt = extension, .lpstrFilter = filters, .lpstrTitle = title,
		.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR};
	return GetOpenFileNameW(&request);
}
