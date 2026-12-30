/* A window of one process that lies in a window of another and is drawn with Direct3D 11, as the page of a browser engine is. The program
 * starts itself again with its window's handle; the second process presents a green swap chain in a child it makes there, then a blue one
 * of another size once it is told to, and the first finds the pixels in its own window. Returns the number of the first check that failed,
 * those of the second process above 100. */
#define COBJMACROS
#define CINTERFACE
#define INITGUID
#include <windows.h>
#include <d3d11.h>

static const wchar_t outer_class[] = L"RavenDrawOuter", guest_class[] = L"RavenDrawGuest";
static HWND outer, guest;
/* Set by the second process once its window is gone, and once it has let go of Direct3D. */
static HANDLE left, released;
static IDXGISwapChain *chain;
static ID3D11Device *device;
static ID3D11DeviceContext *context;
static float color[4] = {0, 1, 0, 1};

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_APP + 1) {
		color[1] = 0;
		color[2] = 1;
		return 1;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static void pump(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	Sleep(2);
}

static int present(void)
{
	ID3D11Texture2D *picture;
	ID3D11RenderTargetView *target;
	HRESULT status;
	if (FAILED(IDXGISwapChain_GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&picture)))
		return 110;
	status = ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)picture, NULL, &target);
	ID3D11Texture2D_Release(picture);
	if (FAILED(status))
		return 111;
	ID3D11DeviceContext_ClearRenderTargetView(context, target, color);
	ID3D11RenderTargetView_Release(target);
	return SUCCEEDED(IDXGISwapChain_Present(chain, 0, 0)) ? 0 : 112;
}

static int run_guest(HWND parent)
{
	DXGI_SWAP_CHAIN_DESC about = {{60, 40, {0, 0}, DXGI_FORMAT_B8G8R8A8_UNORM}, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 1};
	int failed = 0, width = 60;
	guest = CreateWindowExW(0, guest_class, L"", WS_CHILD | WS_VISIBLE, 20, 10, 60, 40, parent, NULL, GetModuleHandleW(NULL), NULL);
	if (!guest)
		return 101;
	about.OutputWindow = guest;
	about.Windowed = TRUE;
	if (FAILED(D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &about, &chain, &device, NULL,
			&context)))
		return 102;
	while (IsWindow(guest) && !failed) {
		RECT client;
		if (!GetClientRect(guest, &client))
			break;
		if (client.right != width) {
			width = client.right;
			ID3D11DeviceContext_ClearState(context);
			if (FAILED(IDXGISwapChain_ResizeBuffers(chain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0)))
				return 103;
		}
		failed = present();
		pump();
	}
	if (IsWindow(guest))
		return failed;
	SetEvent(left);
	ID3D11DeviceContext_ClearState(context);
	IDXGISwapChain_Release(chain);
	ID3D11DeviceContext_Release(context);
	ID3D11Device_Release(device);
	SetEvent(released);
	return 0;
}

static int wait_color(int x, int y, COLORREF wanted)
{
	COLORREF pixel = CLR_INVALID;
	int rounds;
	for (rounds = 0; rounds < 6000 && pixel != wanted; ++rounds) {
		const HDC dc = GetDC(outer);
		pump();
		pixel = GetPixel(dc, x, y);
		ReleaseDC(outer, dc);
	}
	return pixel == wanted;
}

static int run_outer(HANDLE process)
{
	HWND inside;
	int rounds;
	if (!wait_color(50, 30, RGB(0, 255, 0)))
		return 10;
	if (!wait_color(19, 30, RGB(255, 255, 255)) || !wait_color(81, 30, RGB(255, 255, 255)))
		return 11;
	if (!(inside = FindWindowExW(outer, NULL, guest_class, NULL)) || !SendMessageW(inside, WM_APP + 1, 0, 0) || !wait_color(50, 30, RGB(0, 0, 255)))
		return 12;
	if (!MoveWindow(inside, 20, 10, 100, 40, TRUE) || !wait_color(110, 30, RGB(0, 0, 255)))
		return 13;
	DestroyWindow(outer);
	for (rounds = 0; rounds < 3000 && WaitForSingleObject(process, 0) != WAIT_OBJECT_0; ++rounds)
		pump();
	if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
		return 0;
	return WaitForSingleObject(left, 0) ? 14 : WaitForSingleObject(released, 0) ? 15 : 16;
}

int raven_entry(void)
{
	const wchar_t *line = GetCommandLineW();
	wchar_t path[MAX_PATH], command[MAX_PATH + 64];
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION information;
	WNDCLASSW definition = {0};
	DWORD code = 0;
	int failed;
	definition.lpfnWndProc = procedure;
	definition.hInstance = GetModuleHandleW(NULL);
	definition.lpszClassName = guest_class;
	RegisterClassW(&definition);
	left = CreateEventW(NULL, TRUE, FALSE, L"RavenGuestDrawLeft");
	released = CreateEventW(NULL, TRUE, FALSE, L"RavenGuestDrawReleased");
	for (; *line; ++line)
		if (line[0] == L'/' && line[1] == L'g' && line[2] == L':') {
			ULONG_PTR parent = 0;
			for (line += 3; *line >= L'0' && *line <= L'9'; ++line)
				parent = parent * 10 + (ULONG_PTR)(*line - L'0');
			return run_guest((HWND)parent);
		}
	definition.lpszClassName = outer_class;
	definition.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
	RegisterClassW(&definition);
	outer = CreateWindowExW(0, outer_class, L"Outer", WS_POPUP | WS_VISIBLE, 60, 60, 200, 100, NULL, NULL, definition.hInstance, NULL);
	if (!outer || !GetModuleFileNameW(NULL, path, MAX_PATH))
		return 1;
	UpdateWindow(outer);
	wsprintfW(command, L"\"%s\" /g:%lu", path, (DWORD)(ULONG_PTR)outer);
	if (!CreateProcessW(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &information))
		return 3;
	failed = run_outer(information.hProcess);
	if (GetExitCodeProcess(information.hProcess, &code) && code && code != STILL_ACTIVE)
		return (int)code;
	/* What is left of it would hold the runtime's output open. */
	if (failed)
		TerminateProcess(information.hProcess, 1);
	return failed;
}
