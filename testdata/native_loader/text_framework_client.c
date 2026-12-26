/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A program with a document of its own for the text services: what they answer and what they ask of the document is what Windows' own do. */
#include "text_document.h"

static const GUID nothing, own_value = {0x7b1ab6a1, 0x31c9, 0x4d9b, {0x9b, 1, 2, 3, 4, 5, 6, 7}}, own_attribute = {0x7b1ab6a2, 0x31c9, 0x4d9b, {0x9b, 1, 2, 3, 4, 5, 6, 7}};

/* The import libraries lack this one. */
static const GUID composing_property = {0xe12ac060, 0xaf15, 0x11d2, {0xaf, 0xc5, 0x00, 0x10, 0x5a, 0x27, 0x99, 0xb5}};

/* ---- what the program listens to ---- */

static HRESULT WINAPI any_query(void *self, REFIID iid, void **out)
{
	*out = self;
	return S_OK;
}

static HRESULT WINAPI events_begin(ITfThreadMgrEventSink *self, ITfDocumentMgr *which) { note(" document begins"); return S_OK; }
static HRESULT WINAPI events_end(ITfThreadMgrEventSink *self, ITfDocumentMgr *which) { note(" document ends"); return S_OK; }

static HRESULT WINAPI events_focus(ITfThreadMgrEventSink *self, ITfDocumentMgr *now, ITfDocumentMgr *before)
{
	note(" focus(%d,%d)", now != NULL, before != NULL);
	return S_OK;
}

static HRESULT WINAPI events_push(ITfThreadMgrEventSink *self, ITfContext *which) { note(" pushed"); return S_OK; }
static HRESULT WINAPI events_pop(ITfThreadMgrEventSink *self, ITfContext *which) { note(" popped"); return S_OK; }
static ITfThreadMgrEventSinkVtbl events_methods = {(void *)any_query, (void *)stay, (void *)stay, events_begin, events_end, events_focus, events_push, events_pop};
static ITfThreadMgrEventSink events = {&events_methods};

static HRESULT WINAPI value_change(ITfCompartmentEventSink *self, REFGUID which) { note(" value(%d)", !!IsEqualGUID(which, &own_value)); return S_OK; }
static ITfCompartmentEventSinkVtbl value_methods = {(void *)any_query, (void *)stay, (void *)stay, value_change};
static ITfCompartmentEventSink value_sink = {&value_methods};

static HRESULT WINAPI edit_end(ITfTextEditSink *self, ITfContext *context, TfEditCookie cookie, ITfEditRecord *record)
{
	BOOL selection = -1;
	const HRESULT result = CALL(record, GetSelectionStatus, &selection);
	note(" edited(%x,%d)", result, selection);
	return S_OK;
}

static ITfTextEditSinkVtbl edit_methods = {(void *)any_query, (void *)stay, (void *)stay, edit_end};
static ITfTextEditSink edit_sink = {&edit_methods};

static HRESULT WINAPI composition_end(ITfCompositionSink *self, TfEditCookie cookie, ITfComposition *which) { note(" ended by others"); return S_OK; }
static ITfCompositionSinkVtbl composition_methods = {(void *)any_query, (void *)stay, (void *)stay, composition_end};
static ITfCompositionSink composition_sink = {&composition_methods};

/* ---- a change of the document ---- */

typedef struct {
	ITfEditSessionVtbl *lpVtbl;
	void (*run)(ITfContext *context, TfEditCookie cookie);
	ITfContext *context;
} session;

static HRESULT WINAPI session_run(ITfEditSession *self, TfEditCookie cookie)
{
	const session *const own = (session *)self;
	own->run(own->context, cookie);
	return 0x12345;
}

static TfClientId client;

static void change(const char *name, ITfContext *context, DWORD flags, void (*run)(ITfContext *, TfEditCookie))
{
	static ITfEditSessionVtbl methods = {(void *)any_query, (void *)stay, (void *)stay, session_run};
	session own = {&methods, run, context};
	HRESULT inner = 0x99;
	note("%s:", name);
	const HRESULT result = CALL(context, RequestEditSession, client, (ITfEditSession *)&own, flags, &inner);
	note(" = %x %x\n", result, inner);
}

static void extent(const char *name, ITfRange *range)
{
	ITfRangeACP *place;
	LONG from = -1, count = -1;
	if (!range) {
		note(" %s none", name);
		return;
	}
	if (CALL(range, QueryInterface, &IID_ITfRangeACP, (void **)&place) == S_OK) {
		CALL(place, GetExtent, &from, &count);
		CALL(place, Release);
	}
	note(" %s %d+%d", name, from, count);
}

static void ranges(ITfContext *context, TfEditCookie cookie)
{
	ITfRange *start = NULL, *last = NULL, *copy = NULL;
	WCHAR out[32];
	ULONG got = 99;
	LONG moved = 99, compared = 99;
	BOOL yes = 99;
	TfGravity left = 9, right = 9;
	HRESULT result = CALL(context, GetStart, cookie, &start);
	note(" | %x", result);
	extent("start", start);
	result = CALL(context, GetEnd, cookie, &last);
	note(" | %x", result);
	extent("end", last);
	CALL(start, GetGravity, &left, &right);
	note(" | gravity %d %d |", left, right);
	result = CALL(start, ShiftEnd, cookie, 9, &moved, NULL);
	note(" %x %d", result, moved);
	extent("nine", start);
	result = CALL(start, GetText, cookie, 0, out, 32, &got);
	note(" | %x %d %c%c |", result, got, out[0], out[8]);
	got = 99;
	result = CALL(start, GetText, cookie, TF_TF_MOVESTART, out, 4, &got);
	note(" %x %d", result, got);
	extent("rest", start);
	result = CALL(start, Clone, &copy);
	note(" | %x", result);
	extent("copy", copy);
	result = CALL(copy, ShiftStart, cookie, 100, &moved, NULL);
	note(" | %x %d", result, moved);
	extent("far", copy);
	result = CALL(copy, ShiftStart, cookie, -100, &moved, NULL);
	note(" | %x %d", result, moved);
	extent("near", copy);
	result = CALL(copy, Collapse, cookie, TF_ANCHOR_END);
	note(" | %x", result);
	extent("collapsed", copy);
	result = CALL(copy, IsEmpty, cookie, &yes);
	note(" | %x %d", result, yes);
	result = CALL(copy, IsEqualStart, cookie, last, TF_ANCHOR_START, &yes);
	note(" | %x %d", result, yes);
	result = CALL(start, CompareStart, cookie, last, TF_ANCHOR_END, &compared);
	note(" | %x %d", result, compared);
	result = CALL(start, CompareEnd, cookie, start, TF_ANCHOR_START, &compared);
	note(" | %x %d", result, compared);
	result = CALL(start, ShiftStartToRange, cookie, last, TF_ANCHOR_START);
	note(" | %x", result);
	extent("moved", start);
	result = CALL(start, SetGravity, cookie, TF_GRAVITY_FORWARD, TF_GRAVITY_BACKWARD);
	note(" | %x", result);
	result = CALL(start, GetText, cookie + 1, 0, out, 32, &got);
	note(" | bad cookie %x", result);
	result = CALL(start, SetText, cookie, 0, L"x", 1);
	note(" | write %x", result);
	CALL(copy, Release);
	CALL(last, Release);
	CALL(start, Release);
}

static ITfComposition *composition;

static void writes(ITfContext *context, TfEditCookie cookie)
{
	ITfInsertAtSelection *insert;
	ITfRange *range = NULL, *after = NULL, *before = NULL;
	TF_SELECTION selection = {0};
	ULONG fetched = 99;
	BOOL writing = 99;
	HRESULT result = CALL(context, InWriteSession, client, &writing);
	note(" | %x %d", result, writing);
	result = CALL(context, GetSelection, cookie, TF_DEFAULT_SELECTION, 1, &selection, &fetched);
	note(" | %x %d %d", result, fetched, selection.style.ase);
	extent("selected", selection.range);
	CALL(context, GetEnd, cookie, &after);
	CALL(context, GetStart, cookie, &before);
	result = CALL(context, QueryInterface, &IID_ITfInsertAtSelection, (void **)&insert);
	note(" | %x", result);
	result = CALL(insert, InsertTextAtSelection, cookie, TF_IAS_QUERYONLY, L"new", 3, &range);
	note(" | %x", result);
	extent("place", range);
	if (range)
		CALL(range, Release);
	range = NULL;
	result = CALL(insert, InsertTextAtSelection, cookie, 0, L"new", 3, &range);
	note(" | %x", result);
	extent("inserted", range);
	extent("selected", selection.range);
	extent("end", after);
	extent("start", before);
	result = CALL(range, SetText, cookie, 0, L"longer", 6);
	note(" | %x", result);
	extent("written", range);
	extent("end", after);
	selection.range->lpVtbl->Release(selection.range);
	selection.range = range;
	selection.style = (TF_SELECTIONSTYLE){TF_AE_START, FALSE};
	result = CALL(context, SetSelection, cookie, 1, &selection);
	note(" | %x", result);
	CALL(insert, Release);
	CALL(range, Release);
	CALL(after, Release);
	CALL(before, Release);
}

static void compose(ITfContext *context, TfEditCookie cookie)
{
	ITfContextComposition *starter;
	ITfRange *range = NULL, *found = NULL;
	ITfCompositionView *view = NULL;
	IEnumITfCompositionView *all = NULL;
	ITfProperty *composing = NULL;
	VARIANT value = {.vt = VT_ERROR};
	ULONG count = 99;
	LONG moved;
	CALL(context, GetStart, cookie, &range);
	CALL(range, ShiftEnd, cookie, 3, &moved, NULL);
	CALL(context, QueryInterface, &IID_ITfContextComposition, (void **)&starter);
	HRESULT result = CALL(starter, StartComposition, cookie, range, &composition_sink, &composition);
	note(" | %x %d", result, composition != NULL);
	result = CALL(starter, EnumCompositions, &all);
	note(" | %x", result);
	if (all) {
		result = CALL(all, Next, 1, &view, &count);
		note(" %x %d %d", result, count, (void *)view == (void *)composition);
		CALL(all, Release);
	}
	if (!composition)
		return;
	result = CALL(composition, GetRange, &found);
	note(" | %x", result);
	extent("composed", found);
	result = CALL(context, GetProperty, &composing_property, &composing);
	note(" | %x", result);
	if (composing) {
		result = CALL(composing, GetValue, cookie, found, &value);
		note(" %x %d %d", result, value.vt, value.lVal);
		CALL(composing, Release);
	}
	result = CALL(found, SetText, cookie, 0, L"Mine", 4);
	note(" | %x", result);
	CALL(found, Release);
	CALL(composition, GetRange, &found);
	extent("composed", found);
	CALL(range, Collapse, cookie, TF_ANCHOR_START);
	CALL(range, ShiftEnd, cookie, 2, &moved, NULL);
	CALL(range, Collapse, cookie, TF_ANCHOR_END);
	result = CALL(composition, ShiftEnd, cookie, range);
	note(" | %x", result);
	CALL(found, Release);
	CALL(composition, GetRange, &found);
	extent("composed", found);
	CALL(range, ShiftEnd, cookie, 1, &moved, NULL);
	result = CALL(composition, ShiftEnd, cookie, range);
	note(" | %x", result);
	CALL(found, Release);
	CALL(composition, GetRange, &found);
	extent("composed", found);
	CALL(found, Release);
	CALL(range, Release);
	CALL(starter, Release);
}

static void finish(ITfContext *context, TfEditCookie cookie)
{
	ITfRange *found = NULL;
	HRESULT result = CALL(composition, EndComposition, cookie);
	note(" | %x", result);
	result = CALL(composition, GetRange, &found);
	note(" | %x %d", result, found != NULL);
	result = CALL(composition, EndComposition, cookie);
	note(" | %x", result);
	CALL(composition, Release);
	composition = NULL;
}

static void properties(ITfContext *context, TfEditCookie cookie)
{
	ITfProperty *property = NULL;
	ITfRange *range = NULL, *found = NULL;
	IEnumTfRanges *all = NULL;
	VARIANT value = {.vt = VT_ERROR};
	GUID type;
	ULONG count = 99;
	LONG moved;
	ITfCategoryMgr *categories = NULL;
	TfGuidAtom atom = 0;
	CoCreateInstance(&CLSID_TF_CategoryMgr, NULL, CLSCTX_INPROC_SERVER, &IID_ITfCategoryMgr, (void **)&categories);
	CALL(categories, RegisterGUID, &own_attribute, &atom);
	HRESULT result = CALL(context, GetProperty, &GUID_PROP_ATTRIBUTE, &property);
	note(" | %x", result);
	result = CALL(property, GetType, &type);
	note(" %x %d", result, !!IsEqualGUID(&type, &GUID_PROP_ATTRIBUTE));
	CALL(context, GetStart, cookie, &range);
	result = CALL(property, GetValue, cookie, range, &value);
	note(" | %x %d", result, value.vt);
	value.vt = VT_I4;
	value.lVal = (LONG)atom;
	result = CALL(property, SetValue, cookie, range, &value);
	note(" | empty %x", result);
	CALL(range, ShiftEnd, cookie, 6, &moved, NULL);
	result = CALL(property, SetValue, cookie, range, &value);
	note(" | %x", result);
	CALL(range, ShiftEnd, cookie, -3, &moved, NULL);
	value.vt = VT_ERROR;
	result = CALL(property, GetValue, cookie, range, &value);
	note(" | %x %d %d", result, value.vt, value.lVal == (LONG)atom);
	result = CALL(property, FindRange, cookie, range, &found, TF_ANCHOR_START);
	note(" | %x", result);
	extent("found", found);
	if (found)
		CALL(found, Release);
	result = CALL(property, Clear, cookie, range);
	note(" | %x", result);
	result = CALL(property, EnumRanges, cookie, &all, NULL);
	note(" | %x", result);
	if (all) {
		while (CALL(all, Next, 1, &found, &count) == S_OK) {
			extent("part", found);
			value.vt = VT_ERROR;
			CALL(property, GetValue, cookie, found, &value);
			note("=%d", value.vt);
			CALL(found, Release);
		}
		CALL(all, Release);
	}
	CALL(range, Release);
	CALL(property, Release);
	CALL(categories, Release);
}

/* What several properties say along the text. */
static void tracked(ITfContext *context, TfEditCookie cookie)
{
	const GUID *names[] = {&composing_property, &GUID_PROP_ATTRIBUTE};
	ITfReadOnlyProperty *property = NULL;
	IEnumTfRanges *all = NULL;
	ITfRange *found = NULL, *whole = NULL;
	LONG moved;
	HRESULT result = CALL(context, TrackProperties, names, 2, NULL, 0, &property);
	note(" | %x", result);
	if (!property)
		return;
	result = CALL(property, EnumRanges, cookie, &all, NULL);
	note(" | %x", result);
	CALL(context, GetStart, cookie, &whole);
	CALL(whole, ShiftEnd, cookie, 99, &moved, NULL);
	result = CALL(property, EnumRanges, cookie, &all, whole);
	note(" | %x", result);
	CALL(whole, Release);
	while (all && CALL(all, Next, 1, &found, NULL) == S_OK) {
		VARIANT value = {.vt = VT_ERROR};
		IEnumTfPropertyValue *list = NULL;
		TF_PROPERTYVAL one;
		extent("part", found);
		result = CALL(property, GetValue, cookie, found, &value);
		note("=%x %d", result, value.vt);
		if (value.vt == VT_UNKNOWN && CALL(value.punkVal, QueryInterface, &IID_IEnumTfPropertyValue, (void **)&list) == S_OK) {
			while (CALL(list, Next, 1, &one, NULL) == S_OK)
				note(" %s%d", IsEqualGUID(&one.guidId, names[0]) ? "c" : "a", one.varValue.vt);
			CALL(list, Release);
		}
		if (value.vt == VT_UNKNOWN)
			CALL(value.punkVal, Release);
		CALL(found, Release);
	}
	if (all)
		CALL(all, Release);
	CALL(property, Release);
}

/* ---- the services themselves ---- */

static DWORD attend(void *object, const GUID *iid, void *sink)
{
	ITfSource *source = NULL;
	DWORD cookie = 0;
	const HRESULT found = CALL((IUnknown *)object, QueryInterface, &IID_ITfSource, (void **)&source);
	const HRESULT result = source ? CALL(source, AdviseSink, iid, sink, &cookie) : E_FAIL;
	note("listen %x %x %d\n", found, result, cookie != 0);
	if (source)
		CALL(source, Release);
	return cookie;
}

static void deafen(void *object, DWORD cookie)
{
	ITfSource *source = NULL;
	CALL((IUnknown *)object, QueryInterface, &IID_ITfSource, (void **)&source);
	const HRESULT first = CALL(source, UnadviseSink, cookie), second = CALL(source, UnadviseSink, cookie);
	note("deafen %x %x\n", first, second);
	CALL(source, Release);
}

static void interfaces(const char *name, void *object)
{
	static const struct {
		const char *name;
		const GUID *iid;
	} known[] = {{"ThreadMgr", &IID_ITfThreadMgr}, {"ThreadMgrEx", &IID_ITfThreadMgrEx}, {"Source", &IID_ITfSource}, {"SourceSingle", &IID_ITfSourceSingle},
		{"KeystrokeMgr", &IID_ITfKeystrokeMgr}, {"MessagePump", &IID_ITfMessagePump}, {"ClientId", &IID_ITfClientId}, {"UIElementMgr", &IID_ITfUIElementMgr},
		{"CompartmentMgr", &IID_ITfCompartmentMgr}, {"EventSink", &IID_ITfThreadMgrEventSink}, {"DocumentMgr", &IID_ITfDocumentMgr}, {"Context", &IID_ITfContext},
		{"InsertAtSelection", &IID_ITfInsertAtSelection}, {"ContextComposition", &IID_ITfContextComposition},
		{"OwnerCompositionServices", &IID_ITfContextOwnerCompositionServices}, {"OwnerServices", &IID_ITfContextOwnerServices},
		{"MouseTracker", &IID_ITfMouseTracker}, {"ACPServices", &IID_ITextStoreACPServices}, {"Profiles", &IID_ITfInputProcessorProfiles},
		{"ProfileMgr", &IID_ITfInputProcessorProfileMgr}, {"CategoryMgr", &IID_ITfCategoryMgr}};
	note("%s:", name);
	for (int index = 0; index < LENGTH(known); ++index) {
		IUnknown *found = NULL;
		if (CALL((IUnknown *)object, QueryInterface, known[index].iid, (void **)&found) == S_OK) {
			note(" %s", known[index].name);
			CALL(found, Release);
		}
	}
	note("\n");
}

static void values(ITfCompartmentMgr *manager, const char *name)
{
	ITfCompartment *place = NULL, *open = NULL;
	IEnumGUID *all = NULL;
	VARIANT value = {.vt = VT_I4, .lVal = 5}, back = {.vt = VT_ERROR};
	GUID found;
	ULONG count = 0;
	HRESULT result = CALL(manager, GetCompartment, &own_value, &place);
	note("%s values: %x", name, result);
	result = CALL(place, GetValue, &back);
	note(" %x %d\n", result, back.vt);
	const DWORD cookie = attend(place, &IID_ITfCompartmentEventSink, &value_sink);
	note("set:");
	result = CALL(place, SetValue, client, &value);
	note(" %x", result);
	result = CALL(place, SetValue, client, &value);
	note(" again %x", result);
	value.vt = VT_UI1;
	result = CALL(place, SetValue, client, &value);
	note(" byte %x", result);
	value.vt = VT_I4;
	result = CALL(place, SetValue, 0, &value);
	note(" nobody %x", result);
	result = CALL(place, GetValue, &back);
	note(" | %x %d %d", result, back.vt, back.lVal);
	result = CALL(manager, EnumCompartments, &all);
	note(" | %x", result);
	BOOL listed = FALSE;
	while (all && CALL(all, Next, 1, &found, &count) == S_OK)
		listed = listed || IsEqualGUID(&found, &own_value);
	note(" %d\n", listed);
	if (all)
		CALL(all, Release);
	deafen(place, cookie);
	result = CALL(manager, ClearCompartment, client, &own_value);
	note("cleared %x", result);
	back.vt = VT_ERROR;
	result = CALL(place, GetValue, &back);
	note(" %x %d", result, back.vt);
	result = CALL(manager, ClearCompartment, client, &own_attribute);
	note(" none %x", result);
	result = CALL(manager, GetCompartment, &GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &open);
	note(" | %x", result);
	back.vt = VT_ERROR;
	result = CALL(open, GetValue, &back);
	note(" %x %d\n", result, back.vt);
	CALL(open, Release);
	CALL(place, Release);
}

static void categories(void)
{
	ITfCategoryMgr *manager = NULL;
	GUID back;
	TfGuidAtom first = 0, second = 0;
	BOOL equal = 9;
	DWORD number = 9;
	IEnumGUID *all = NULL;
	HRESULT result = CoCreateInstance(&CLSID_TF_CategoryMgr, NULL, CLSCTX_INPROC_SERVER, &IID_ITfCategoryMgr, (void **)&manager);
	note("categories %x", result);
	result = CALL(manager, RegisterGUID, &own_value, &first);
	note(" | %x %d", result, first != 0);
	result = CALL(manager, RegisterGUID, &own_value, &second);
	note(" %x %d", result, first == second);
	result = CALL(manager, GetGUID, first, &back);
	note(" | %x %d", result, !!IsEqualGUID(&back, &own_value));
	result = CALL(manager, GetGUID, 0xdead, &back);
	note(" | %x %d", result, !!IsEqualGUID(&back, &nothing));
	result = CALL(manager, IsEqualTfGuidAtom, first, &own_value, &equal);
	note(" | %x %d", result, equal);
	result = CALL(manager, GetGUIDDWORD, &own_value, &number);
	note(" | %x %d", result, number);
	result = CALL(manager, EnumItemsInCategory, &own_value, &all);
	note(" | %x\n", result);
	if (all)
		CALL(all, Release);
	CALL(manager, Release);
}

static void profiles(void)
{
	ITfInputProcessorProfiles *own = NULL;
	ITfInputProcessorProfileMgr *manager = NULL;
	IEnumGUID *all = NULL;
	IEnumTfLanguageProfiles *of_language = NULL;
	IEnumTfInputProcessorProfiles *every = NULL;
	TF_INPUTPROCESSORPROFILE active = {0};
	LANGID language = 0, *languages = NULL;
	ULONG count = 0;
	CLSID class;
	GUID profile;
	HRESULT result = CoCreateInstance(&CLSID_TF_InputProcessorProfiles, NULL, CLSCTX_INPROC_SERVER, &IID_ITfInputProcessorProfiles, (void **)&own);
	note("profiles %x", result);
	result = CALL(own, GetCurrentLanguage, &language);
	note(" | %x %d", result, language == LOWORD(GetKeyboardLayout(0)));
	result = CALL(own, GetLanguageList, &languages, &count);
	note(" | %x %d", result, count > 0 && languages);
	CoTaskMemFree(languages);
	result = CALL(own, EnumInputProcessorInfo, &all);
	note(" | %x", result);
	if (all)
		CALL(all, Release);
	result = CALL(own, EnumLanguageProfiles, language, &of_language);
	note(" | %x", result);
	if (of_language)
		CALL(of_language, Release);
	result = CALL(own, GetDefaultLanguageProfile, language, &GUID_TFCAT_TIP_KEYBOARD, &class, &profile);
	note(" | %x %d", result, !!IsEqualGUID(&class, &nothing));
	result = CALL(own, QueryInterface, &IID_ITfInputProcessorProfileMgr, (void **)&manager);
	note(" | %x", result);
	result = CALL(manager, GetActiveProfile, &GUID_TFCAT_TIP_KEYBOARD, &active);
	note(" | %x %d %d %d", result, active.dwProfileType, active.langid == language, active.dwFlags);
	result = CALL(manager, EnumProfiles, 0, &every);
	note(" | %x\n", result);
	if (every)
		CALL(every, Release);
	CALL(manager, Release);
	CALL(own, Release);
}

static void keys(ITfThreadMgr *manager)
{
	const TF_PRESERVEDKEY key = {'K', TF_MOD_CONTROL};
	ITfKeystrokeMgr *own = NULL;
	ITfMessagePump *pump = NULL;
	BOOL eaten = 9, found = 9;
	CLSID class;
	GUID command;
	MSG message;
	CALL(manager, QueryInterface, &IID_ITfKeystrokeMgr, (void **)&own);
	HRESULT result = CALL(own, TestKeyDown, 'A', 0, &eaten);
	note("keys %x %d", result, eaten);
	eaten = 9;
	result = CALL(own, KeyDown, 'A', 0, &eaten);
	note(" | %x %d", result, eaten);
	eaten = 9;
	result = CALL(own, KeyUp, 'A', 0, &eaten);
	note(" | %x %d", result, eaten);
	result = CALL(own, GetForeground, &class);
	note(" | %x %d", result, !!IsEqualGUID(&class, &nothing));
	result = CALL(own, PreserveKey, client, &own_value, &key, L"own", 3);
	note(" | %x", result);
	result = CALL(own, PreserveKey, client, &own_value, &key, L"own", 3);
	note(" %x", result);
	result = CALL(own, IsPreservedKey, &own_value, &key, &found);
	note(" | %x %d", result, found);
	result = CALL(own, GetPreservedKey, NULL, &key, &command);
	note(" | %x", result);
	result = CALL(own, UnpreserveKey, &own_value, &key);
	note(" | %x", result);
	result = CALL(own, UnpreserveKey, &own_value, &key);
	note(" %x", result);
	CALL(manager, QueryInterface, &IID_ITfMessagePump, (void **)&pump);
	PostThreadMessageW(GetCurrentThreadId(), WM_USER + 5, 1, 2);
	result = CALL(pump, PeekMessageW, &message, NULL, WM_USER, WM_USER + 9, PM_REMOVE, &found);
	note(" | %x %d %x", result, found, message.message);
	result = CALL(pump, PeekMessageW, &message, NULL, WM_USER, WM_USER + 9, PM_REMOVE, &found);
	note(" | %x %d\n", result, found);
	CALL(pump, Release);
	CALL(own, Release);
}

static void documents(ITfThreadMgr *manager)
{
	ITfDocumentMgr *document = NULL, *second = NULL, *found = NULL, *before = (void *)1;
	ITfContext *context = NULL, *upper = NULL, *third = NULL, *top = NULL;
	IEnumTfContexts *all = NULL;
	IEnumTfDocumentMgrs *documents = NULL;
	ITfCompartmentMgr *compartments = NULL;
	ITfContextOwnerCompositionServices *ending = NULL;
	ITfContextView *view = NULL;
	TfEditCookie cookie = 0;
	TF_STATUS status = {9, 9};
	ULONG count = 0;
	RECT place;
	BOOL clipped = 9;
	HWND shown = NULL;
	const DWORD cookie_events = attend(manager, &IID_ITfThreadMgrEventSink, &events);
	note("document:");
	HRESULT result = CALL(manager, CreateDocumentMgr, &document);
	note(" %x", result);
	result = CALL(document, GetTop, &top);
	note(" | %x %d", result, top != NULL);
	result = CALL(document, GetBase, &top);
	note(" | %x %d", result, top != NULL);
	result = CALL(manager, GetFocus, &found);
	note(" | %x %d\n", result, found != NULL);
	interfaces("document", document);
	note("context:");
	result = CALL(document, CreateContext, client, 0, (IUnknown *)&store, &context, &cookie);
	note(" %x %d\n", result, cookie != 0);
	interfaces("context", context);
	note("push:");
	result = CALL(document, Push, context);
	note(" = %x", result);
	result = CALL(document, GetTop, &top);
	note(" | %x %d", result, top == context);
	CALL(top, Release);
	result = CALL(document, CreateContext, client, 0, NULL, &upper, &cookie);
	note(" | %x", result);
	result = CALL(document, CreateContext, client, 0, NULL, &third, &cookie);
	note(" %x", result);
	result = CALL(document, Push, upper);
	note(" = %x", result);
	result = CALL(document, Push, third);
	note(" = %x", result);
	result = CALL(document, EnumContexts, &all);
	while (all && CALL(all, Next, 1, &top, &count) == S_OK) {
		note(" %s", top == context ? "lower" : "upper");
		CALL(top, Release);
	}
	if (all)
		CALL(all, Release);
	result = CALL(document, Pop, 0);
	note(" | pop %x", result);
	result = CALL(document, Pop, 0);
	note(" pop %x\n", result);
	CALL(upper, Release);
	CALL(third, Release);

	note("focus:");
	result = CALL(manager, SetFocus, document);
	note(" = %x", result);
	result = CALL(manager, GetFocus, &found);
	note(" | %x %d", result, found == document);
	if (found)
		CALL(found, Release);
	result = CALL(manager, SetFocus, document);
	note(" again = %x", result);
	CALL(manager, CreateDocumentMgr, &second);
	result = CALL(manager, AssociateFocus, window, second, &before);
	note(" | associate = %x %d", result, before != NULL);
	result = CALL(manager, AssociateFocus, window, NULL, &before);
	note(" | %x %d", result, before == second);
	result = CALL(manager, EnumDocumentMgrs, &documents);
	note(" | %x", result);
	count = 0;
	while (documents && CALL(documents, Next, 1, &found, NULL) == S_OK) {
		++count;
		CALL(found, Release);
	}
	if (documents)
		CALL(documents, Release);
	note(" %d\n", count);

	const DWORD cookie_edit = attend(context, &IID_ITfTextEditSink, &edit_sink);
	/* These three are not in the headers: the status, the layout and the transactions of a text. */
	static const GUID more[] = {{0x6b7d8d73, 0xb267, 0x4f69, {0xb3, 0x2e, 0x1c, 0xa3, 0x21, 0xce, 0x4f, 0x45}},
		{0x2af2d06a, 0xdd5b, 0x4927, {0xa0, 0xb4, 0x54, 0xf1, 0x9c, 0x91, 0xfa, 0xde}}, {0x708fbf70, 0xb520, 0x416b, {0xb0, 0x6c, 0x2c, 0x41, 0xab, 0x44, 0xf8, 0xba}},
		{0x7b1ab6a1, 0x31c9, 0x4d9b, {0x9b, 1, 2, 3, 4, 5, 6, 7}}};
	for (int index = 0; index < LENGTH(more); ++index)
		deafen(context, attend(context, &more[index], &edit_sink));
	result = CALL(context, GetStatus, &status);
	note("status %x %x %x", result, status.dwDynamicFlags, status.dwStaticFlags);
	result = CALL(context, GetDocumentMgr, &found);
	note(" | %x %d\n", result, found == document);
	if (found)
		CALL(found, Release);
	result = CALL(context, GetActiveView, &view);
	note("view %x", result);
	if (view) {
		result = CALL(view, GetWnd, &shown);
		note(" %x %d", result, shown == window);
		result = CALL(view, GetScreenExt, &place);
		note(" %x %d", result, place.right);
		CALL(view, Release);
	}
	note(" %d\n", clipped);

	change("ranges", context, TF_ES_SYNC | TF_ES_READ, ranges);
	change("write", context, TF_ES_SYNC | TF_ES_READWRITE, writes);
	change("later", context, TF_ES_ASYNCDONTCARE | TF_ES_READ, ranges);
	refuse = TRUE;
	change("refused", context, TF_ES_SYNC | TF_ES_READ, ranges);
	refuse = FALSE;
	change("compose", context, TF_ES_SYNC | TF_ES_READWRITE, compose);
	change("finish", context, TF_ES_SYNC | TF_ES_READWRITE, finish);
	change("compose", context, TF_ES_SYNC | TF_ES_READWRITE, compose);
	result = CALL(context, QueryInterface, &IID_ITfContextOwnerCompositionServices, (void **)&ending);
	note("end others' %x", result);
	if (ending) {
		result = CALL(ending, TerminateComposition, NULL);
		note(" = %x\n", result);
		CALL(ending, Release);
	}
	composition = NULL;
	change("properties", context, TF_ES_SYNC | TF_ES_READWRITE, properties);
	change("compose", context, TF_ES_SYNC | TF_ES_READWRITE, compose);
	change("tracked", context, TF_ES_SYNC | TF_ES_READ, tracked);
	change("finish", context, TF_ES_SYNC | TF_ES_READWRITE, finish);
	change("tracked", context, TF_ES_SYNC | TF_ES_READ, tracked);
	note("text %d %d %d", length, selected_from, selected_to);
	for (LONG index = 0; index < length; ++index)
		note(index ? "%c" : " %c", text[index]);
	note("\nthe program writes:");
	if (services) {
		const TS_TEXTCHANGE typed = {0, 0, 1};
		result = CALL(services, OnTextChange, 0, &typed);
		note(" %x", result);
		result = CALL(services, OnSelectionChange);
		note(" %x", result);
		silent = TRUE;
		result = CALL(services, OnLayoutChange, TS_LC_CHANGE, 7);
		silent = FALSE;
		note(" %x\n", result);
	}
	CALL(document, QueryInterface, &IID_ITfCompartmentMgr, (void **)&compartments);
	if (compartments) {
		values(compartments, "document");
		CALL(compartments, Release);
	}
	deafen(context, cookie_edit);
	note("leave:");
	result = CALL(manager, SetFocus, NULL);
	note(" = %x", result);
	result = CALL(document, Pop, TF_POPF_ALL);
	note(" = %x", result);
	result = CALL(document, Pop, TF_POPF_ALL);
	note(" = %x", result);
	CALL(second, Release);
	CALL(context, Release);
	CALL(document, Release);
	note("\n");
	deafen(manager, cookie_events);
}

/* What Windows answers, line by line. */
static const char *const expected[] = {
	"manager 0",
	"manager: ThreadMgr ThreadMgrEx Source SourceSingle KeystrokeMgr MessagePump ClientId UIElementMgr CompartmentMgr CategoryMgr",
	"existing 0 1 | 0 | 0 1 | 0 1 | 0 | 0 80000000 | 0 1 0 | 0",
	"categories 0 | 0 1 0 1 | 0 1 | 80004005 1 | 0 1 | 80004005 0 | 0",
	"profiles 0 | 0 1 | 0 1 | 0 | 0 | 0 1 | 0 | 0 2 1 3 | 0",
	"keys 0 0 | 0 0 | 0 0 | 1 1 | 80070057 80070057 | 1 0 | 80070057 | 80040200 80040200 | 0 1 405 | 0 0",
	"global values: 0 1 0",
	"listen 0 0 1",
	"set: value(1) 0 value(1) again 0 byte 80070057 value(1) nobody 0 | 0 3 5 | 0 1",
	"deafen 0 80040200",
	"cleared 0 8000ffff 10 none 80040200 | 0 1 0",
	"thread values: 0 1 0",
	"listen 0 0 1",
	"set: value(1) 0 value(1) again 0 byte 80070057 value(1) nobody 0 | 0 3 5 | 0 1",
	"deafen 0 80040200",
	"cleared 0 8000ffff 10 none 80040200 | 0 1 0",
	"listen 0 0 1",
	"document: 0 | 0 1 | 0 1 | 0 1",
	"document: Source CompartmentMgr DocumentMgr",
	"context: 0 1",
	"context: Source SourceSingle CompartmentMgr Context InsertAtSelection ContextComposition OwnerCompositionServices OwnerServices"
		" MouseTracker",
	"push: advise(1f) document begins pushed = 0 | 0 1 | 0 0 pushed = 0 = 80040501 lower upper popped | pop 0 pop 80004005",
	"focus: focus(1,1) = 0 | 0 1 focus(1,1) again = 0 focus(1,1) | associate = 0 1 focus(0,1) | 0 1 | 0 3",
	"listen 0 0 1",
	"listen 0 0 1",
	"deafen 0 80040200",
	"listen 0 0 1",
	"deafen 0 80040200",
	"listen 0 0 1",
	"deafen 0 80040200",
	"listen 0 80040202 1",
	"deafen 80070057 80070057",
	"status 0 0 8 | 0 1",
	"view 0 0 1 0 400 9",
	"ranges: lock(3) | 0 start 0+0 | 0 end 14+0 | gravity 0 1 | 0 9 nine 0+9 | 0 9 Tt | 0 4 rest 4+5 | 0 copy 4+5 | 0 10 far 14+0 | 0"
		" -14 near 0+14 | 0 collapsed 14+0 | 0 1 | 0 1 | 0 -1 | 0 1 | 0 moved 14+0 | 0 | bad cookie 80040201 | write 80040201 unlock = 0"
		" 12345",
	"write: lock(7) | 0 1 | 0 1 2 selected 4+5 | 0 insert(2,3) | 0 place 4+5 insert(0,3) composition begins composition ends | 0"
		" inserted 4+3 selected 4+3 end 12+0 start 0+0 composition begins set(0,4,7,6) composition changes(-1+-1) composition ends | 0"
		" written 4+6 end 15+0 select(4,10,1) | 0 edited(0,1) unlock = 0 12345",
	"later: lock(2) | 0 start 0+0 | 0 end 15+0 | gravity 0 1 | 0 9 nine 0+9 | 0 9 Te | 0 4 rest 4+5 | 0 copy 4+5 | 0 11 far 15+0 | 0"
		" -15 near 0+15 | 0 collapsed 15+0 | 0 1 | 0 1 | 0 -1 | 0 1 | 0 moved 15+0 | 0 | bad cookie 80040201 | write 80040201 unlock = 0 0",
	"refused: lock(3) = 0 80040208",
	"compose: lock(7) composition begins | 0 1 | 0 0 1 0 | 0 composed 0+3 | 0 0 3 1 set(0,0,3,4) composition changes(-1+-1) | 0"
		" composed 0+4 composition changes(0+2) | 0 composed 0+2 composition changes(0+3) | 0 composed 0+3 edited(0,0) unlock = 0 12345",
	"finish: lock(7) composition ends | 0 | 8000ffff 0 | 8000ffff edited(0,0) unlock = 0 12345",
	"compose: lock(7) composition begins | 0 1 | 0 0 1 0 | 0 composed 0+3 | 0 0 3 1 set(0,0,3,4) composition changes(-1+-1) | 0"
		" composed 0+4 composition changes(0+2) | 0 composed 0+2 composition changes(0+3) | 0 composed 0+3 edited(0,0) unlock = 0 12345",
	"end others' 0 lock(7) ended by others composition ends edited(0,0) unlock = 0",
	"properties: lock(7) | 0 0 1 | 1 0 | empty 80070057 | 0 | 0 3 1 | 0 found 0+6 | 0 | 0 part 3+3=3 edited(0,0) unlock = 0 12345",
	"compose: lock(7) composition begins | 0 1 | 0 0 1 0 | 0 composed 0+3 | 0 0 3 1 set(0,0,3,4) composition changes(-1+-1) | 0"
		" composed 0+4 composition changes(0+2) | 0 composed 0+2 composition changes(0+3) | 0 composed 0+3 edited(0,0) unlock = 0 12345",
	"tracked: lock(3) | 0 | 80070057 | 0 part 0+3=0 13 c3 a0 part 3+1=0 13 c0 a0 part 4+3=0 13 c0 a3 part 7+11=0 13 c0 a0 unlock = 0"
		" 12345",
	"finish: lock(7) composition ends | 0 | 8000ffff 0 | 8000ffff edited(0,0) unlock = 0 12345",
	"tracked: lock(3) | 0 | 80070057 | 0 part 0+4=0 13 c0 a0 part 4+3=0 13 c0 a3 part 7+11=0 13 c0 a0 unlock = 0 12345",
	"text 18 4 10 Mineee longer line",
	"the program writes: lock(2) edited(0,0) unlock 0 lock(2) edited(0,1) unlock 0 0",
	"document values: 0 1 0",
	"listen 0 0 1",
	"set: value(1) 0 value(1) again 0 byte 80070057 value(1) nobody 0 | 0 3 5 | 0 1",
	"deafen 0 80040200",
	"cleared 0 8000ffff 10 none 80040200 | 0 1 0",
	"deafen 0 80040200",
	"leave: = 0 popped unadvise document ends = 0 = 80004005",
	"deafen 0 80040200",
	"deactivate 0 0",
};

/* Compares what was written down with what Windows answers. */
static void check(void)
{
	const char *at = lines;
	int failures = 0;
	char message[2048];
	*end = 0;
	for (int index = 0; index < LENGTH(expected); ++index) {
		const char *wanted = expected[index], *last = at;
		while (*last && *last != '\n')
			++last;
		const char *from = at;
		while (from < last && *wanted == *from) {
			++wanted;
			++from;
		}
		if (from < last || *wanted) {
			++failures;
			say(message, wsprintfA(message, "FAIL line %d at %d, wanted:\n", index + 1, (int)(from - at)));
			say(expected[index], lstrlenA(expected[index]));
			say("\n", 1);
			say(at, (int)(last - at));
			say("\n", 1);
		}
		at = *last ? last + 1 : last;
	}
	if (*at)
		++failures;
	if (!failures)
		say(message, wsprintfA(message, "%d checks passed\n", LENGTH(expected)));
}

#ifdef __i386__
#define ENTRY __attribute__((force_align_arg_pointer))
#else
#define ENTRY
#endif

ENTRY void raven_entry(void)
{
	ITfThreadMgr *manager = NULL, *same = NULL;
	ITfThreadMgrEx *newer = NULL;
	ITfCompartmentMgr *global = NULL, *own = NULL;
	ITfClientId *ids = NULL;
	TfClientId again = 0;
	DWORD flags = 9;
	BOOL focused = 9;
	CoInitialize(NULL);
	window = CreateWindowExW(0, L"Static", L"own", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 10, 10, 200, 100, NULL, NULL, NULL, NULL);
	SetForegroundWindow(window);
	SetFocus(window);
	HRESULT result = CoCreateInstance(&CLSID_TF_ThreadMgr, NULL, CLSCTX_INPROC_SERVER, &IID_ITfThreadMgr, (void **)&manager);
	note("manager %x\n", result);
	if (!manager)
		goto done;
	interfaces("manager", manager);
	HRESULT (WINAPI *existing)(ITfThreadMgr **) = (void *)GetProcAddress(LoadLibraryW(L"msctf.dll"), "TF_GetThreadMgr");
	result = existing(&same);
	note("existing %x %d", result, same == manager);
	if (same)
		CALL(same, Release);
	result = CALL(manager, IsThreadFocus, &focused);
	note(" | %x", result);
	result = CALL(manager, Activate, &client);
	note(" | %x %d", result, client != 0);
	result = CALL(manager, Activate, &again);
	note(" | %x %d", result, client == again);
	result = CALL(manager, Deactivate);
	note(" | %x", result);
	CALL(manager, QueryInterface, &IID_ITfThreadMgrEx, (void **)&newer);
	result = CALL(newer, GetActiveFlags, &flags);
	note(" | %x %x", result, flags);
	CALL(manager, QueryInterface, &IID_ITfClientId, (void **)&ids);
	again = 0;
	result = CALL(ids, GetClientId, &own_value, &again);
	note(" | %x %d %d", result, again != 0, again == client);
	result = CALL(manager, GetGlobalCompartment, &global);
	note(" | %x\n", result);
	CALL(ids, Release);
	CALL(newer, Release);
	categories();
	profiles();
	keys(manager);
	values(global, "global");
	CALL(global, Release);
	CALL(manager, QueryInterface, &IID_ITfCompartmentMgr, (void **)&own);
	values(own, "thread");
	CALL(own, Release);
	documents(manager);
	result = CALL(manager, Deactivate);
	note("deactivate %x", result);
	result = CALL(manager, Deactivate);
	note(" %x\n", result);
	CALL(manager, Release);
done:
	check();
	ExitProcess(0);
}
