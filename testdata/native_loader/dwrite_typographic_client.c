/* The system font collection of IDWriteFactory6 and IDWriteFactory7 in both family models: grouped by weight, stretch and style it is
   the collection of the older call; grouped by typographic family it has no more families, each font of a family names that family
   again, and the names programs ask for are still found; and a text format made by axis values. The exit code names the first check that
   failed. */
#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwrite_3.h>

typedef HRESULT (WINAPI *create_function)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);

/* The family's name, in the first language it has. */
static BOOL family_name(IDWriteFontFamily *family, WCHAR *name, UINT32 size)
{
	IDWriteLocalizedStrings *names = NULL;
	BOOL got = SUCCEEDED(IDWriteFontFamily_GetFamilyNames(family, &names)) && SUCCEEDED(IDWriteLocalizedStrings_GetString(names, 0, name, size));
	if (names)
		IDWriteLocalizedStrings_Release(names);
	return got;
}

/* Every font of every family belongs to the family it is listed in. */
static BOOL fonts_name_their_family(IDWriteFontCollection2 *collection)
{
	for (UINT32 index = 0; index < IDWriteFontCollection2_GetFontFamilyCount(collection); ++index) {
		IDWriteFontFamily *family = NULL;
		WCHAR name[128], again[128];
		if (FAILED(IDWriteFontCollection2_GetFontFamily(collection, index, (IDWriteFontFamily2 **)&family)) || !family_name(family, name, 128))
			return FALSE;
		for (UINT32 at = 0; at < IDWriteFontFamily_GetFontCount(family); ++at) {
			IDWriteFont *font = NULL;
			IDWriteFontFamily *owner = NULL;
			if (FAILED(IDWriteFontFamily_GetFont(family, at, &font)) || FAILED(IDWriteFont_GetFontFamily(font, &owner)) ||
				!family_name(owner, again, 128) || lstrcmpW(name, again))
				return FALSE;
			IDWriteFontFamily_Release(owner);
			IDWriteFont_Release(font);
		}
		IDWriteFontFamily_Release(family);
	}
	return TRUE;
}

static BOOL has(IDWriteFontCollection2 *collection, const WCHAR *name)
{
	UINT32 index = 0;
	BOOL exists = FALSE;
	return SUCCEEDED(IDWriteFontCollection2_FindFamilyName(collection, name, &index, &exists)) && exists;
}

int raven_entry(void)
{
	create_function create = (create_function)GetProcAddress(LoadLibraryW(L"dwrite.dll"), "DWriteCreateFactory");
	IDWriteFactory6 *factory = NULL;
	IDWriteFactory7 *factory7 = NULL;
	IDWriteFontCollection *legacy = NULL;
	IDWriteFontCollection2 *grouped = NULL, *typographic = NULL;
	IDWriteFontCollection3 *newest = NULL;
	if (!create || FAILED(create(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory6, (IUnknown **)&factory)))
		return 1;
	if (FAILED(IDWriteFactory6_GetSystemFontCollection(factory, FALSE, DWRITE_FONT_FAMILY_MODEL_WEIGHT_STRETCH_STYLE, &grouped)) ||
		IDWriteFontCollection2_GetFontFamilyModel(grouped) != DWRITE_FONT_FAMILY_MODEL_WEIGHT_STRETCH_STYLE ||
		FAILED(IDWriteFactory_GetSystemFontCollection((IDWriteFactory *)factory, &legacy, FALSE)) ||
		IDWriteFontCollection_GetFontFamilyCount(legacy) != IDWriteFontCollection2_GetFontFamilyCount(grouped))
		return 2;
	if (FAILED(IDWriteFactory6_GetSystemFontCollection(factory, TRUE, DWRITE_FONT_FAMILY_MODEL_TYPOGRAPHIC, &typographic)) ||
		IDWriteFontCollection2_GetFontFamilyModel(typographic) != DWRITE_FONT_FAMILY_MODEL_TYPOGRAPHIC)
		return 3;
	const UINT32 count = IDWriteFontCollection2_GetFontFamilyCount(typographic);
	if (!count || count > IDWriteFontCollection2_GetFontFamilyCount(grouped))
		return 4;
	if (!fonts_name_their_family(typographic) || !fonts_name_their_family(grouped))
		return 5;
	if (!has(typographic, L"Arial") || !has(grouped, L"Arial") || has(typographic, L"No Such Family"))
		return 6;
	if (FAILED(IDWriteFactory6_QueryInterface(factory, &IID_IDWriteFactory7, (void **)&factory7)) ||
		FAILED(IDWriteFactory7_GetSystemFontCollection(factory7, FALSE, DWRITE_FONT_FAMILY_MODEL_TYPOGRAPHIC, &newest)) ||
		IDWriteFontCollection3_GetFontFamilyCount(newest) != count)
		return 7;
	/* A text format asked for by axis values keeps them and chooses its fonts by the weight and slope they stand for. */
	DWRITE_FONT_AXIS_VALUE axes[2] = {{DWRITE_FONT_AXIS_TAG_WEIGHT, 700.0f}, {DWRITE_FONT_AXIS_TAG_ITALIC, 1.0f}}, back[2] = {{0, 0}, {0, 0}};
	IDWriteTextFormat3 *format = NULL;
	if (FAILED(IDWriteFactory6_CreateTextFormat(factory, L"Arial", NULL, axes, 2, 12.0f, L"en-us", &format)) ||
		IDWriteTextFormat3_GetFontWeight(format) != DWRITE_FONT_WEIGHT_BOLD || IDWriteTextFormat3_GetFontStyle(format) != DWRITE_FONT_STYLE_ITALIC ||
		IDWriteTextFormat3_GetFontAxisValueCount(format) != 2 || FAILED(IDWriteTextFormat3_GetFontAxisValues(format, back, 2)) || back[1].value != 1.0f)
		return 8;
	/* The process ends here, so what it holds is not released one by one. */
	return 0;
}
