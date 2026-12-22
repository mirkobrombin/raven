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

/* A character cut in two by the buffers, one outside the first plane, and a byte that is wrong. */
static int check_pieces(void)
{
	static const char text[] = "a\xe2\x82\xac\xf0\x9f\x98\x80\xff" "b";
	static const WCHAR expected[] = {'a', 0x20ac, 0xd83d, 0xde00, 0xfffd, 'b'};
	WCHAR units[16], *target = units;
	int offsets[16], status = 0;
	const char *source = text;
	UConverter *converter = open_converter("utf-8", &status);
	CHECK(converter && !status && widest(converter) == 3 && !lstrcmpA(get_name(converter, &status), "UTF-8"));
	to_unicode(converter, &target, units + 16, &source, text + 3, NULL, FALSE, &status);
	CHECK(!status && target == units + 1 && source == text + 3 && to_pending(converter, &status) == 2);
	/* The second half of the pair waits for the next buffer. */
	to_unicode(converter, &target, units + 3, &source, text + 10, NULL, TRUE, &status);
	CHECK(status == 15 && target == units + 3);
	status = 0;
	to_unicode(converter, &target, units + 16, &source, text + 10, offsets, TRUE, &status);
	CHECK(!status && target == units + 6 && same(units, expected, sizeof expected) && offsets[0] == -1);
	close_converter(converter);
	return 0;
}

static void __cdecl write_question(const void *context, to_args *args, const char *bytes, int length, int reason, int *status)
{
	*status = reason == 1 && length == 1 && (BYTE)*bytes == 0xc3 && context == &open_converter ? 0 : 99;
	write_units(args, L"?", 1, 0, status);
}

static int check_callbacks(void)
{
	WCHAR units[8], *target = units;
	char bytes[8], *out = bytes;
	const char *source = "\xc3(";
	const WCHAR *text = L"a\x20ac";
	int status = 0;
	to_callback old = NULL;
	from_callback old_from = NULL;
	UConverter *converter = open_converter("UTF-8", &status);
	set_to(converter, write_question, &open_converter, &old, NULL, &status);
	to_unicode(converter, &target, units + 8, &source, source + 2, NULL, TRUE, &status);
	CHECK(!status && old && target == units + 2 && units[0] == '?' && units[1] == '(');
	close_converter(converter);
	CHECK((converter = open_converter("ISO-8859-1", &status)) != NULL);
	CHECK(from_all(converter, bytes, sizeof bytes, text, 2, &status) == 2 && !status && bytes[0] == 'a' && bytes[1] == 0x1a);
	set_from(converter, stop, NULL, &old_from, NULL, &status);
	from_unicode(converter, &out, bytes + 8, &text, text + 2, NULL, TRUE, &status);
	CHECK(status == 10 && out == bytes + 1 && old_from);
	close_converter(converter);
	return 0;
}

static int check_encodings(void)
{
	char bytes[16];
	WCHAR units[16];
	int status = 0;
	UConverter *converter = open_converter("UTF-16", &status);
	CHECK(from_all(converter, bytes, sizeof bytes, L"a", 1, &status) == 4 && same(bytes, "\xff\xfe" "a\0", 4));
	CHECK(to_all(converter, units, 16, "\xfe\xff\0a", 4, &status) == 1 && units[0] == 'a');
	CHECK(to_all(converter, units, 16, "\0a", 2, &status) == 1 && units[0] == 'a');
	close_converter(converter);
	converter = open_converter("windows-1251", &status);
	CHECK(converter && to_all(converter, units, 16, "\xc4\xe0", 2, &status) == 2 && units[0] == 0x414 && units[1] == 0x430);
	CHECK(from_all(converter, bytes, sizeof bytes, L"\x414\x430", 2, &status) == 2 && same(bytes, "\xc4\xe0", 2));
	/* The length comes even when the text does not fit. */
	CHECK(from_all(converter, bytes, 1, L"\x414\x430", 2, &status) == 2 && status == 15);
	status = 0;
	close_converter(converter);
	if (!IsValidCodePage(932))
		return 0;
	converter = open_converter("Shift_JIS", &status);
	CHECK(converter && widest(converter) == 2 && to_all(converter, units, 16, "\x93\xfa\x96{", 4, &status) == 2 && units[0] == 0x65e5 && units[1] == 0x672c);
	CHECK(from_all(converter, bytes, sizeof bytes, L"\x65e5\x672c", 2, &status) == 4 && same(bytes, "\x93\xfa\x96{", 4) && !status);
	close_converter(converter);
	return 0;
}

int raven_entry(void)
{
	int (*const checks[])(void) = {load, check_names, check_pieces, check_callbacks, check_encodings};
	for (SIZE_T index = 0; index < ARRAYSIZE(checks); ++index) {
		const int failed = checks[index]();
		if (failed)
			return failed;
	}
	return 0;
}
