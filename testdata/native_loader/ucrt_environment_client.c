#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* ucrtbase.dll's wide list of variables, _wenviron, for 64-bit and 32-bit callers. A program that starts with main has none until it first
   asks for a variable in wide characters, and a question with an empty name is one too: OpenColorIO asks it with _wgetenv_s and then reads
   _wenviron without looking (Blender 5.3 stopped there). An empty name finds nothing, and a call that is refused makes no list. The exit
   code names the first check that failed; 100 and up names an export ucrtbase.dll does not have. */

typedef void (__cdecl *handler)(const wchar_t *, const wchar_t *, const wchar_t *, unsigned, UINT_PTR);

static const char *const names[] = { "__p__environ", "__p__wenviron", "getenv", "_wgetenv", "getenv_s", "_wgetenv_s", "_dupenv_s", "_wdupenv_s",
	"_initialize_narrow_environment", "_set_invalid_parameter_handler" };

static int refusals;
static void __cdecl refused(const wchar_t *what, const wchar_t *function, const wchar_t *file, unsigned line, UINT_PTR reserved) { ++refusals; }

int raven_entry(void)
{
	const HMODULE crt = LoadLibraryA("ucrtbase.dll");
	FARPROC found[sizeof names / sizeof names[0]];
	if (!crt)
		return 1;
	for (size_t at = 0; at < sizeof names / sizeof names[0]; ++at)
		if (!(found[at] = GetProcAddress(crt, names[at])))
			return 100 + (int)at;
	char ***const narrow = ((char ***(__cdecl *)(void))found[0])();
	wchar_t ***const wide = ((wchar_t ***(__cdecl *)(void))found[1])();
	char *(__cdecl *const get)(const char *) = (void *)found[2];
	wchar_t *(__cdecl *const wide_get)(const wchar_t *) = (void *)found[3];
	int (__cdecl *const get_s)(size_t *, char *, size_t, const char *) = (void *)found[4];
	int (__cdecl *const wide_get_s)(size_t *, wchar_t *, size_t, const wchar_t *) = (void *)found[5];
	int (__cdecl *const copy)(char **, size_t *, const char *) = (void *)found[6];
	int (__cdecl *const wide_copy)(wchar_t **, size_t *, const wchar_t *) = (void *)found[7];
	((handler (__cdecl *)(handler))found[9])(refused);
	SetEnvironmentVariableA("RAVEN_LISTED", "yes");

	/* As the startup code of main does. */
	if (((int (__cdecl *)(void))found[8])())
		return 2;

	/* No wide list at first nor after a refused call; after an empty name there is one, with the process's variables. */
	size_t length = 7;
	if (!*narrow || *wide)
		return 10;
	if (wide_get_s(NULL, NULL, 0, L"") != 22 || refusals != 1 || *wide)
		return 11;
	if (wide_get_s(&length, NULL, 0, L"") || length)
		return 12;
	if (!*wide)
		return 13;
	int listed = 0;
	for (wchar_t **at = *wide; *at; ++at)
		listed += !lstrcmpW(*at, L"RAVEN_LISTED=yes");
	if (listed != 1)
		return 14;

	/* An empty name has no value in any of the forms, and a buffer is left with an empty text. */
	wchar_t wide_text[4] = L"xyz", *wide_value = wide_text;
	char text[4] = "xyz", *value = text;
	if (wide_get(L"") || get(""))
		return 20;
	if (wide_get_s(&length, wide_text, 4, L"") || length || wide_text[0] || get_s(&length, text, 4, "") || length || text[0])
		return 21;
	if (wide_copy(&wide_value, &length, L"") || length || wide_value || copy(&value, &length, "") || length || value)
		return 22;

	/* A name that is there is found in both widths. */
	if (wide_get_s(&length, wide_text, 4, L"RAVEN_LISTED") || length != 4 || lstrcmpW(wide_text, L"yes") || !get("RAVEN_LISTED") ||
		lstrcmpA(get("RAVEN_LISTED"), "yes"))
		return 23;
	return 0;
}
