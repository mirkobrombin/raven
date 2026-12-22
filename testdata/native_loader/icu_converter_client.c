/* ICU's converters through icuuc.dll, the way Qt uses them: by name, a buffer at a time, with callbacks. What is expected comes from the
 * public documentation and the tables of the encodings. Answers 0, or the number of the check that failed. */
#include <windows.h>

typedef struct UConverter UConverter;
typedef struct {
	WORD size;
	signed char flush;
	UConverter *converter;
	const char *source, *source_limit;
	WCHAR *target;
	const WCHAR *target_limit;
	int *offsets;
} to_args;
typedef void (__cdecl *to_callback)(const void *, to_args *, const char *, int, int, int *);
typedef void (__cdecl *from_callback)(const void *, void *, const WCHAR *, int, int, int, int *);

static UConverter *(__cdecl *open_converter)(const char *, int *);
static void (__cdecl *close_converter)(UConverter *);
static void (__cdecl *to_unicode)(UConverter *, WCHAR **, const WCHAR *, const char **, const char *, int *, signed char, int *);
static void (__cdecl *from_unicode)(UConverter *, char **, const char *, const WCHAR **, const WCHAR *, int *, signed char, int *);
static int (__cdecl *to_pending)(const UConverter *, int *);
static void (__cdecl *set_to)(UConverter *, to_callback, const void *, to_callback *, const void **, int *);
static void (__cdecl *set_from)(UConverter *, from_callback, const void *, from_callback *, const void **, int *);
static void (__cdecl *write_units)(to_args *, const WCHAR *, int, int, int *);
static const char *(__cdecl *standard_name)(const char *, const char *, int *);
static const char *(__cdecl *get_name)(const UConverter *, int *);
static int (__cdecl *count_available)(void);
static const char *(__cdecl *available_name)(int);
static signed char (__cdecl *widest)(const UConverter *);
static int (__cdecl *to_all)(UConverter *, WCHAR *, int, const char *, int, int *);
static int (__cdecl *from_all)(UConverter *, char *, int, const WCHAR *, int, int *);
static int (__cdecl *compare_names)(const char *, const char *);
static from_callback stop;

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
#define LOAD(function, name) CHECK((*(void **)&function = (void *)GetProcAddress(library, name)) != NULL)

static BOOL same(const void *left, const void *right, int size)
{
	const char *a = left, *b = right;
	while (size--)
		if (*a++ != *b++)
			return FALSE;
	return TRUE;
}

static int load(void)
{
	const HMODULE library = LoadLibraryW(L"icuuc.dll");
	CHECK(library);
	LOAD(open_converter, "ucnv_open");
	LOAD(close_converter, "ucnv_close");
	LOAD(to_unicode, "ucnv_toUnicode");
	LOAD(from_unicode, "ucnv_fromUnicode");
	LOAD(to_pending, "ucnv_toUCountPending");
	LOAD(set_to, "ucnv_setToUCallBack");
	LOAD(set_from, "ucnv_setFromUCallBack");
	LOAD(write_units, "ucnv_cbToUWriteUChars");
	LOAD(standard_name, "ucnv_getStandardName");
	LOAD(get_name, "ucnv_getName");
	LOAD(count_available, "ucnv_countAvailable");
	LOAD(available_name, "ucnv_getAvailableName");
	LOAD(widest, "ucnv_getMaxCharSize");
	LOAD(to_all, "ucnv_toUChars");
	LOAD(from_all, "ucnv_fromUChars");
	LOAD(compare_names, "ucnv_compareNames");
	LOAD(stop, "UCNV_FROM_U_CALLBACK_STOP");
	return 0;
}

static int check_names(void)
{
	int status = 0;
	CHECK(count_available() > 10 && available_name(0) && !available_name(count_available()));
	CHECK(!compare_names("UTF-8", "utf8") && !compare_names("ibm-037", "IBM 37") && compare_names("iso-8859-1", "iso-8859-10"));
	CHECK(!lstrcmpA(standard_name("latin1", "MIME", &status), "ISO-8859-1") && !status);
	CHECK(!standard_name("no such encoding", "MIME", &status) && !status);
	CHECK(!open_converter("no such encoding", &status) && status == 4);
	return 0;
}
