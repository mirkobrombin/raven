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
