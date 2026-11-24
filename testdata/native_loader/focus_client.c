#define WIN32_LEAN_AND_MEAN
#define UNICODE
#include <windows.h>

static HWND first,second;
static char events[256];
static unsigned count;
/* WM_ACTIVATEAPP each window received, by its wParam; whether one named this thread as the other one, or came after the window
 * it announces was activated. */
static unsigned app[2][2];
static int app_wrong;
/* A window created while keeping is set makes a control in WM_CREATE and puts the focus on it in WM_ACTIVATE, without DefWindowProc.
 * While swallowing is set, WM_ACTIVATE returns 0 without DefWindowProc; set to 2, it disables the window first. */
static int keeping,swallowing;
static HWND kept;
__declspec(dllexport) volatile unsigned phase;

static char tag(HWND window)
{
	return !window ? '0' : window==first ? '1' : window==second ? '2' : '3';
}

static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wparam,LPARAM lparam)
{
	char event=message==WM_SETFOCUS ? 'A' : message==WM_KILLFOCUS ? 'B' :
		message==WM_ACTIVATE ? 'C' : message==WM_NCACTIVATE ? 'D' : message==WM_DESTROY ? 'E' : 0;
	if (message==WM_ACTIVATEAPP && (window==first || window==second)) {
		++app[window==second][wparam!=0];
		if ((DWORD)lparam==GetCurrentThreadId())
			app_wrong=1;
	}
	if (message==WM_NCACTIVATE && wparam && !app[0][1] && !app[1][1])
		app_wrong=1;
	if (event && count+4<=sizeof(events)) {
		events[count++]=event; events[count++]=tag(GetFocus()); events[count++]=tag(GetActiveWindow());
		events[count++]=tag(event=='A' || event=='B' ? (HWND)wparam : event=='E' ? window : (HWND)lparam);
	}
	if (message==WM_CREATE && keeping) {
		keeping=0;
		kept=CreateWindowExW(0,L"RavenFocusContract",L"kept",WS_CHILD|WS_VISIBLE,0,0,8,8,window,NULL,GetModuleHandleW(NULL),NULL);
	}
	if (message==WM_ACTIVATE && LOWORD(wparam) && kept && GetParent(kept)==window) { SetFocus(kept); return 0; }
	if (message==WM_ACTIVATE && LOWORD(wparam) && swallowing) { if (swallowing>1) EnableWindow(window,FALSE); return 0; }
	return DefWindowProcW(window,message,wparam,lparam);
}

int raven_entry(void)
{
	HINSTANCE instance=GetModuleHandleW(NULL);
	WNDCLASSEXW definition={0}; definition.cbSize=sizeof(definition); definition.hInstance=instance;
	definition.lpfnWndProc=procedure; definition.lpszClassName=L"RavenFocusContract";
	ATOM atom=RegisterClassExW(&definition);
	if (!atom) return 1;
	first=CreateWindowExW(0,MAKEINTATOM(atom),L"first",WS_POPUP,12,23,32,32,NULL,NULL,instance,NULL);
	second=CreateWindowExW(0,MAKEINTATOM(atom),L"second",WS_POPUP,-10,-20,40,50,NULL,NULL,instance,NULL);
	if (!first || !second || GetFocus() || GetActiveWindow()) return 2;
	RECT rect;
	if (!GetClientRect(second,&rect) || rect.left || rect.top || rect.right!=40 || rect.bottom!=50) return 3;
	if (!GetWindowRect(second,&rect) || rect.left!=-10 || rect.top!=-20 || rect.right!=30 || rect.bottom!=30) return 4;
	if (SetFocus(first)!=first || GetFocus()!=first || GetActiveWindow()!=first) return 5;
	/* The thread became active: both its top-level windows hear it, hidden or not, before the first one is activated. */
	if (app[0][1]!=1 || app[1][1]!=1 || app[0][0] || app[1][0]) return 16;
	unsigned before=count;
	if (SetFocus(first)!=first || count!=before) return 6;
	if (SetFocus(second)!=second || GetFocus()!=second || GetActiveWindow()!=second) return 7;
	if (SetFocus(NULL)!=second || GetFocus() || GetActiveWindow()!=second) return 8;
	if (SetFocus(first)!=first || !DestroyWindow(first) || GetFocus() || GetActiveWindow()) return 9;
	/* Moving between its own windows says nothing; losing the last active one tells every top-level window of the thread. */
	if (app[0][1]!=1 || app[1][1]!=1 || app[0][0]!=1 || app[1][0]!=1) return 17;
	if (!DestroyWindow(second)) return 10;
	static const char expected[]="D010C010A110D112C112D121C121B222A221B020D021C021D012C012A110D110C110B000E001E002";
	if (count!=sizeof(expected)-1) return 11;
	for (unsigned index=0;index<count;++index) if (events[index]!=expected[index]) return 12;
	SetLastError(0);
	if (SetFocus(first) || GetLastError()!=ERROR_INVALID_WINDOW_HANDLE || GetFocus() || GetActiveWindow()) return 13;
	SetLastError(0);
	if (GetClientRect(first,&rect) || GetLastError()!=ERROR_INVALID_WINDOW_HANDLE) return 14;
	/* A window made visible at creation that never activates, or that is disabled, leaves the activation and the keyboard where they
	 * are, here nowhere. The first top-level window made visible at creation is shown as ShowWindow(SW_SHOW) shows it: active, with
	 * the keyboard. */
	HWND passive=CreateWindowExW(WS_EX_NOACTIVATE,MAKEINTATOM(atom),L"passive",WS_POPUP|WS_VISIBLE,0,0,32,32,NULL,NULL,instance,NULL);
	if (!passive || GetFocus() || GetActiveWindow()) return 19;
	HWND disabled=CreateWindowExW(0,MAKEINTATOM(atom),L"disabled",WS_POPUP|WS_VISIBLE|WS_DISABLED,0,0,32,32,NULL,NULL,instance,NULL);
	if (!disabled || GetFocus() || GetActiveWindow()) return 22;
	HWND shown=CreateWindowExW(0,MAKEINTATOM(atom),L"shown",WS_POPUP|WS_VISIBLE,0,0,32,32,NULL,NULL,instance,NULL);
	if (!shown || GetFocus()!=shown || GetActiveWindow()!=shown) return 20;
	if (!DestroyWindow(passive) || !DestroyWindow(disabled) || !DestroyWindow(shown)) return 21;
	/* The focus that the WM_ACTIVATE handler gave a control stays there. */
	keeping=1;
	HWND keeper=CreateWindowExW(0,MAKEINTATOM(atom),L"keeper",WS_POPUP|WS_VISIBLE,0,0,32,32,NULL,NULL,instance,NULL);
	if (!keeper || !kept || GetActiveWindow()!=keeper || GetFocus()!=kept) return 23;
	if (!DestroyWindow(keeper)) return 24;
	/* A WM_ACTIVATE handler that sets no focus does not leave the keyboard nowhere: the window takes it. */
	swallowing=1;
	HWND quiet=CreateWindowExW(0,MAKEINTATOM(atom),L"quiet",WS_POPUP|WS_VISIBLE,0,0,32,32,NULL,NULL,instance,NULL);
	swallowing=0;
	if (!quiet || GetActiveWindow()!=quiet || GetFocus()!=quiet) return 25;
	if (!DestroyWindow(quiet)) return 26;
	/* Unless the handler disabled the window: a disabled window cannot have the keyboard. */
	swallowing=2;
	HWND numb=CreateWindowExW(0,MAKEINTATOM(atom),L"numb",WS_POPUP|WS_VISIBLE,0,0,32,32,NULL,NULL,instance,NULL);
	swallowing=0;
	if (!numb || GetFocus()) return 27;
	if (!DestroyWindow(numb)) return 28;
	/* Nor a window created minimized: it is activated without the keyboard. */
	HWND iconic=CreateWindowExW(0,MAKEINTATOM(atom),L"iconic",WS_POPUP|WS_VISIBLE|WS_MINIMIZE,0,0,32,32,NULL,NULL,instance,NULL);
	if (!iconic || GetFocus()) return 29;
	if (!DestroyWindow(iconic)) return 30;
	if (!UnregisterClassW(MAKEINTATOM(atom),instance)) return 15;
	if (app_wrong) return 18;
	phase=1;
	return 0;
}
