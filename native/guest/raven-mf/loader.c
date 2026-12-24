/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the topology loader, which finds the type of each connection. Raven's media source decodes its own streams, so a
 * partial topology becomes a full one without a decoder between the source and the sink. */
#include "mf.h"
#include <mftransform.h>
#include "../raven-media/mfsource.h"

/* The types that one end of a connection offers to the other, the best first. */
enum { OFFERED = 64 };
typedef struct {
	IMFMediaType *types[OFFERED];
	UINT32 count;
} offers;

static void add_offer(offers *list, IMFMediaType *type)
{
	if (list->count < OFFERED)
		list->types[list->count++] = type;
	else
		IMFMediaType_Release(type);
}

static void free_offers(offers *list)
{
	while (list->count) {
		--list->count;
		IMFMediaType_Release(list->types[list->count]);
	}
}

HRESULT sink_of_node(IMFTopologyNode *node, IMFStreamSink **out)
{
	IUnknown *object;
	HRESULT status = IMFTopologyNode_GetObject(node, &object);
	*out = NULL;
	if (FAILED(status))
		return status;
	if (!object)
		return E_UNEXPECTED;
	if (FAILED(status = IUnknown_QueryInterface(object, &IID_IMFStreamSink, (void **)out))) {
		IMFActivate *activate;
		if (SUCCEEDED(IUnknown_QueryInterface(object, &IID_IMFActivate, (void **)&activate))) {
			IMFActivate_Release(activate);
			status = MF_E_TOPO_SINK_ACTIVATES_UNSUPPORTED;
		}
	}
	IUnknown_Release(object);
	return status;
}

static HRESULT handler_of_sink(IMFTopologyNode *node, IMFMediaTypeHandler **out)
{
	IMFStreamSink *sink;
	HRESULT status = sink_of_node(node, &sink);
	if (SUCCEEDED(status)) {
		status = IMFStreamSink_GetMediaTypeHandler(sink, out);
		IMFStreamSink_Release(sink);
	}
	return status;
}

static HRESULT transform_of(IMFTopologyNode *node, IMFTransform **out)
{
	IUnknown *object;
	HRESULT status = IMFTopologyNode_GetObject(node, &object);
	if (FAILED(status))
		return status;
	if (!object)
		return E_UNEXPECTED;
	status = IUnknown_QueryInterface(object, &IID_IMFTransform, (void **)out);
	IUnknown_Release(object);
	return status;
}

static MF_TOPOLOGY_TYPE kind_of(IMFTopologyNode *node)
{
	MF_TOPOLOGY_TYPE kind = MF_TOPOLOGY_MAX;
	IMFTopologyNode_GetNodeType(node, &kind);
	return kind;
}

/* ---- what the lower end wants ---- */

static void add_handler_types(IMFMediaTypeHandler *handler, offers *list)
{
	IMFMediaType *type;
	DWORD count = 0, index;
	if (SUCCEEDED(IMFMediaTypeHandler_GetCurrentMediaType(handler, &type)))
		add_offer(list, type);
	IMFMediaTypeHandler_GetMediaTypeCount(handler, &count);
	for (index = 0; index < count && SUCCEEDED(IMFMediaTypeHandler_GetMediaTypeByIndex(handler, index, &type)); ++index)
		add_offer(list, type);
}

static void add_wanted(IMFTopologyNode *node, DWORD input, offers *list)
{
	IMFMediaTypeHandler *handler;
	IMFTransform *transform;
	IMFMediaType *type;
	DWORD index, count = 0, place;
	switch (kind_of(node)) {
	case MF_TOPOLOGY_OUTPUT_NODE:
		if (SUCCEEDED(handler_of_sink(node, &handler))) {
			add_handler_types(handler, list);
			IMFMediaTypeHandler_Release(handler);
		}
		break;
	case MF_TOPOLOGY_TRANSFORM_NODE:
		if (SUCCEEDED(transform_of(node, &transform))) {
			for (index = 0; index < OFFERED && SUCCEEDED(IMFTransform_GetInputAvailableType(transform, input, index, &type)); ++index)
				add_offer(list, type);
			IMFTransform_Release(transform);
		}
		break;
	case MF_TOPOLOGY_TEE_NODE:
		IMFTopologyNode_GetOutputCount(node, &count);
		for (index = 0; index < count; ++index) {
			IMFTopologyNode *next;
			if (SUCCEEDED(IMFTopologyNode_GetOutput(node, index, &next, &place))) {
				add_wanted(next, place, list);
				IMFTopologyNode_Release(next);
			}
		}
		break;
	default:
		break;
	}
}

/* ---- what the upper end offers ---- */

/* The source of a node, and which of its streams the node is. */
static HRESULT source_of(IMFTopologyNode *node, IMFMediaSource **source, IMFStreamDescriptor **stream, DWORD *index)
{
	IMFPresentationDescriptor *presentation;
	DWORD wanted, id;
	HRESULT status;
	if (FAILED(IMFTopologyNode_GetUnknown(node, &MF_TOPONODE_SOURCE, &IID_IMFMediaSource, (void **)source)))
		return MF_E_TOPO_MISSING_SOURCE;
	if (FAILED(IMFTopologyNode_GetUnknown(node, &MF_TOPONODE_PRESENTATION_DESCRIPTOR, &IID_IMFPresentationDescriptor, (void **)&presentation))) {
		IMFMediaSource_Release(*source);
		return MF_E_TOPO_MISSING_PRESENTATION_DESCRIPTOR;
	}
	status = IMFTopologyNode_GetUnknown(node, &MF_TOPONODE_STREAM_DESCRIPTOR, &IID_IMFStreamDescriptor, (void **)stream);
	if (FAILED(status))
		status = MF_E_TOPO_MISSING_STREAM_DESCRIPTOR;
	else {
		IMFStreamDescriptor_GetStreamIdentifier(*stream, &wanted);
		for (*index = 0;; ++*index) {
			IMFStreamDescriptor *each;
			WINBOOL selected;
			if (FAILED(status = IMFPresentationDescriptor_GetStreamDescriptorByIndex(presentation, *index, &selected, &each))) {
				status = MF_E_TOPO_MISSING_STREAM_DESCRIPTOR;
				break;
			}
			IMFStreamDescriptor_GetStreamIdentifier(each, &id);
			IMFStreamDescriptor_Release(each);
			if (id == wanted) {
				status = selected ? S_OK : MF_E_TOPO_STREAM_DESCRIPTOR_NOT_SELECTED;
				break;
			}
		}
		if (FAILED(status))
			IMFStreamDescriptor_Release(*stream);
	}
	IMFPresentationDescriptor_Release(presentation);
	if (FAILED(status))
		IMFMediaSource_Release(*source);
	return status;
}

static void add_decoded(IRavenSource *raven, DWORD stream, IMFMediaType *wanted, offers *list)
{
	IMFMediaType *whole;
	if (SUCCEEDED(raven->lpVtbl->Type(raven, stream, wanted, FALSE, &whole)))
		add_offer(list, whole);
}

/* The usual types, for a sink that does not say what it wants. */
static void add_usual(IRavenSource *raven, DWORD stream, offers *list)
{
	static const GUID *const usual[][2] = {
		{&MFMediaType_Video, &MFVideoFormat_NV12}, {&MFMediaType_Video, &MFVideoFormat_YUY2}, {&MFMediaType_Video, &MFVideoFormat_RGB32},
		{&MFMediaType_Video, &MFVideoFormat_ARGB32}, {&MFMediaType_Video, &MFVideoFormat_I420}, {&MFMediaType_Video, &MFVideoFormat_YV12},
		{&MFMediaType_Audio, &MFAudioFormat_Float}, {&MFMediaType_Audio, &MFAudioFormat_PCM}
	};
	IMFMediaType *type;
	UINT32 index;
	if (FAILED(MFCreateMediaType(&type)))
		return;
	for (index = 0; index < ARRAYSIZE(usual); ++index) {
		IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, usual[index][0]);
		IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, usual[index][1]);
		add_decoded(raven, stream, type, list);
	}
	IMFMediaType_Release(type);
}

static HRESULT add_source_types(IMFTopologyNode *node, IMFTopologyNode *next, DWORD input, offers *list)
{
	IMFMediaTypeHandler *handler;
	IMFMediaSource *source;
	IMFStreamDescriptor *stream;
	IRavenSource *raven = NULL;
	DWORD index, each;
	HRESULT status = source_of(node, &source, &stream, &index);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(IMFMediaSource_QueryInterface(source, &IID_IRavenSource, (void **)&raven))) {
		offers wanted = {.count = 0};
		add_wanted(next, input, &wanted);
		for (each = 0; each < wanted.count; ++each)
			add_decoded(raven, index, wanted.types[each], list);
		free_offers(&wanted);
	}
	if (SUCCEEDED(status = IMFStreamDescriptor_GetMediaTypeHandler(stream, &handler))) {
		add_handler_types(handler, list);
		IMFMediaTypeHandler_Release(handler);
	}
	if (raven) {
		add_usual(raven, index, list);
		raven->lpVtbl->Release(raven);
	}
	IMFStreamDescriptor_Release(stream);
	IMFMediaSource_Release(source);
	return status;
}

static HRESULT add_offers(IMFTopologyNode *node, DWORD output, IMFTopologyNode *next, DWORD input, offers *list)
{
	IMFTransform *transform;
	IMFMediaType *type;
	DWORD index;
	HRESULT status;
	if (kind_of(node) == MF_TOPOLOGY_SOURCESTREAM_NODE)
		return add_source_types(node, next, input, list);
	if (FAILED(status = transform_of(node, &transform)))
		return status;
	if (SUCCEEDED(IMFTransform_GetOutputCurrentType(transform, output, &type)))
		add_offer(list, type);
	for (index = 0; index < OFFERED && SUCCEEDED(IMFTransform_GetOutputAvailableType(transform, output, index, &type)); ++index)
		add_offer(list, type);
	IMFTransform_Release(transform);
	return S_OK;
}

/* Makes the upper end deliver the type. */
static HRESULT choose(IMFTopologyNode *node, DWORD output, IMFMediaType *type)
{
	IMFMediaTypeHandler *handler;
	IMFTransform *transform;
	IMFMediaSource *source;
	IMFStreamDescriptor *stream;
	IRavenSource *raven;
	DWORD index;
	HRESULT status;
	if (kind_of(node) == MF_TOPOLOGY_TRANSFORM_NODE) {
		if (SUCCEEDED(status = transform_of(node, &transform))) {
			status = IMFTransform_SetOutputType(transform, output, type, 0);
			IMFTransform_Release(transform);
		}
		return status;
	}
	if (FAILED(status = source_of(node, &source, &stream, &index)))
		return status;
	if (SUCCEEDED(IMFMediaSource_QueryInterface(source, &IID_IRavenSource, (void **)&raven))) {
		IMFMediaType *whole;
		if (SUCCEEDED(status = raven->lpVtbl->Type(raven, index, type, TRUE, &whole)))
			IMFMediaType_Release(whole);
		raven->lpVtbl->Release(raven);
	} else if (SUCCEEDED(status = IMFStreamDescriptor_GetMediaTypeHandler(stream, &handler))) {
		status = IMFMediaTypeHandler_SetCurrentMediaType(handler, type);
		IMFMediaTypeHandler_Release(handler);
	}
	IMFStreamDescriptor_Release(stream);
	IMFMediaSource_Release(source);
	return status;
}

/* ---- connecting ---- */

static HRESULT settle(IMFTopologyNode *node, DWORD output);

static HRESULT settle_all(IMFTopologyNode *node)
{
	DWORD count = 0, index;
	HRESULT status = IMFTopologyNode_GetOutputCount(node, &count);
	for (index = 0; SUCCEEDED(status) && index < count; ++index)
		status = settle(node, index);
	return status;
}

static HRESULT accept(IMFTopologyNode *node, DWORD input, IMFMediaType *type, BOOL set);

static HRESULT accept_all(IMFTopologyNode *tee, IMFMediaType *type, BOOL set)
{
	DWORD count = 0, index, place;
	HRESULT status = IMFTopologyNode_GetOutputCount(tee, &count);
	for (index = 0; SUCCEEDED(status) && index < count; ++index) {
		IMFTopologyNode *next;
		if (SUCCEEDED(status = IMFTopologyNode_GetOutput(tee, index, &next, &place))) {
			status = accept(next, place, type, set);
			IMFTopologyNode_Release(next);
		}
	}
	return status;
}

/* Whether the lower end takes the type; with `set` it gets it, and all that is below it is connected too. */
static HRESULT accept(IMFTopologyNode *node, DWORD input, IMFMediaType *type, BOOL set)
{
	IMFMediaTypeHandler *handler;
	IMFTransform *transform;
	HRESULT status;
	switch (kind_of(node)) {
	case MF_TOPOLOGY_OUTPUT_NODE:
		if (SUCCEEDED(status = handler_of_sink(node, &handler))) {
			status = set ? IMFMediaTypeHandler_SetCurrentMediaType(handler, type) : IMFMediaTypeHandler_IsMediaTypeSupported(handler, type, NULL);
			IMFMediaTypeHandler_Release(handler);
		}
		return status;
	case MF_TOPOLOGY_TRANSFORM_NODE:
		if (SUCCEEDED(status = transform_of(node, &transform))) {
			status = IMFTransform_SetInputType(transform, input, type, set ? 0 : MFT_SET_TYPE_TEST_ONLY);
			IMFTransform_Release(transform);
		}
		return SUCCEEDED(status) && set ? settle_all(node) : status;
	case MF_TOPOLOGY_TEE_NODE:
		return accept_all(node, type, set);
	default:
		return MF_E_TOPO_CANNOT_CONNECT;
	}
}

/* Finds a type for one connection with which all those below it have one too. */
static HRESULT settle(IMFTopologyNode *node, DWORD output)
{
	offers list = {.count = 0};
	IMFTopologyNode *next;
	DWORD input;
	UINT32 index;
	HRESULT status = IMFTopologyNode_GetOutput(node, output, &next, &input);
	if (FAILED(status))
		return status == MF_E_NOT_FOUND ? MF_E_TOPO_UNSUPPORTED : status;
	if (SUCCEEDED(status = add_offers(node, output, next, input, &list))) {
		status = MF_E_TOPO_CODEC_NOT_FOUND;
		for (index = 0; index < list.count && status == MF_E_TOPO_CODEC_NOT_FOUND; ++index) {
			IMFMediaType *const type = list.types[index];
			const HRESULT taken = accept(next, input, type, FALSE);
			if (taken == MF_E_TOPO_SINK_ACTIVATES_UNSUPPORTED)
				status = taken;
			else if (SUCCEEDED(taken) && SUCCEEDED(choose(node, output, type)) && SUCCEEDED(accept(next, input, type, TRUE))) {
				IMFTopologyNode_SetOutputPrefType(node, output, type);
				status = S_OK;
			}
		}
		free_offers(&list);
	}
	IMFTopologyNode_Release(next);
	return status;
}

static HRESULT load(IMFTopology *topology)
{
	WORD count = 0, index;
	HRESULT status = IMFTopology_GetNodeCount(topology, &count);
	if (SUCCEEDED(status) && !count)
		return MF_E_TOPO_UNSUPPORTED;
	for (index = 0; SUCCEEDED(status) && index < count; ++index) {
		IMFTopologyNode *node;
		if (SUCCEEDED(status = IMFTopology_GetNode(topology, index, &node))) {
			if (kind_of(node) == MF_TOPOLOGY_SOURCESTREAM_NODE)
				status = settle(node, 0);
			IMFTopologyNode_Release(node);
		}
	}
	return status;
}

/* ---- the object ---- */

typedef struct {
	IMFTopoLoader face;
	LONG references;
} loader;

static ULONG reference(loader *self) { return (ULONG)InterlockedIncrement(&self->references); }

static ULONG release(loader *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (!left)
		LocalFree(self);
	return (ULONG)left;
}

static HRESULT query(loader *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFTopoLoader) ? &self->face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference(self);
	return S_OK;
}

FACE_OF(loader, IMFTopoLoader, face, query)

static HRESULT WINAPI face_load(IMFTopoLoader *self, IMFTopology *partial, IMFTopology **out, IMFTopology *current)
{
	HRESULT status;
	if (!partial || !out)
		return E_POINTER;
	if (FAILED(status = MFCreateTopology(out)))
		return status;
	if (SUCCEEDED(status = IMFTopology_CloneFrom(*out, partial)) && SUCCEEDED(status = load(*out)))
		return IMFTopology_SetUINT32(*out, &MF_TOPOLOGY_RESOLUTION_STATUS, MF_TOPOLOGY_RESOLUTION_SUCCEEDED);
	IMFTopology_Release(*out);
	*out = NULL;
	return status;
}

static IMFTopoLoaderVtbl face_table = {face_query, face_reference, face_release, face_load};

EXPORT HRESULT WINAPI MFCreateTopoLoader(IMFTopoLoader **out)
{
	loader *self;
	if (!out)
		return E_POINTER;
	if (!(self = LocalAlloc(LPTR, sizeof *self)))
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &face_table;
	self->references = 1;
	*out = &self->face;
	return S_OK;
}
