// A window that registers the keyboard for raw input with RIDEV_NOLEGACY reads each key from WM_INPUT: Enter, then the right arrow with
// the extended flag, each pressed and released, and no ordinary key message reaches its queue. The harness types the keys once the title
// says the window is ready.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	return DefWindowProcW(window, message, wparam, lparam);
}

struct expected_key {
	USHORT make, flags, key;
	UINT message;
};

int raven_entry(void)
{
	static const struct expected_key expected[] = {
		{0x1c, RI_KEY_MAKE, VK_RETURN, WM_KEYDOWN},
		{0x1c, RI_KEY_BREAK, VK_RETURN, WM_KEYUP},
		{0x4d, RI_KEY_MAKE | RI_KEY_E0, VK_RIGHT, WM_KEYDOWN},
		{0x4d, RI_KEY_BREAK | RI_KEY_E0, VK_RIGHT, WM_KEYUP},
	};
	WNDCLASSW definition = {0};
	definition.hInstance = GetModuleHandleW(NULL);
	definition.lpfnWndProc = procedure;
	definition.lpszClassName = L"RavenRawKeyboard";
	if (!RegisterClassW(&definition))
		return 1;
	HWND window = CreateWindowExW(0, definition.lpszClassName, L"raw", WS_POPUP | WS_VISIBLE, 0, 0, 32, 32, NULL, NULL, definition.hInstance,
		NULL);
	if (!window)
		return 2;
	RAWINPUTDEVICE device = {1, 6, RIDEV_NOLEGACY, window};
	if (!RegisterRawInputDevices(&device, 1, sizeof(device)) || !SetWindowTextW(window, L"raw: ready"))
		return 3;
	unsigned seen = 0;
	const DWORD start = GetTickCount();
	while (seen < sizeof(expected) / sizeof(expected[0])) {
		if (GetTickCount() - start > 4000)
			return 4;
		MSG message;
		if (!PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
			Sleep(1);
			continue;
		}
		if (message.message >= WM_KEYFIRST && message.message <= WM_KEYLAST)
			return 5;
		if (message.message != WM_INPUT) {
			DispatchMessageW(&message);
			continue;
		}
		/* The size a keyboard report takes is the header and RAWKEYBOARD, less than a whole RAWINPUT, which holds the larger RAWMOUSE. */
		RAWINPUT input;
		UINT size = sizeof(input);
		const UINT copied = GetRawInputData((HRAWINPUT)message.lParam, RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER));
		if (copied == (UINT)-1)
			return 6;
		if (input.header.dwType != RIM_TYPEKEYBOARD || input.header.dwSize != copied ||
			copied != sizeof(RAWINPUTHEADER) + sizeof(RAWKEYBOARD) || !input.header.hDevice)
			return 7;
		const struct expected_key *key = &expected[seen++];
		if (input.data.keyboard.MakeCode != key->make || input.data.keyboard.Flags != key->flags || input.data.keyboard.VKey != key->key ||
			input.data.keyboard.Message != key->message)
			return 10 + (int)seen;
	}
	device.dwFlags = RIDEV_REMOVE;
	device.hwndTarget = NULL;
	if (!RegisterRawInputDevices(&device, 1, sizeof(device)))
		return 8;
	if (!DestroyWindow(window) || !UnregisterClassW(definition.lpszClassName, definition.hInstance))
		return 9;
	return 0;
}
