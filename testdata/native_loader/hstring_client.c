// Windows Runtime strings as programs built with C++/WinRT or windows-rs share them with the system: a string the system makes has a
// reference count after its text pointer and its text after the count, a copy of it is the same string counted once more, and the
// system counts and frees a string the program made itself in that layout on the process heap. A reference is copied into a string of
// its own. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winstring.h>

struct header {
	UINT32 flags, length, unused[2];
	const WCHAR *text;
	LONG count;
	WCHAR buffer[1];
};

static BOOL reads(HSTRING string, const WCHAR *expected)
{
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(string, &length);
	return length == (UINT32)lstrlenW(expected) && !lstrcmpW(text, expected);
}

int raven_entry(void)
{
	static const WCHAR word[] = L"Raven";
	HSTRING made = NULL, copy = NULL;
	if (WindowsCreateString(word, 5, &made) != S_OK || !reads(made, word))
		return 1;
	struct header *seen = (struct header *)made;
	if (seen->flags || seen->count != 1 || seen->text != seen->buffer)
		return 2;
	if (WindowsDuplicateString(made, &copy) != S_OK || copy != made || seen->count != 2)
		return 3;
	if (WindowsDeleteString(made) != S_OK || seen->count != 1 || !reads(copy, word))
		return 4;
	WindowsDeleteString(copy);
	// A string the program made in the same layout, as C++/WinRT does, is counted and freed by the system.
	struct header *own = HeapAlloc(GetProcessHeap(), 0, sizeof(struct header) + 5 * sizeof(WCHAR));
	if (!own)
		return 5;
	own->flags = 0;
	own->length = 5;
	own->unused[0] = own->unused[1] = 0;
	own->text = own->buffer;
	own->count = 1;
	lstrcpyW(own->buffer, word);
	HSTRING shared = NULL;
	if (WindowsDuplicateString((HSTRING)own, &shared) != S_OK || shared != (HSTRING)own || own->count != 2)
		return 6;
	if (WindowsDeleteString(shared) != S_OK || own->count != 1 || !reads((HSTRING)own, word))
		return 7;
	WindowsDeleteString((HSTRING)own);
	// A reference becomes a string of its own, which outlives the reference's header and text.
	WCHAR text[] = L"fast";
	HSTRING_HEADER reference_header;
	HSTRING reference = NULL, kept = NULL;
	if (WindowsCreateStringReference(text, 4, &reference_header, &reference) != S_OK ||
		WindowsDuplicateString(reference, &kept) != S_OK || kept == reference || ((struct header *)kept)->count != 1)
		return 8;
	text[0] = L'l';
	SecureZeroMemory(&reference_header, sizeof reference_header);
	if (!reads(kept, L"fast"))
		return 9;
	WindowsDeleteString(kept);
	if (WindowsDuplicateString(NULL, &kept) != S_OK || kept)
		return 10;
	return 0;
}
