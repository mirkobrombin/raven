/* SPDX-License-Identifier: MIT */
#include "converter.h"

/* The encodings by their IANA names. ICU has more names for them than these; the ones here are what mail, web pages and Windows use. */
static const encoding encodings[] = {
	{"UTF-8", CP_UTF8, form_utf8, order_little, "utf8\0cp65001\0ibm-1208\0windows-65001\0"},
	{"UTF-16", 1200, form_utf16, order_marked, "ISO-10646-UCS-2\0ucs-2\0unicode\0"},
	{"UTF-16BE", 1201, form_utf16, order_big, "x-utf-16be\0UnicodeBigUnmarked\0ibm-1201\0cp1201\0UTF16_OppositeEndian\0"},
	{"UTF-16LE", 1200, form_utf16, order_little, "x-utf-16le\0UnicodeLittleUnmarked\0ibm-1202\0cp1200\0UTF16_PlatformEndian\0"},
	{"UTF-32", 12000, form_utf32, order_marked, "ISO-10646-UCS-4\0ucs-4\0"},
	{"UTF-32BE", 12001, form_utf32, order_big, "UTF32_BigEndian\0ibm-1232\0UTF32_OppositeEndian\0"},
	{"UTF-32LE", 12000, form_utf32, order_little, "UTF32_LittleEndian\0ibm-1234\0UTF32_PlatformEndian\0"},
	{"US-ASCII", 20127, form_page, order_little, "ASCII\0ANSI_X3.4-1968\0iso-ir-6\0ISO646-US\0us\0csASCII\0cp367\0ibm-367\0windows-20127\0"},
	{"ISO-8859-1", 28591, form_page, order_little, "latin1\0l1\0ibm-819\0cp819\0iso-ir-100\0ISO_8859-1:1987\0csISOLatin1\0windows-28591\0"},
	{"ISO-8859-2", 28592, form_page, order_little, "latin2\0l2\0ibm-912\0cp912\0iso-ir-101\0csISOLatin2\0windows-28592\0"},
	{"ISO-8859-3", 28593, form_page, order_little, "latin3\0l3\0ibm-913\0iso-ir-109\0csISOLatin3\0windows-28593\0"},
	{"ISO-8859-4", 28594, form_page, order_little, "latin4\0l4\0ibm-914\0iso-ir-110\0csISOLatin4\0windows-28594\0"},
	{"ISO-8859-5", 28595, form_page, order_little, "cyrillic\0ibm-915\0iso-ir-144\0csISOLatinCyrillic\0windows-28595\0"},
	{"ISO-8859-6", 28596, form_page, order_little, "arabic\0ECMA-114\0ASMO-708\0ibm-1089\0iso-ir-127\0windows-28596\0"},
	{"ISO-8859-7", 28597, form_page, order_little, "greek\0greek8\0ELOT_928\0ECMA-118\0ibm-813\0iso-ir-126\0windows-28597\0"},
	{"ISO-8859-8", 28598, form_page, order_little, "hebrew\0hebrew8\0ibm-916\0iso-ir-138\0ISO-8859-8-I\0windows-28598\0"},
	{"ISO-8859-9", 28599, form_page, order_little, "latin5\0l5\0ibm-920\0iso-ir-148\0csISOLatin5\0windows-28599\0"},
	{"ISO-8859-13", 28603, form_page, order_little, "ibm-921\0windows-28603\0"},
	{"ISO-8859-15", 28605, form_page, order_little, "Latin-9\0l9\0ibm-923\0csISOLatin9\0windows-28605\0"},
	{"windows-1250", 1250, form_page, order_little, "cp1250\0ibm-5346\0"},
	{"windows-1251", 1251, form_page, order_little, "cp1251\0ANSI1251\0ibm-5347\0"},
	{"windows-1252", 1252, form_page, order_little, "cp1252\0ibm-5348\0"},
	{"windows-1253", 1253, form_page, order_little, "cp1253\0ibm-5349\0"},
	{"windows-1254", 1254, form_page, order_little, "cp1254\0ibm-5350\0"},
	{"windows-1255", 1255, form_page, order_little, "cp1255\0ibm-9447\0"},
	{"windows-1256", 1256, form_page, order_little, "cp1256\0ibm-9448\0"},
	{"windows-1257", 1257, form_page, order_little, "cp1257\0ibm-9449\0"},
	{"windows-1258", 1258, form_page, order_little, "cp1258\0ibm-5354\0"},
	{"windows-874", 874, form_page, order_little, "TIS-620\0ibm-874\0cp874\0MS874\0ISO-8859-11\0"},
	{"KOI8-R", 20866, form_page, order_little, "koi8\0cskoi8r\0ibm-878\0cp878\0windows-20866\0"},
	{"KOI8-U", 21866, form_page, order_little, "ibm-1168\0windows-21866\0"},
	{"macintosh", 10000, form_page, order_little, "mac\0csMacintosh\0x-mac-roman\0windows-10000\0"},
	{"x-mac-cyrillic", 10007, form_page, order_little, "maccy\0x-mac-ukrainian\0windows-10007\0"},
	{"IBM437", 437, form_page, order_little, "cp437\0csPC8CodePage437\0windows-437\0"},
	{"IBM850", 850, form_page, order_little, "cp850\0csPC850Multilingual\0windows-850\0"},
	{"IBM852", 852, form_page, order_little, "cp852\0csPCp852\0windows-852\0"},
	{"IBM855", 855, form_page, order_little, "cp855\0csIBM855\0windows-855\0"},
	{"IBM857", 857, form_page, order_little, "cp857\0csIBM857\0windows-857\0"},
	{"IBM00858", 858, form_page, order_little, "CCSID00858\0CP00858\0cp858\0windows-858\0"},
	{"IBM862", 862, form_page, order_little, "cp862\0DOS-862\0csPC862LatinHebrew\0windows-862\0"},
	{"IBM866", 866, form_page, order_little, "cp866\0csIBM866\0windows-866\0"},
	{"Shift_JIS", 932, form_page, order_little, "MS_Kanji\0csShiftJIS\0sjis\0x-sjis\0windows-31j\0csWindows31J\0ibm-943\0cp932\0windows-932\0"},
	{"GBK", 936, form_page, order_little, "CP936\0MS936\0windows-936\0ibm-1386\0"},
	{"GB2312", 936, form_page, order_little, "EUC-CN\0csGB2312\0gb2312-1980\0ibm-1383\0"},
	{"EUC-KR", 949, form_page, order_little, "KS_C_5601-1987\0KSC_5601\0korean\0csEUCKR\0ibm-970\0ibm-1363\0cp949\0windows-949\0ms949\0"},
	{"Big5", 950, form_page, order_little, "csBig5\0x-x-big5\0windows-950\0cp950\0ibm-1373\0"},
	{"EUC-JP", 20932, form_page, order_little, "Extended_UNIX_Code_Packed_Format_for_Japanese\0csEUCPkdFmtJapanese\0X-EUC-JP\0eucjis\0ibm-954\0windows-20932\0"},
	{"GB18030", 54936, form_page, order_little, "gb18030\0ibm-1392\0windows-54936\0"},
};

/* The next character of a name that counts: case, punctuation and the zeros a number starts with do not. */
static char next_of_name(const char **name, BOOL *in_number)
{
	for (;; ++*name) {
		char c = **name;
		if (!c || c == ',')
			return 0;
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
		const BOOL digit = c >= '0' && c <= '9';
		const char after = (*name)[1];
		if (!digit && (c < 'a' || c > 'z')) {
			*in_number = FALSE;
			continue;
		}
		if (c == '0' && !*in_number && after >= '0' && after <= '9')
			continue;
		*in_number = digit;
		++*name;
		return c;
	}
}

ICU(int) ucnv_compareNames(const char *left, const char *right)
{
	BOOL left_number = FALSE, right_number = FALSE;
	for (;;) {
		const char a = next_of_name(&left, &left_number), b = next_of_name(&right, &right_number);
		if (a != b || !a)
			return (int)(unsigned char)a - (int)(unsigned char)b;
	}
}

static BOOL has_name(const encoding *kind, const char *name)
{
	if (!ucnv_compareNames(kind->name, name))
		return TRUE;
	for (const char *alias = kind->aliases; *alias; alias += lstrlenA(alias) + 1)
		if (!ucnv_compareNames(alias, name))
			return TRUE;
	return FALSE;
}

static BOOL is_available(const encoding *kind)
{
	return kind->form != form_page || IsValidCodePage(kind->page);
}

/* No name means the system's code page. */
const encoding *encoding_named(const char *name)
{
	const BOOL none = !name || !*name;
	for (SIZE_T index = 0; index < ARRAYSIZE(encodings); ++index)
		if ((none ? encodings[index].page == GetACP() : has_name(&encodings[index], name)) && is_available(&encodings[index]))
			return &encodings[index];
	return none ? &encodings[0] : NULL;
}

ICU(const char *) ucnv_getDefaultName(void) { return encoding_named(NULL)->name; }

ICU(INT) ucnv_countAvailable(void)
{
	INT count = 0;
	for (SIZE_T index = 0; index < ARRAYSIZE(encodings); ++index)
		count += is_available(&encodings[index]);
	return count;
}

ICU(const char *) ucnv_getAvailableName(INT wanted)
{
	for (SIZE_T index = 0; wanted >= 0 && index < ARRAYSIZE(encodings); ++index)
		if (is_available(&encodings[index]) && !wanted--)
			return encodings[index].name;
	return NULL;
}

ICU(WORD) ucnv_countAliases(const char *name, UErrorCode *status)
{
	WORD count = 0;
	if (U_FAILED(*status))
		return 0;
	if (!name) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return 0;
	}
	const encoding *kind = *name ? encoding_named(name) : NULL;
	if (kind)
		for (const char *alias = (count = 1, kind->aliases); *alias; alias += lstrlenA(alias) + 1)
			++count;
	return count;
}

ICU(const char *) ucnv_getAlias(const char *name, WORD wanted, UErrorCode *status)
{
	const WORD count = ucnv_countAliases(name, status);
	if (U_FAILED(*status) || !count)
		return NULL;
	if (wanted >= count) {
		*status = U_INDEX_OUTOFBOUNDS_ERROR;
		return NULL;
	}
	const encoding *kind = encoding_named(name);
	const char *alias = kind->aliases;
	if (!wanted)
		return kind->name;
	while (--wanted)
		alias += lstrlenA(alias) + 1;
	return alias;
}

/* The names of the table are those of both registries. */
static BOOL is_standard(const char *standard)
{
	return standard && (!lstrcmpiA(standard, "MIME") || !lstrcmpiA(standard, "IANA"));
}

ICU(const char *) ucnv_getStandardName(const char *name, const char *standard, UErrorCode *status)
{
	if (U_FAILED(*status))
		return NULL;
	if (!name || !standard) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return NULL;
	}
	const encoding *kind = is_standard(standard) && *name ? encoding_named(name) : NULL;
	return kind ? kind->name : NULL;
}

ICU(const char *) ucnv_getCanonicalName(const char *name, const char *standard, UErrorCode *status) { return ucnv_getStandardName(name, standard, status); }

ICU(WORD) ucnv_countStandards(void) { return 2; }

ICU(const char *) ucnv_getStandard(WORD index, UErrorCode *status)
{
	static const char *const standards[] = {"MIME", "IANA"};
	if (U_FAILED(*status))
		return NULL;
	if (index < ARRAYSIZE(standards))
		return standards[index];
	*status = U_INDEX_OUTOFBOUNDS_ERROR;
	return NULL;
}

/* The encoding a text's first bytes give away. */
ICU(const char *) ucnv_detectUnicodeSignature(const char *text, INT length, INT *signature_length, UErrorCode *status)
{
	static const struct {
		const char *name;
		INT length;
		BYTE bytes[4];
	} signatures[] = {{"UTF-32LE", 4, {0xff, 0xfe, 0, 0}}, {"UTF-32BE", 4, {0, 0, 0xfe, 0xff}}, {"UTF-8", 3, {0xef, 0xbb, 0xbf}},
		{"UTF-16LE", 2, {0xff, 0xfe}}, {"UTF-16BE", 2, {0xfe, 0xff}}};
	if (signature_length)
		*signature_length = 0;
	if (U_FAILED(*status))
		return NULL;
	if (!text || length < -1) {
		*status = U_ILLEGAL_ARGUMENT_ERROR;
		return NULL;
	}
	if (length < 0)
		length = lstrlenA(text);
	for (SIZE_T index = 0; index < ARRAYSIZE(signatures); ++index) {
		INT same = 0;
		while (same < signatures[index].length && same < length && (BYTE)text[same] == signatures[index].bytes[same])
			++same;
		if (same < signatures[index].length)
			continue;
		if (signature_length)
			*signature_length = same;
		return signatures[index].name;
	}
	return NULL;
}
