// The numbers d2d1.dll's first five functions have, which programs linked with the SDK's import library call them by. The exit code
// names the first number that leads elsewhere.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int raven_entry(void)
{
	static const char *const names[] = {"D2D1CreateFactory", "D2D1MakeRotateMatrix", "D2D1MakeSkewMatrix", "D2D1IsMatrixInvertible",
		"D2D1InvertMatrix"};
	HMODULE library = LoadLibraryW(L"d2d1.dll");
	if (!library)
		return 10;
	for (int index = 0; index < 5; ++index) {
		FARPROC named = GetProcAddress(library, names[index]);
		if (!named || GetProcAddress(library, MAKEINTRESOURCEA(index + 1)) != named)
			return index + 1;
	}
	return 0;
}
