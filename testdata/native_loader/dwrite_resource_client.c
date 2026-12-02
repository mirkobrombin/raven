/* A face of the newest kinds and the resource it comes from, references to a font file with simulations and axis values, and the font
   fallback that maps by axis values. The exit code names the first check that failed. */
#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwrite_3.h>

typedef HRESULT (WINAPI *create_function)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);

/* A text of one character, for the fallback to map. */
static const WCHAR letter[] = L"A";
static HRESULT STDMETHODCALLTYPE source_query(IDWriteTextAnalysisSource *self, REFIID iid, void **out) { *out = self; return S_OK; }
static ULONG STDMETHODCALLTYPE source_ref(IDWriteTextAnalysisSource *self) { return 1; }
static HRESULT STDMETHODCALLTYPE source_text(IDWriteTextAnalysisSource *self, UINT32 at, const WCHAR **text, UINT32 *length)
{
	*text = at < 1 ? letter + at : NULL;
	*length = at < 1 ? 1 - at : 0;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE source_before(IDWriteTextAnalysisSource *self, UINT32 at, const WCHAR **text, UINT32 *length) { *text = NULL; *length = 0; return S_OK; }
static DWRITE_READING_DIRECTION STDMETHODCALLTYPE source_direction(IDWriteTextAnalysisSource *self) { return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT; }
static HRESULT STDMETHODCALLTYPE source_locale(IDWriteTextAnalysisSource *self, UINT32 at, UINT32 *length, const WCHAR **name) { *name = L"en-us"; *length = 1; return S_OK; }
static HRESULT STDMETHODCALLTYPE source_substitution(IDWriteTextAnalysisSource *self, UINT32 at, UINT32 *length, IDWriteNumberSubstitution **out) { *out = NULL; *length = 1; return S_OK; }
static IDWriteTextAnalysisSourceVtbl source_vtbl = {source_query, source_ref, source_ref, source_text, source_before, source_direction, source_locale, source_substitution};
static IDWriteTextAnalysisSource source = {&source_vtbl};

int raven_entry(void)
{
	create_function create = (create_function)GetProcAddress(LoadLibraryW(L"dwrite.dll"), "DWriteCreateFactory");
	IDWriteFactory6 *factory = NULL;
	IDWriteFontCollection *collection = NULL;
	IDWriteFontFamily *family = NULL;
	IDWriteFont *font = NULL, *chosen = NULL;
	IDWriteFontFace5 *face = NULL, *again = NULL, *mapped = NULL;
	IDWriteFontFile *file = NULL;
	IDWriteFontResource *resource = NULL, *missing = (IDWriteFontResource *)1;
	IDWriteFontFaceReference *bold = NULL, *bold_again = NULL, *plain = NULL;
	IDWriteFontFaceReference1 *heavy = NULL;
	IDWriteFontFace3 *bold_face = NULL;
	IDWriteFontFallback *system = NULL;
	IDWriteFontFallback1 *by_axes = NULL;
	UINT32 index = 0, count = 1, length = 0;
	WINBOOL exists = FALSE;
	FLOAT scale = 0;
	DWRITE_FONT_AXIS_VALUE weight = {DWRITE_FONT_AXIS_TAG_WEIGHT, 700.0f}, back = {0, 0};
	if (!create || FAILED(create(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory6, (IUnknown **)&factory)) ||
		FAILED(IDWriteFactory_GetSystemFontCollection((IDWriteFactory *)factory, &collection, FALSE)) ||
		FAILED(IDWriteFontCollection_FindFamilyName(collection, L"Arial", &index, &exists)) || !exists ||
		FAILED(IDWriteFontCollection_GetFontFamily(collection, index, &family)) || FAILED(IDWriteFontFamily_GetFont(family, 0, &font)) ||
		FAILED(IDWriteFont_CreateFontFace(font, (IDWriteFontFace **)&again)) ||
		FAILED(IDWriteFontFace_QueryInterface((IDWriteFontFace *)again, &IID_IDWriteFontFace5, (void **)&face)))
		return 1;
	/* The face is drawn from outlines and has no axes; its resource is of its own file and index and makes the same face again. */
	if (!(IDWriteFontFace5_GetGlyphImageFormats(face) & (DWRITE_GLYPH_IMAGE_FORMATS_TRUETYPE | DWRITE_GLYPH_IMAGE_FORMATS_CFF)) ||
		IDWriteFontFace5_HasVariations(face) || IDWriteFontFace5_GetFontAxisValueCount(face))
		return 2;
	if (FAILED(IDWriteFontFace5_GetFontResource(face, &resource)) || IDWriteFontResource_GetFontFaceIndex(resource) != IDWriteFontFace5_GetIndex(face) ||
		IDWriteFontResource_HasVariations(resource) || IDWriteFontResource_GetFontAxisCount(resource) ||
		FAILED(IDWriteFontResource_CreateFontFace(resource, DWRITE_FONT_SIMULATIONS_NONE, NULL, 0, &again)) ||
		!IDWriteFontFace5_Equals(face, (IDWriteFontFace *)again))
		return 3;
	if (FAILED(IDWriteFontFace5_GetFiles(face, &count, &file)) || FAILED(IDWriteFactory6_CreateFontResource(factory, file, 0, &resource)) ||
		IDWriteFactory6_CreateFontResource(factory, file, 99, &missing) != E_INVALIDARG || missing)
		return 4;
	/* References to the file keep their simulations and axis values, and two that name the same face are equal. */
	if (FAILED(IDWriteFactory6_CreateFontFaceReference_(factory, file, 0, DWRITE_FONT_SIMULATIONS_BOLD, &bold)) ||
		FAILED(IDWriteFactory6_CreateFontFaceReference_(factory, file, 0, DWRITE_FONT_SIMULATIONS_BOLD, &bold_again)) ||
		FAILED(IDWriteFactory6_CreateFontFaceReference_(factory, file, 0, DWRITE_FONT_SIMULATIONS_NONE, &plain)) ||
		!IDWriteFontFaceReference_Equals(bold, bold_again) || IDWriteFontFaceReference_Equals(bold, plain) || !IDWriteFontFaceReference_GetFileSize(bold))
		return 5;
	if (FAILED(IDWriteFontFaceReference_CreateFontFace(bold, &bold_face)) || IDWriteFontFace3_GetSimulations(bold_face) != DWRITE_FONT_SIMULATIONS_BOLD ||
		IDWriteFontFace5_Equals(face, (IDWriteFontFace *)bold_face))
		return 6;
	if (FAILED(IDWriteFactory6_CreateFontFaceReference(factory, file, 0, DWRITE_FONT_SIMULATIONS_NONE, &weight, 1, &heavy)) ||
		IDWriteFontFaceReference1_GetFontAxisValueCount(heavy) != 1 || FAILED(IDWriteFontFaceReference1_GetFontAxisValues(heavy, &back, 1)) ||
		back.axisTag != weight.axisTag || back.value != 700.0f)
		return 7;
	/* The system fallback maps by axis values to a face. */
	if (FAILED(IDWriteFactory6_GetSystemFontFallback(factory, &system)) ||
		FAILED(IDWriteFontFallback_QueryInterface(system, &IID_IDWriteFontFallback1, (void **)&by_axes)) ||
		FAILED(IDWriteFontFallback1_MapCharacters(by_axes, &source, 0, 1, collection, L"Arial", &weight, 1, &length, &scale, &mapped)) ||
		!mapped || length != 1 || scale != 1.0f)
		return 8;
	/* The weight axis chose the font, as the family chooses for that weight. */
	if (FAILED(IDWriteFontFamily_GetFirstMatchingFont(family, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &chosen)) ||
		IDWriteFontFace5_GetWeight(mapped) != IDWriteFont_GetWeight(chosen))
		return 9;
	return 0;
}
