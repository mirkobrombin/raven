// A Windows Runtime string built in place: WindowsPreallocateStringBuffer hands out room for the characters and a buffer handle,
// WindowsPromoteStringBuffer makes the filled buffer a string of its own once its terminator is in place, and WindowsDeleteStringBuffer
// frees a buffer that was never promoted. No room is needed for no characters. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winstring.h>

/* mingw-w64's winstring.h declares the three buffer calls without their calling convention, so they are taken from combase by name. */
typedef HRESULT (WINAPI *preallocate_method)(UINT32, WCHAR **, HSTRING_BUFFER *);
typedef HRESULT (WINAPI *promote_method)(HSTRING_BUFFER, HSTRING *);
typedef HRESULT (WINAPI *delete_method)(HSTRING_BUFFER);

int raven_entry(void)
{
	HMODULE combase = LoadLibraryW(L"combase.dll");
	preallocate_method preallocate = combase ? (preallocate_method)GetProcAddress(combase, "WindowsPreallocateStringBuffer") : NULL;
	promote_method promote = combase ? (promote_method)GetProcAddress(combase, "WindowsPromoteStringBuffer") : NULL;
	delete_method delete_buffer = combase ? (delete_method)GetProcAddress(combase, "WindowsDeleteStringBuffer") : NULL;
	if (!preallocate || !promote || !delete_buffer)
		return 11;
	WCHAR *text = NULL;
	HSTRING_BUFFER buffer = NULL;
	HSTRING made = NULL, copy = NULL;
	if (preallocate(5, &text, &buffer) != S_OK || !text || !buffer || text[5])
		return 1;
	lstrcpyW(text, L"Raven");
	if (promote(buffer, &made) != S_OK || !made)
		return 2;
	UINT32 length = 0;
	const WCHAR *read = WindowsGetStringRawBuffer(made, &length);
	if (length != 5 || lstrcmpW(read, L"Raven") || WindowsGetStringLen(made) != 5)
		return 3;
	// A promoted string is counted as any other: its copy is the same string.
	if (WindowsDuplicateString(made, &copy) != S_OK || copy != made)
		return 4;
	WindowsDeleteString(copy);
	WindowsDeleteString(made);
	// A buffer whose terminator was overwritten is not a string, and is freed as a buffer.
	if (preallocate(2, &text, &buffer) != S_OK)
		return 5;
	text[0] = L'o';
	text[1] = L'k';
	text[2] = L'!';
	made = (HSTRING)1;
	if (promote(buffer, &made) != E_INVALIDARG || made != (HSTRING)1)
		return 6;
	if (delete_buffer(buffer) != S_OK)
		return 7;
	// No characters: an empty text, no buffer, and no string.
	if (preallocate(0, &text, &buffer) != S_OK || !text || text[0] || buffer)
		return 8;
	if (promote(NULL, &made) != S_OK || made || delete_buffer(NULL) != S_OK)
		return 9;
	if (preallocate(3, NULL, &buffer) != E_POINTER || preallocate(3, &text, NULL) != E_POINTER)
		return 10;
	return 0;
}
