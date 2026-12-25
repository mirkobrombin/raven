/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A program whose text is a document of the text services, into which scripts/native-input-method.py composes as the desktop's input method
 * does. No message of input methods may reach its window. The exit code is the line of the first check that failed. */
#include "text_document.h"

static const WCHAR first[] = L"\x306b", second[] = L"\x65e5\x672c", settled[] = L"\x65e5\x672c\x8a9e";

static void fail(int line) { ExitProcess(line & 255 ? line : line + 1); }

#define CHECK(condition) do { if (!(condition)) fail(__LINE__); } while (0)

static int seen;

/* The document held "The first line" with its second word selected, which the composed text takes the place of. */
static BOOL holds(const WCHAR *wanted)
{
	const int count = lstrlenW(wanted);
	for (int index = 0; index < count; ++index)
		if (text[4 + index] != wanted[index])
			return FALSE;
	return length == 9 + count && text[4 + count] == ' ' && text[0] == 'T';
}

static HRESULT WINAPI any_query(void *self, REFIID iid, void **out)
{
	*out = self;
	return S_OK;
}

static HRESULT WINAPI edited(ITfTextEditSink *self, ITfContext *context, TfEditCookie cookie, ITfEditRecord *record)
{
	ITfContextComposition *compositions;
	IEnumITfCompositionView *all;
	ITfCompositionView *view = NULL;
	ITfProperty *property;
	ITfRange *range;
	VARIANT value;
	CHECK(CALL(context, QueryInterface, &IID_ITfContextComposition, (void **)&compositions) == S_OK);
	CHECK(CALL(compositions, EnumCompositions, &all) == S_OK);
	const BOOL composing = CALL(all, Next, 1, &view, NULL) == S_OK;
	if (composing) {
		CHECK(holds(seen ? second : first) || holds(first));
		seen = holds(second) ? 2 : 1;
		/* How the text looks is said along it. */
		CHECK(CALL(view, GetRange, &range) == S_OK && CALL(context, GetProperty, &GUID_PROP_ATTRIBUTE, &property) == S_OK);
		CHECK(CALL(property, GetValue, cookie, range, &value) == S_OK && value.vt == VT_I4 && value.lVal);
		CALL(property, Release);
		CALL(range, Release);
		CALL(view, Release);
	} else {
		CHECK(seen == 2 && holds(settled) && selected_from == 7 && selected_to == 7);
		PostQuitMessage(0);
	}
	CALL(all, Release);
	CALL(compositions, Release);
	return S_OK;
}

static ITfTextEditSinkVtbl edit_methods = {(void *)any_query, (void *)stay, (void *)stay, edited};
static ITfTextEditSink edit_sink = {&edit_methods};

static LRESULT CALLBACK procedure(HWND handle, UINT message, WPARAM wparam, LPARAM lparam)
{
	CHECK(message != WM_IME_STARTCOMPOSITION && message != WM_IME_COMPOSITION && message != WM_CHAR);
	return DefWindowProcW(handle, message, wparam, lparam);
}

#ifdef __i386__
#define ENTRY __attribute__((force_align_arg_pointer))
#else
#define ENTRY
#endif

ENTRY void raven_entry(void)
{
	const WNDCLASSW definition = {.lpfnWndProc = procedure, .hInstance = GetModuleHandleW(NULL), .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1),
		.lpszClassName = L"ComposedDocument"};
	ITfThreadMgr *manager;
	ITfDocumentMgr *document;
	ITfContext *context;
	ITfSource *source;
	TfClientId client;
	TfEditCookie cookie;
	DWORD listening;
	MSG message;
	silent = TRUE;
	CHECK(SUCCEEDED(CoInitialize(NULL)) && RegisterClassW(&definition));
	CHECK(CoCreateInstance(&CLSID_TF_ThreadMgr, NULL, CLSCTX_INPROC_SERVER, &IID_ITfThreadMgr, (void **)&manager) == S_OK);
	CHECK(CALL(manager, Activate, &client) == S_OK && CALL(manager, CreateDocumentMgr, &document) == S_OK);
	CHECK(CALL(document, CreateContext, client, 0, (IUnknown *)&store, &context, &cookie) == S_OK && CALL(document, Push, context) == S_OK);
	CHECK(CALL(context, QueryInterface, &IID_ITfSource, (void **)&source) == S_OK);
	CHECK(CALL(source, AdviseSink, &IID_ITfTextEditSink, (IUnknown *)&edit_sink, &listening) == S_OK);
	window = CreateWindowExW(0, definition.lpszClassName, L"Document", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 500, 300, NULL, NULL, definition.hInstance, NULL);
	CHECK(window && CALL(manager, SetFocus, document) == S_OK);
	SetFocus(window);
	while (GetMessageW(&message, NULL, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	ExitProcess(0);
}
