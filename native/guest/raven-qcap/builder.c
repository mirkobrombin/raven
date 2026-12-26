/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the builder that finds the pins and interfaces around a filter and joins one with a renderer, for sources of film and for
 * cameras alike. The first version of the interface has the same calls with fewer arguments. */
#include "qcap.h"

typedef struct {
	ICaptureGraphBuilder2 face;
	ICaptureGraphBuilder older;
	joint joint;
	/* The class of the first version gives that version alone, and that of the second its own. */
	BOOL first;
	IGraphBuilder *graph;
} builder;

static builder *builder_of(void *face) { return CONTAINING_RECORD(face, builder, face); }
static builder *of_older(void *face) { return CONTAINING_RECORD(face, builder, older); }

/* ---- pins ---- */

/* The category a pin tells of itself. */
static BOOL has_category(IPin *pin, const GUID *wanted)
{
	IKsPropertySet *set = NULL;
	GUID found;
	DWORD size = 0;
	BOOL right = FALSE;
	if (FAILED(IPin_QueryInterface(pin, &IID_IKsPropertySet, (void **)&set)))
		return FALSE;
	if (SUCCEEDED(IKsPropertySet_Get(set, &AMPROPSETID_Pin, AMPROPERTY_PIN_CATEGORY, NULL, 0, &found, sizeof found, &size)) && size == sizeof found)
		right = same(&found, wanted);
	IKsPropertySet_Release(set);
	return right;
}

/* Whether one of the types a pin offers, or the one it is connected with, has this major type. */
static BOOL has_type(IPin *pin, const GUID *wanted)
{
	AM_MEDIA_TYPE now, *type;
	IEnumMediaTypes *types = NULL;
	BOOL right = FALSE;
	if (SUCCEEDED(IPin_ConnectionMediaType(pin, &now))) {
		right = same(&now.majortype, wanted);
		clear_type(&now);
		return right;
	}
	if (FAILED(IPin_EnumMediaTypes(pin, &types)))
		return FALSE;
	while (!right && IEnumMediaTypes_Next(types, 1, &type, NULL) == S_OK) {
		right = same(&type->majortype, wanted);
		delete_type(type);
	}
	IEnumMediaTypes_Release(types);
	return right;
}

static BOOL fits(IPin *pin, PIN_DIRECTION direction, const GUID *category, const GUID *type, BOOL unconnected)
{
	PIN_DIRECTION its;
	IPin *other = NULL;
	if (FAILED(IPin_QueryDirection(pin, &its)) || its != direction)
		return FALSE;
	if (unconnected && SUCCEEDED(IPin_ConnectedTo(pin, &other)) && other) {
		IPin_Release(other);
		return FALSE;
	}
	return (!category || has_category(pin, category)) && (!type || has_type(pin, type));
}

/* The pin of that number among those of a filter that fit. */
static HRESULT pin_of(IBaseFilter *filter, PIN_DIRECTION direction, const GUID *category, const GUID *type, BOOL unconnected, int number, IPin **out)
{
	IEnumPins *pins = NULL;
	IPin *pin;
	HRESULT status = IBaseFilter_EnumPins(filter, &pins);
	*out = NULL;
	if (FAILED(status))
		return status;
	while (!*out && IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		if (fits(pin, direction, category, type, unconnected) && !number--)
			*out = pin;
		else
			IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return *out ? S_OK : E_FAIL;
}

/* A source is a filter or one of its pins. */
static HRESULT find_pin(IUnknown *source, PIN_DIRECTION direction, const GUID *category, const GUID *type, BOOL unconnected, int number, IPin **out)
{
	IBaseFilter *filter = NULL;
	IPin *pin = NULL;
	*out = NULL;
	if (SUCCEEDED(IUnknown_QueryInterface(source, &IID_IPin, (void **)&pin))) {
		if (!number && fits(pin, direction, category, type, unconnected)) {
			*out = pin;
			return S_OK;
		}
		IPin_Release(pin);
		return E_FAIL;
	}
	HRESULT status = IUnknown_QueryInterface(source, &IID_IBaseFilter, (void **)&filter);
	if (FAILED(status))
		return status;
	status = pin_of(filter, direction, category, type, unconnected, number, out);
	IBaseFilter_Release(filter);
	return status;
}

/* ---- interfaces around a filter ---- */

static HRESULT look(IBaseFilter *filter, const GUID *category, const GUID *type, REFIID iid, void **out, int direction);

/* What lies behind the pins of one side: a pin itself, the pin it is connected with, that one's filter, and so on. */
static HRESULT look_through(IBaseFilter *filter, PIN_DIRECTION direction, const GUID *category, const GUID *type, REFIID iid, void **out)
{
	IPin *pin = NULL;
	for (int number = 0; SUCCEEDED(pin_of(filter, direction, category, type, FALSE, number, &pin)); ++number) {
		IPin *other = NULL;
		PIN_INFO about = {0};
		HRESULT status = IPin_QueryInterface(pin, iid, out);
		if (FAILED(status) && SUCCEEDED(IPin_ConnectedTo(pin, &other)) && other) {
			status = IPin_QueryInterface(other, iid, out);
			if (FAILED(status) && SUCCEEDED(IPin_QueryPinInfo(other, &about)) && about.pFilter) {
				status = look(about.pFilter, NULL, NULL, iid, out, direction);
				IBaseFilter_Release(about.pFilter);
			}
			IPin_Release(other);
		}
		IPin_Release(pin);
		if (SUCCEEDED(status))
			return status;
	}
	return E_FAIL;
}

static HRESULT look(IBaseFilter *filter, const GUID *category, const GUID *type, REFIID iid, void **out, int direction)
{
	if (SUCCEEDED(IBaseFilter_QueryInterface(filter, iid, out)))
		return S_OK;
	return look_through(filter, direction, category, type, iid, out);
}

static HRESULT find_interface(const GUID *category, const GUID *type, IBaseFilter *filter, REFIID iid, void **out)
{
	*out = NULL;
	if (category && same(category, &LOOK_UPSTREAM_ONLY))
		return look(filter, NULL, NULL, iid, out, PINDIR_INPUT);
	if (category && same(category, &LOOK_DOWNSTREAM_ONLY))
		return look(filter, NULL, NULL, iid, out, PINDIR_OUTPUT);
	/* Behind the pins that were asked for first; what lies before the filter has no category. */
	if (SUCCEEDED(look(filter, category, category ? type : NULL, iid, out, PINDIR_OUTPUT)))
		return S_OK;
	return look_through(filter, PINDIR_INPUT, NULL, NULL, iid, out);
}

/* ---- the builder ---- */

static HRESULT WINAPI builder_query(ICaptureGraphBuilder2 *self, REFIID iid, void **out) { return query_joint(&builder_of(self)->joint, iid, out); }
static ULONG WINAPI builder_reference(ICaptureGraphBuilder2 *self) { return reference_joint(&builder_of(self)->joint); }
static ULONG WINAPI builder_release(ICaptureGraphBuilder2 *self) { return release_joint(&builder_of(self)->joint); }

static HRESULT find_in_builder(void *owner, REFIID iid, void **out)
{
	builder *const from = owner;
	if (!same(iid, from->first ? &IID_ICaptureGraphBuilder : &IID_ICaptureGraphBuilder2))
		return E_NOINTERFACE;
	*out = from->first ? (void *)&from->older : (void *)&from->face;
	return reference_joint(&from->joint), S_OK;
}

static void destroy_builder(void *owner)
{
	builder *const gone = owner;
	if (gone->graph)
		IGraphBuilder_Release(gone->graph);
	CoTaskMemFree(gone);
}

/* The graph is given once. */
static HRESULT WINAPI builder_set_graph(ICaptureGraphBuilder2 *self, IGraphBuilder *graph)
{
	builder *const to = builder_of(self);
	if (!graph)
		return E_POINTER;
	if (to->graph)
		return E_UNEXPECTED;
	IGraphBuilder_AddRef(graph);
	to->graph = graph;
	return S_OK;
}
static HRESULT WINAPI builder_graph(ICaptureGraphBuilder2 *self, IGraphBuilder **out)
{
	const builder *const from = builder_of(self);
	if (!out)
		return E_POINTER;
	*out = from->graph;
	if (!from->graph)
		return E_UNEXPECTED;
	IGraphBuilder_AddRef(from->graph);
	return S_OK;
}

/* A program may leave the graph to the builder. */
static HRESULT own_graph(builder *self)
{
	return self->graph ? S_OK : CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IGraphBuilder, (void **)&self->graph);
}

/* The filters that write a file: a multiplexer that makes AVI, or the one of a class the program names, and a writer behind it. */
static HRESULT WINAPI builder_output_file(ICaptureGraphBuilder2 *self, const GUID *type, LPCOLESTR file, IBaseFilter **mixer, IFileSinkFilter **sink)
{
	builder *const with = builder_of(self);
	IBaseFilter *mixing = NULL, *writing = NULL;
	IFileSinkFilter *to = NULL;
	IPin *out = NULL, *in = NULL;
	if (!type || !file || !mixer)
		return E_POINTER;
	*mixer = NULL;
	if (sink)
		*sink = NULL;
	HRESULT status = own_graph(with);
	if (SUCCEEDED(status))
		status = CoCreateInstance(same(type, &MEDIASUBTYPE_Avi) ? &CLSID_AviDest : type, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&mixing);
	/* A writer for a format of its own, like that of Windows Media, takes the name itself. */
	if (SUCCEEDED(status) && FAILED(IBaseFilter_QueryInterface(mixing, &IID_IFileSinkFilter, (void **)&to))) {
		status = CoCreateInstance(&CLSID_FileWriter, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&writing);
		if (SUCCEEDED(status))
			status = IBaseFilter_QueryInterface(writing, &IID_IFileSinkFilter, (void **)&to);
	}
	if (SUCCEEDED(status))
		status = IFileSinkFilter_SetFileName(to, file, NULL);
	if (SUCCEEDED(status))
		status = IGraphBuilder_AddFilter(with->graph, mixing, L"Mux");
	if (SUCCEEDED(status) && writing) {
		status = IGraphBuilder_AddFilter(with->graph, writing, file);
		if (SUCCEEDED(status) && SUCCEEDED(status = pin_of(mixing, PINDIR_OUTPUT, NULL, NULL, TRUE, 0, &out)) && SUCCEEDED(status = pin_of(writing, PINDIR_INPUT, NULL, NULL, TRUE, 0, &in)))
			status = IGraphBuilder_ConnectDirect(with->graph, out, in, NULL);
	}
	if (out)
		IPin_Release(out);
	if (in)
		IPin_Release(in);
	if (SUCCEEDED(status)) {
		*mixer = mixing;
		mixing = NULL;
		if (sink) {
			*sink = to;
			to = NULL;
		}
	} else if (with->graph && mixing) {
		IGraphBuilder_RemoveFilter(with->graph, mixing);
		if (writing)
			IGraphBuilder_RemoveFilter(with->graph, writing);
	}
	if (to)
		IFileSinkFilter_Release(to);
	if (writing)
		IBaseFilter_Release(writing);
	if (mixing)
		IBaseFilter_Release(mixing);
	return status;
}

static HRESULT WINAPI builder_find_interface(ICaptureGraphBuilder2 *self, const GUID *category, const GUID *type, IBaseFilter *filter, REFIID iid, void **out)
{
	return filter && out ? find_interface(category, type, filter, iid, out) : E_POINTER;
}

/* The pins of a camera are named by what they are for: a program that asks for a preview gets the pin for captures when there is no other. */
static HRESULT source_pin(IUnknown *source, const GUID *category, const GUID *type, IPin **out, BOOL *split)
{
	HRESULT status = find_pin(source, PINDIR_OUTPUT, category, type, TRUE, 0, out);
	*split = FALSE;
	if (FAILED(status) && category && (same(category, &PIN_CATEGORY_PREVIEW) || same(category, &PIN_CATEGORY_CAPTURE))) {
		IPin *other = NULL;
		/* A source that has no pin with a category is a film, whose pins do for either. */
		for (int number = 0; SUCCEEDED(find_pin(source, PINDIR_OUTPUT, NULL, type, FALSE, number, &other)); ++number) {
			const BOOL named = has_category(other, &PIN_CATEGORY_CAPTURE) || has_category(other, &PIN_CATEGORY_PREVIEW);
			IPin_Release(other);
			if (named) {
				*split = same(category, &PIN_CATEGORY_PREVIEW);
				return *split ? find_pin(source, PINDIR_OUTPUT, &PIN_CATEGORY_CAPTURE, type, TRUE, 0, out) : status;
			}
		}
		status = find_pin(source, PINDIR_OUTPUT, NULL, type, TRUE, 0, out);
	}
	return status;
}

/* From one pin to the first free one of a filter. */
static HRESULT join(builder *self, IPin *from, IBaseFilter *to)
{
	IPin *in = NULL;
	HRESULT status = pin_of(to, PINDIR_INPUT, NULL, NULL, TRUE, 0, &in);
	if (FAILED(status))
		return VFW_E_NOT_FOUND;
	status = IGraphBuilder_Connect(self->graph, from, in);
	IPin_Release(in);
	return status;
}

static HRESULT WINAPI builder_render(ICaptureGraphBuilder2 *self, const GUID *category, const GUID *type, IUnknown *source, IBaseFilter *between, IBaseFilter *renderer)
{
	builder *const with = builder_of(self);
	IPin *from = NULL;
	BOOL split;
	if (!source)
		return E_POINTER;
	if (!with->graph)
		return E_UNEXPECTED;
	HRESULT status = source_pin(source, category, type, &from, &split);
	if (FAILED(status))
		return status;
	if (between) {
		status = join(with, from, between);
		IPin_Release(from);
		if (FAILED(status) || FAILED(status = pin_of(between, PINDIR_OUTPUT, NULL, NULL, TRUE, 0, &from)))
			return FAILED(status) ? status : E_FAIL;
	}
	const HRESULT made = renderer ? join(with, from, renderer) : IGraphBuilder_Render(with->graph, from);
	IPin_Release(from);
	return made == S_OK && split ? VFW_S_NOPREVIEWPIN : made;
}

/* The times a stream begins and ends at, where its pin can wait for them. */
static HRESULT WINAPI builder_control(ICaptureGraphBuilder2 *self, const GUID *category, const GUID *type, IBaseFilter *filter, REFERENCE_TIME *start, REFERENCE_TIME *stop, WORD start_cookie, WORD stop_cookie)
{
	builder *const with = builder_of(self);
	IAMStreamControl *control = NULL;
	if (!filter)
		return with->graph ? E_NOTIMPL : E_UNEXPECTED;
	HRESULT status = find_interface(category, type, filter, &IID_IAMStreamControl, (void **)&control);
	if (FAILED(status))
		return status;
	if (start)
		status = IAMStreamControl_StartAt(control, start, start_cookie);
	if (SUCCEEDED(status) && stop)
		status = IAMStreamControl_StopAt(control, stop, FALSE, stop_cookie);
	IAMStreamControl_Release(control);
	return status;
}

/* Room is made by writing a mark after the bytes asked for. */
static HRESULT WINAPI builder_room(ICaptureGraphBuilder2 *self, LPCOLESTR file, DWORDLONG size)
{
	static const char mark[] = "Hello World";
	LARGE_INTEGER end = {.QuadPart = (LONGLONG)size};
	DWORD written;
	if (!file)
		return E_POINTER;
	const HANDLE to = CreateFileW(file, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (to == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	const HRESULT status = SetFilePointerEx(to, end, NULL, FILE_BEGIN) && WriteFile(to, mark, sizeof mark - 1, &written, NULL) && SetEndOfFile(to) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
	CloseHandle(to);
	return status;
}

typedef struct {
	IAMCopyCaptureFileProgress *tell;
	int last;
	BOOL may_leave;
} copy_state;

static DWORD CALLBACK copied(LARGE_INTEGER all, LARGE_INTEGER done, LARGE_INTEGER part, LARGE_INTEGER part_done, DWORD stream, DWORD why, HANDLE from, HANDLE to, void *context)
{
	copy_state *const state = context;
	const int percent = all.QuadPart ? (int)(done.QuadPart * 100 / all.QuadPart) : 100;
	if (state->tell && percent != state->last) {
		state->last = percent;
		if (IAMCopyCaptureFileProgress_Progress(state->tell, percent) == S_FALSE)
			return PROGRESS_CANCEL;
	}
	return state->may_leave && GetAsyncKeyState(VK_ESCAPE) & 0x8000 ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}
static HRESULT WINAPI builder_copy(ICaptureGraphBuilder2 *self, LPOLESTR from, LPOLESTR to, int may_leave, IAMCopyCaptureFileProgress *tell)
{
	copy_state state = {tell, -1, may_leave != 0};
	if (!from || !to)
		return E_POINTER;
	if (CopyFileExW(from, to, copied, &state, NULL, 0))
		return S_OK;
	const DWORD error = GetLastError();
	return error == ERROR_REQUEST_ABORTED ? S_FALSE : error == ERROR_FILE_NOT_FOUND ? VFW_E_NOT_FOUND : HRESULT_FROM_WIN32(error);
}

static HRESULT WINAPI builder_find_pin(ICaptureGraphBuilder2 *self, IUnknown *source, PIN_DIRECTION direction, const GUID *category, const GUID *type, WINBOOL unconnected, int number, IPin **out)
{
	return source && out ? find_pin(source, direction, category, type, unconnected, number, out) : E_POINTER;
}

static const ICaptureGraphBuilder2Vtbl builder_table = {builder_query, builder_reference, builder_release, builder_set_graph, builder_graph, builder_output_file, builder_find_interface, builder_render, builder_control,
	builder_room, builder_copy, builder_find_pin};

/* ---- the first version ---- */

#define NEW(self) (&of_older(self)->face)
static HRESULT WINAPI older_query(ICaptureGraphBuilder *self, REFIID iid, void **out) { return builder_query(NEW(self), iid, out); }
static ULONG WINAPI older_reference(ICaptureGraphBuilder *self) { return builder_reference(NEW(self)); }
static ULONG WINAPI older_release(ICaptureGraphBuilder *self) { return builder_release(NEW(self)); }
static HRESULT WINAPI older_set_graph(ICaptureGraphBuilder *self, IGraphBuilder *graph) { return builder_set_graph(NEW(self), graph); }
static HRESULT WINAPI older_graph(ICaptureGraphBuilder *self, IGraphBuilder **out) { return builder_graph(NEW(self), out); }
static HRESULT WINAPI older_output_file(ICaptureGraphBuilder *self, const GUID *type, LPCOLESTR file, IBaseFilter **mixer, IFileSinkFilter **sink) { return builder_output_file(NEW(self), type, file, mixer, sink); }
static HRESULT WINAPI older_find_interface(ICaptureGraphBuilder *self, const GUID *category, IBaseFilter *filter, REFIID iid, void **out) { return builder_find_interface(NEW(self), category, NULL, filter, iid, out); }
static HRESULT WINAPI older_render(ICaptureGraphBuilder *self, const GUID *category, IUnknown *source, IBaseFilter *between, IBaseFilter *renderer) { return builder_render(NEW(self), category, NULL, source, between, renderer); }
static HRESULT WINAPI older_control(ICaptureGraphBuilder *self, const GUID *category, IBaseFilter *filter, REFERENCE_TIME *start, REFERENCE_TIME *stop, WORD start_cookie, WORD stop_cookie)
{
	return builder_control(NEW(self), category, NULL, filter, start, stop, start_cookie, stop_cookie);
}
static HRESULT WINAPI older_room(ICaptureGraphBuilder *self, LPCOLESTR file, DWORDLONG size) { return builder_room(NEW(self), file, size); }
static HRESULT WINAPI older_copy(ICaptureGraphBuilder *self, LPOLESTR from, LPOLESTR to, int may_leave, IAMCopyCaptureFileProgress *tell) { return builder_copy(NEW(self), from, to, may_leave, tell); }
static const ICaptureGraphBuilderVtbl older_table = {older_query, older_reference, older_release, older_set_graph, older_graph, older_output_file, older_find_interface, older_render, older_control, older_room, older_copy};

HRESULT new_builder(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	builder *const made = CoTaskMemAlloc(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	*made = (builder){.face = {(void *)&builder_table}, .older = {(void *)&older_table}, .first = same(identity, &CLSID_CaptureGraphBuilder)};
	open_joint(&made->joint, made, outer, find_in_builder, destroy_builder);
	return hand_out(&made->joint, iid, out);
}
