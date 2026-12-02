// The Windows Runtime's error of a thread: RoOriginateError keeps an IRestrictedErrorInfo for a failure with its message, and nothing
// for a success; GetRestrictedErrorInfo hands it out once and leaves the thread without one; RoOriginateLanguageException keeps the
// language's exception beside it; SetRestrictedErrorInfo puts one back and RoClearError takes it away; RoGetErrorReportingFlags gives
// what RoSetErrorReportingFlags set. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <oleauto.h>
#include <winstring.h>

typedef struct object object;
struct object {
	void **table;
};

typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef HRESULT (WINAPI *details_method)(object *, BSTR *, HRESULT *, BSTR *, BSTR *);
typedef HRESULT (WINAPI *exception_method)(object *, object **);
typedef BOOL (WINAPI *originate_method)(HRESULT, HSTRING);
typedef BOOL (WINAPI *language_method)(HRESULT, HSTRING, object *);
typedef HRESULT (WINAPI *get_method)(object **);
typedef HRESULT (WINAPI *set_method)(object *);
typedef void (WINAPI *clear_method)(void);
typedef HRESULT (WINAPI *flags_method)(UINT32 *);
typedef HRESULT (WINAPI *set_flags_method)(UINT32);

static const GUID language_iid = {0x04a2dbf3, 0xdf83, 0x116c, {0x09, 0x46, 0x08, 0x12, 0xab, 0xf6, 0xe0, 0x7d}};

/* A language exception that only counts its references. */
static LONG thrown_refs = 1;
static HRESULT WINAPI thrown_query(object *self, const GUID *iid, void **out) { *out = self; InterlockedIncrement(&thrown_refs); return S_OK; }
static ULONG WINAPI thrown_reference(object *self) { return InterlockedIncrement(&thrown_refs); }
static ULONG WINAPI thrown_release(object *self) { return InterlockedDecrement(&thrown_refs); }
static void *thrown_table[] = {thrown_query, thrown_reference, thrown_release};
static object thrown = {thrown_table};

int raven_entry(void)
{
	HMODULE combase = LoadLibraryW(L"combase.dll");
	originate_method originate = (originate_method)GetProcAddress(combase, "RoOriginateError");
	language_method language = (language_method)GetProcAddress(combase, "RoOriginateLanguageException");
	get_method get = (get_method)GetProcAddress(combase, "GetRestrictedErrorInfo");
	set_method set = (set_method)GetProcAddress(combase, "SetRestrictedErrorInfo");
	clear_method clear = (clear_method)GetProcAddress(combase, "RoClearError");
	if (!originate || !language || !get || !set || !clear)
		return 1;
	object *info = (object *)1;
	if (get(&info) != S_FALSE || info)
		return 2;
	HSTRING message = NULL;
	WindowsCreateString(L"denied here", 11, &message);
	if (originate(S_OK, message) || get(&info) != S_FALSE)
		return 3;
	if (!originate(E_ACCESSDENIED, message) || get(&info) != S_OK || !info)
		return 4;
	BSTR description = NULL, restricted = NULL, capability = NULL;
	HRESULT error = S_OK;
	if (((details_method)info->table[3])(info, &description, &error, &restricted, &capability) != S_OK || error != E_ACCESSDENIED ||
		!restricted || lstrcmpW(restricted, L"denied here") || !description || !SysStringLen(description))
		return 5;
	SysFreeString(description);
	SysFreeString(restricted);
	SysFreeString(capability);
	object *again = (object *)1;
	if (get(&again) != S_FALSE || again)
		return 6;
	if (set(info) != S_OK || get(&again) != S_OK || again != info)
		return 7;
	((release_method)again->table[2])(again);
	((release_method)info->table[2])(info);
	if (!language(E_INVALIDARG, NULL, &thrown) || thrown_refs < 2 || get(&info) != S_OK)
		return 8;
	object *face = NULL, *kept = NULL;
	if (((query_method)info->table[0])(info, &language_iid, (void **)&face) != S_OK ||
		((exception_method)face->table[3])(face, &kept) != S_OK || kept != &thrown)
		return 9;
	((release_method)kept->table[2])(kept);
	((release_method)face->table[2])(face);
	((release_method)info->table[2])(info);
	if (thrown_refs != 1)
		return 10;
	originate(E_FAIL, NULL);
	clear();
	if (get(&info) != S_FALSE || info)
		return 11;
	WindowsDeleteString(message);
	/* How the process reports errors: through SetErrorInfo until told otherwise. */
	flags_method flags = (flags_method)GetProcAddress(combase, "RoGetErrorReportingFlags");
	set_flags_method set_flags = (set_flags_method)GetProcAddress(combase, "RoSetErrorReportingFlags");
	UINT32 reporting = 0;
	if (!flags || !set_flags || flags(NULL) != E_POINTER || flags(&reporting) != S_OK || reporting != 4 || set_flags(5) != S_OK ||
		flags(&reporting) != S_OK || reporting != 5 || set_flags(4) != S_OK)
		return 12;
	return 0;
}
