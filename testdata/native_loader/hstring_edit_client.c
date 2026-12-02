// Windows Runtime strings made from others: concatenated, cut by position, trimmed of a set of characters at either end, and with every
// occurrence of one string replaced by another. A null string is the empty one, an empty result is the null string, and a position
// past the end is E_BOUNDS. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winstring.h>

static HSTRING make(const WCHAR *text)
{
	HSTRING made = NULL;
	WindowsCreateString(text, lstrlenW(text), &made);
	return made;
}

/* Whether a string holds exactly the text, and is let go of. */
static BOOL holds(HSTRING value, const WCHAR *text)
{
	UINT32 length = 0;
	const WCHAR *read = WindowsGetStringRawBuffer(value, &length);
	const BOOL same = length == (UINT32)lstrlenW(text) && !lstrcmpW(read, text);
	WindowsDeleteString(value);
	return same;
}

int raven_entry(void)
{
	HSTRING lifted = make(L"Lifted"), ixp = make(L"IXP"), result = NULL;
	if (WindowsConcatString(lifted, ixp, &result) != S_OK || !holds(result, L"LiftedIXP"))
		return 1;
	if (WindowsConcatString(NULL, ixp, &result) != S_OK || !holds(result, L"IXP"))
		return 2;
	if (WindowsConcatString(NULL, NULL, &result) != S_OK || result || WindowsConcatString(lifted, ixp, NULL) != E_INVALIDARG)
		return 3;
	if (WindowsSubstring(lifted, 2, &result) != S_OK || !holds(result, L"fted"))
		return 4;
	if (WindowsSubstringWithSpecifiedLength(lifted, 1, 3, &result) != S_OK || !holds(result, L"ift"))
		return 5;
	if (WindowsSubstring(lifted, 7, &result) != E_BOUNDS || WindowsSubstringWithSpecifiedLength(lifted, 4, 3, &result) != E_BOUNDS)
		return 6;
	if (WindowsSubstring(lifted, 6, &result) != S_OK || result)
		return 7;
	HSTRING padded = make(L"  \tLOCAL.Render \t"), blanks = make(L" \t");
	if (WindowsTrimStringStart(padded, blanks, &result) != S_OK || !holds(result, L"LOCAL.Render \t"))
		return 8;
	if (WindowsTrimStringEnd(padded, blanks, &result) != S_OK || !holds(result, L"  \tLOCAL.Render"))
		return 9;
	if (WindowsTrimStringStart(blanks, blanks, &result) != S_OK || result || WindowsTrimStringEnd(padded, NULL, &result) != E_INVALIDARG)
		return 10;
	HSTRING expression = make(L"this.a * this.b"), from = make(L"this."), to = make(L"LOCAL.");
	if (WindowsReplaceString(expression, from, to, &result) != S_OK || !holds(result, L"LOCAL.a * LOCAL.b"))
		return 11;
	if (WindowsReplaceString(expression, from, NULL, &result) != S_OK || !holds(result, L"a * b"))
		return 12;
	if (WindowsReplaceString(expression, NULL, to, &result) != E_INVALIDARG)
		return 13;
	return 0;
}
