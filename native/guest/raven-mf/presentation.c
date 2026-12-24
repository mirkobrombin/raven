/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: a topology that plays. A sink's request goes up to the source, and the sample it brings goes down through the
 * transforms and tees. */
#include "presentation.h"

/* ---- samples on their way ---- */

static void fail(presentation *self, HRESULT status)
{
	if (SUCCEEDED(self->failure))
		self->failure = status;
}

static void deliver(presentation *self, element *to, IMFSample *sample);
static void finish(presentation *self, element *to);

static void request(presentation *self, element *stream)
{
	HRESULT status;
	if (stream->ended)
		return;
	if (!stream->live || !stream->stream) {
		++stream->wanted;
		return;
	}
	if (FAILED(status = IMFMediaStream_RequestSample(stream->stream, NULL)) && status != MF_E_END_OF_STREAM && status != MF_E_INVALIDREQUEST)
		fail(self, status);
}

/* A sample of the transform's output, with a buffer of its own unless the transform brings one. */
static HRESULT take_output(element *from, IMFSample **out)
{
	MFT_OUTPUT_STREAM_INFO about = {0};
	MFT_OUTPUT_DATA_BUFFER data = {0};
	IMFMediaBuffer *buffer;
	DWORD flags;
	HRESULT status = IMFTransform_GetOutputStreamInfo(from->transform, 0, &about);
	if (FAILED(status))
		return status;
	if (!(about.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
		if (FAILED(status = MFCreateSample(&data.pSample)))
			return status;
		if (SUCCEEDED(status = MFCreateAlignedMemoryBuffer(about.cbSize, about.cbAlignment ? about.cbAlignment - 1 : 0, &buffer))) {
			IMFSample_AddBuffer(data.pSample, buffer);
			IMFMediaBuffer_Release(buffer);
		}
	}
	if (SUCCEEDED(status))
		status = IMFTransform_ProcessOutput(from->transform, 0, 1, &data, &flags);
	if (data.pEvents)
		IMFCollection_Release(data.pEvents);
	if (SUCCEEDED(status) && data.pSample) {
		*out = data.pSample;
		return S_OK;
	}
	if (data.pSample)
		IMFSample_Release(data.pSample);
	return FAILED(status) ? status : E_UNEXPECTED;
}

/* The transform's format changes: the first of its new types that what is below takes. */
static HRESULT change_type(element *self)
{
	IMFMediaTypeHandler *handler;
	IMFMediaType *type;
	DWORD index;
	element *const next = self->down[0];
	HRESULT status = MF_E_INVALIDMEDIATYPE;
	for (index = 0; FAILED(status) && SUCCEEDED(IMFTransform_GetOutputAvailableType(self->transform, 0, index, &type)); ++index) {
		if (next->kind == MF_TOPOLOGY_TRANSFORM_NODE)
			status = IMFTransform_SetInputType(next->transform, next->input, type, 0);
		else if (next->kind == MF_TOPOLOGY_OUTPUT_NODE && SUCCEEDED(status = IMFStreamSink_GetMediaTypeHandler(next->stream_sink, &handler))) {
			status = IMFMediaTypeHandler_SetCurrentMediaType(handler, type);
			IMFMediaTypeHandler_Release(handler);
		}
		if (SUCCEEDED(status))
			status = IMFTransform_SetOutputType(self->transform, 0, type, 0);
		IMFMediaType_Release(type);
	}
	return status;
}

static void draw(presentation *self, element *from);

/* Gives what is wanted of a transform, or asks for the input that it needs. */
static void pump(presentation *self, element *from)
{
	while (from->wanted && !from->dry) {
		IMFSample *sample;
		HRESULT status = take_output(from, &sample);
		if (status == MF_E_TRANSFORM_STREAM_CHANGE && SUCCEEDED(status = change_type(from)))
			continue;
		if (SUCCEEDED(status)) {
			--from->wanted;
			deliver(self, from->down[0], sample);
			IMFSample_Release(sample);
			continue;
		}
		if (status != MF_E_TRANSFORM_NEED_MORE_INPUT) {
			fail(self, status);
			return;
		}
		if (from->drains) {
			from->dry = TRUE;
			finish(self, from->down[0]);
		} else if (!from->hungry) {
			from->hungry = TRUE;
			draw(self, from);
		}
		return;
	}
}

/* Asks what is above for one more sample. A tee asks only for the first of its outputs that wants the next one. */
static void draw(presentation *self, element *from)
{
	element *const up = from->up;
	++from->drawn;
	if (up->kind == MF_TOPOLOGY_SOURCESTREAM_NODE)
		request(self, up);
	else if (up->kind == MF_TOPOLOGY_TRANSFORM_NODE) {
		++up->wanted;
		pump(self, up);
	} else if (from->drawn > up->drawn)
		draw(self, up);
}

static void give_transform(presentation *self, element *to, IMFSample *sample)
{
	HRESULT status;
	to->hungry = FALSE;
	/* A transform that is full gives something first. */
	while ((status = IMFTransform_ProcessInput(to->transform, to->input, sample, 0)) == MF_E_NOTACCEPTING) {
		IMFSample *made;
		if (FAILED(status = take_output(to, &made)))
			break;
		if (to->wanted)
			--to->wanted;
		deliver(self, to->down[0], made);
		IMFSample_Release(made);
	}
	if (FAILED(status))
		fail(self, status);
	else
		pump(self, to);
}

static void deliver(presentation *self, element *to, IMFSample *sample)
{
	DWORD index;
	HRESULT status;
	switch (to->kind) {
	case MF_TOPOLOGY_OUTPUT_NODE:
		if (FAILED(status = IMFStreamSink_ProcessSample(to->stream_sink, sample)))
			fail(self, status);
		break;
	case MF_TOPOLOGY_TRANSFORM_NODE:
		give_transform(self, to, sample);
		break;
	default:
		for (index = 0; index < to->down_count; ++index)
			deliver(self, to->down[index], sample);
	}
}

/* Nothing more comes from above. */
static void finish(presentation *self, element *to)
{
	DWORD index;
	HRESULT status;
	switch (to->kind) {
	case MF_TOPOLOGY_OUTPUT_NODE:
		if (FAILED(status = IMFStreamSink_PlaceMarker(to->stream_sink, MFSTREAMSINK_MARKER_ENDOFSEGMENT, NULL, NULL)))
			fail(self, status);
		break;
	case MF_TOPOLOGY_TRANSFORM_NODE:
		IMFTransform_ProcessMessage(to->transform, MFT_MESSAGE_NOTIFY_END_OF_STREAM, to->input);
		IMFTransform_ProcessMessage(to->transform, MFT_MESSAGE_COMMAND_DRAIN, 0);
		to->drains = TRUE;
		pump(self, to);
		break;
	default:
		for (index = 0; index < to->down_count; ++index)
			finish(self, to->down[index]);
	}
}

void ask_for_sample(presentation *self, element *output) { draw(self, output); }

void handle_stream(presentation *self, element *stream, MediaEventType type, IMFMediaEvent *event)
{
	PROPVARIANT value;
	IMFSample *sample;
	UINT32 wanted;
	switch (type) {
	case MEStreamStarted:
	case MEStreamSeeked:
		stream->live = TRUE;
		for (wanted = stream->wanted, stream->wanted = 0; wanted; --wanted)
			request(self, stream);
		break;
	case MEMediaSample:
		PropVariantInit(&value);
		if (stream->live && SUCCEEDED(IMFMediaEvent_GetValue(event, &value)) && value.vt == VT_UNKNOWN && value.punkVal &&
			SUCCEEDED(IUnknown_QueryInterface(value.punkVal, &IID_IMFSample, (void **)&sample))) {
			deliver(self, stream->down[0], sample);
			IMFSample_Release(sample);
		}
		PropVariantClear(&value);
		break;
	case MEEndOfStream:
		if (stream->live && !stream->ended) {
			stream->ended = TRUE;
			finish(self, stream->down[0]);
		}
		break;
	default:
		break;
	}
}

BOOL has_ended(const presentation *self)
{
	DWORD index;
	for (index = 0; index < self->count; ++index)
		if (self->elements[index].kind == MF_TOPOLOGY_OUTPUT_NODE && !self->elements[index].done)
			return FALSE;
	return TRUE;
}

void flush_presentation(presentation *self)
{
	DWORD index;
	for (index = 0; index < self->count; ++index) {
		element *const each = &self->elements[index];
		if (each->transform)
			IMFTransform_ProcessMessage(each->transform, MFT_MESSAGE_COMMAND_FLUSH, 0);
		if (each->stream_sink)
			IMFStreamSink_Flush(each->stream_sink);
		each->drawn = each->wanted = 0;
		each->live = each->ended = each->hungry = each->drains = each->dry = each->done = FALSE;
	}
	self->failure = S_OK;
}

void attach_stream(presentation *self, origin *from, IUnknown *announced)
{
	IMFStreamDescriptor *descriptor;
	IMFMediaStream *stream;
	DWORD id = 0, index;
	if (FAILED(IUnknown_QueryInterface(announced, &IID_IMFMediaStream, (void **)&stream)))
		return;
	if (SUCCEEDED(IMFMediaStream_GetStreamDescriptor(stream, &descriptor))) {
		IMFStreamDescriptor_GetStreamIdentifier(descriptor, &id);
		IMFStreamDescriptor_Release(descriptor);
		for (index = 0; index < self->count; ++index) {
			element *const each = &self->elements[index];
			HRESULT status;
			if (each->from != from || each->id != id || each->stream)
				continue;
			each->stream = stream;
			IMFMediaStream_AddRef(stream);
			if (FAILED(status = listen_to(self->box, (IUnknown *)stream, each, &each->ears)))
				fail(self, status);
		}
	}
	IMFMediaStream_Release(stream);
}

/* ---- making one ---- */

/* Has the objects that make sinks make them. The one that made a sink shuts it down in the end. */
static HRESULT bind_output(IMFTopologyNode *node, IMFActivate **out)
{
	IUnknown *object;
	IMFActivate *activate;
	IMFMediaSink *sink;
	IMFStreamSink *stream;
	UINT32 id = 0;
	HRESULT status = IMFTopologyNode_GetObject(node, &object);
	*out = NULL;
	if (FAILED(status))
		return status;
	if (!object)
		return E_UNEXPECTED;
	status = IUnknown_QueryInterface(object, &IID_IMFActivate, (void **)&activate);
	IUnknown_Release(object);
	if (FAILED(status))
		return S_OK;
	if (SUCCEEDED(IMFActivate_ActivateObject(activate, &IID_IMFStreamSink, (void **)&stream)))
		status = S_OK;
	else if (SUCCEEDED(status = IMFActivate_ActivateObject(activate, &IID_IMFMediaSink, (void **)&sink))) {
		IMFTopologyNode_GetUINT32(node, &MF_TOPONODE_STREAMID, &id);
		if (FAILED(status = IMFMediaSink_GetStreamSinkById(sink, id, &stream)))
			status = IMFMediaSink_AddStreamSink(sink, id, NULL, &stream);
		IMFMediaSink_Release(sink);
	}
	if (SUCCEEDED(status)) {
		status = IMFTopologyNode_SetObject(node, (IUnknown *)stream);
		IMFStreamSink_Release(stream);
	}
	if (FAILED(status)) {
		IMFActivate_ShutdownObject(activate);
		IMFActivate_Release(activate);
	} else
		*out = activate;
	return status;
}

static HRESULT resolve(presentation *self)
{
	IMFTopoLoader *loader;
	IMFTopology *full;
	HRESULT status = MFCreateTopoLoader(&loader);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = IMFTopoLoader_Load(loader, self->topology, &full, NULL))) {
		IMFTopology_Release(self->topology);
		self->topology = full;
	}
	IMFTopoLoader_Release(loader);
	return status;
}

static HRESULT find_origin(presentation *self, IMFTopologyNode *node, element *stream)
{
	IMFMediaSource *source;
	IMFStreamDescriptor *descriptor;
	origin *found;
	HRESULT status;
	if (FAILED(IMFTopologyNode_GetUnknown(node, &MF_TOPONODE_SOURCE, &IID_IMFMediaSource, (void **)&source)))
		return MF_E_TOPO_MISSING_SOURCE;
	for (found = self->origins; found < self->origins + self->origin_count && found->source != source; ++found)
		;
	if (found == self->origins + self->origin_count) {
		if (FAILED(IMFTopologyNode_GetUnknown(node, &MF_TOPONODE_PRESENTATION_DESCRIPTOR, &IID_IMFPresentationDescriptor, (void **)&found->descriptor))) {
			IMFMediaSource_Release(source);
			return MF_E_TOPO_MISSING_PRESENTATION_DESCRIPTOR;
		}
		found->source = source;
		++self->origin_count;
		if (FAILED(status = listen_to(self->box, (IUnknown *)source, found, &found->ears)))
			return status;
	} else
		IMFMediaSource_Release(source);
	stream->from = found;
	if (FAILED(IMFTopologyNode_GetUnknown(node, &MF_TOPONODE_STREAM_DESCRIPTOR, &IID_IMFStreamDescriptor, (void **)&descriptor)))
		return MF_E_TOPO_MISSING_STREAM_DESCRIPTOR;
	status = IMFStreamDescriptor_GetStreamIdentifier(descriptor, &stream->id);
	IMFStreamDescriptor_Release(descriptor);
	return status;
}

static HRESULT find_sink(presentation *self, IMFTopologyNode *node, element *output)
{
	const element *each;
	UINT32 stays = FALSE;
	HRESULT status = sink_of_node(node, &output->stream_sink);
	if (FAILED(status) || FAILED(status = IMFStreamSink_GetMediaSink(output->stream_sink, &output->sink)))
		return status;
	IMFTopologyNode_GetUINT32(node, &MF_TOPONODE_NOSHUTDOWN_ON_REMOVE, &stays);
	output->stays = stays != 0;
	output->leads = TRUE;
	for (each = self->elements; each < output; ++each)
		if (each->sink == output->sink)
			output->leads = FALSE;
	if (output->leads && !self->time)
		IMFMediaSink_QueryInterface(output->sink, &IID_IMFPresentationTimeSource, (void **)&self->time);
	return listen_to(self->box, (IUnknown *)output->stream_sink, output, &output->ears);
}

static HRESULT fill_element(presentation *self, IMFTopologyNode *node, element *out)
{
	IUnknown *object;
	HRESULT status = IMFTopologyNode_GetNodeType(node, &out->kind);
	if (FAILED(status))
		return status;
	IMFTopologyNode_GetOutputCount(node, &out->down_count);
	if (out->down_count && !(out->down = LocalAlloc(LPTR, out->down_count * sizeof *out->down)))
		return E_OUTOFMEMORY;
	if (out->kind == MF_TOPOLOGY_OUTPUT_NODE ? out->down_count : !out->down_count)
		return MF_E_TOPO_UNSUPPORTED;
	switch (out->kind) {
	case MF_TOPOLOGY_SOURCESTREAM_NODE:
		return find_origin(self, node, out);
	case MF_TOPOLOGY_OUTPUT_NODE:
		return find_sink(self, node, out);
	case MF_TOPOLOGY_TRANSFORM_NODE:
		if (FAILED(status = IMFTopologyNode_GetObject(node, &object)))
			return status;
		if (!object)
			return E_UNEXPECTED;
		status = IUnknown_QueryInterface(object, &IID_IMFTransform, (void **)&out->transform);
		IUnknown_Release(object);
		if (SUCCEEDED(status)) {
			IMFTransform_ProcessMessage(out->transform, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
			IMFTransform_ProcessMessage(out->transform, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
		}
		return status;
	default:
		return S_OK;
	}
}

static element *element_of(presentation *self, IMFTopologyNode *wanted)
{
	WORD index;
	for (index = 0; index < self->count; ++index) {
		IMFTopologyNode *node;
		if (FAILED(IMFTopology_GetNode(self->topology, index, &node)))
			continue;
		IMFTopologyNode_Release(node);
		if (node == wanted)
			return &self->elements[index];
	}
	return NULL;
}

static HRESULT join(presentation *self, IMFTopologyNode *node, element *from)
{
	DWORD output, input;
	for (output = 0; output < from->down_count; ++output) {
		IMFTopologyNode *next;
		element *to;
		HRESULT status = IMFTopologyNode_GetOutput(node, output, &next, &input);
		if (FAILED(status))
			return MF_E_TOPO_UNSUPPORTED;
		to = element_of(self, next);
		IMFTopologyNode_Release(next);
		if (!to || to->up)
			return MF_E_TOPO_UNSUPPORTED;
		from->down[output] = to;
		to->up = from;
		to->up_output = output;
		to->input = input;
	}
	return S_OK;
}

static HRESULT for_nodes(presentation *self, HRESULT (*action)(presentation *, IMFTopologyNode *, element *))
{
	HRESULT status = S_OK;
	WORD index;
	for (index = 0; SUCCEEDED(status) && index < self->count; ++index) {
		IMFTopologyNode *node;
		if (SUCCEEDED(status = IMFTopology_GetNode(self->topology, index, &node))) {
			status = action(self, node, &self->elements[index]);
			IMFTopologyNode_Release(node);
		}
	}
	return status;
}

/* Everything but a source has something above it. */
static HRESULT check_joined(presentation *self, IMFTopologyNode *node, element *each)
{
	return each->up || each->kind == MF_TOPOLOGY_SOURCESTREAM_NODE ? S_OK : MF_E_TOPO_UNSUPPORTED;
}

static HRESULT bind_node(presentation *self, IMFTopologyNode *node, element *out)
{
	MF_TOPOLOGY_TYPE kind;
	const HRESULT status = IMFTopologyNode_GetNodeType(node, &kind);
	return FAILED(status) || kind != MF_TOPOLOGY_OUTPUT_NODE ? status : bind_output(node, &out->activate);
}

HRESULT make_presentation(IMFTopology *topology, BOOL resolved, mailbox *box, presentation **out)
{
	presentation *const self = LocalAlloc(LPTR, sizeof *self);
	WORD count = 0;
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	self->box = box;
	IMFTopology_GetTopologyID(topology, &self->id);
	if (SUCCEEDED(status = MFCreateTopology(&self->topology)) && SUCCEEDED(status = IMFTopology_CloneFrom(self->topology, topology)))
		status = IMFTopology_GetNodeCount(self->topology, &count);
	if (SUCCEEDED(status) && !count)
		status = MF_E_TOPO_UNSUPPORTED;
	if (SUCCEEDED(status) && (!(self->elements = LocalAlloc(LPTR, count * sizeof *self->elements)) ||
		!(self->origins = LocalAlloc(LPTR, count * sizeof *self->origins))))
		status = E_OUTOFMEMORY;
	if (SUCCEEDED(status)) {
		self->count = count;
		status = for_nodes(self, bind_node);
	}
	/* The loader's copy has the nodes in the same order. */
	if (SUCCEEDED(status) && !resolved)
		status = resolve(self);
	if (SUCCEEDED(status) && SUCCEEDED(status = for_nodes(self, fill_element)))
		status = for_nodes(self, join);
	if (SUCCEEDED(status))
		status = for_nodes(self, check_joined);
	if (FAILED(status)) {
		free_presentation(self);
		return status;
	}
	*out = self;
	return S_OK;
}

static void drop_listener(listener *ears)
{
	if (ears) {
		stop_listening(ears);
		release_listener(ears);
	}
}

void free_presentation(presentation *self)
{
	DWORD index;
	for (index = 0; self->elements && index < self->count; ++index) {
		element *const each = &self->elements[index];
		drop_listener(each->ears);
		if (each->leads) {
			IMFMediaSink_SetPresentationClock(each->sink, NULL);
			if (!each->stays && !each->activate)
				IMFMediaSink_Shutdown(each->sink);
		}
		if (each->activate) {
			if (!each->stays)
				IMFActivate_ShutdownObject(each->activate);
			IMFActivate_Release(each->activate);
		}
		if (each->stream)
			IMFMediaStream_Release(each->stream);
		if (each->transform) {
			IMFTransform_ProcessMessage(each->transform, MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
			IMFTransform_Release(each->transform);
		}
		if (each->stream_sink)
			IMFStreamSink_Release(each->stream_sink);
		if (each->sink)
			IMFMediaSink_Release(each->sink);
		LocalFree(each->down);
	}
	for (index = 0; index < self->origin_count; ++index) {
		drop_listener(self->origins[index].ears);
		IMFPresentationDescriptor_Release(self->origins[index].descriptor);
		IMFMediaSource_Release(self->origins[index].source);
	}
	if (self->time)
		IMFPresentationTimeSource_Release(self->time);
	if (self->topology)
		IMFTopology_Release(self->topology);
	LocalFree(self->elements);
	LocalFree(self->origins);
	LocalFree(self);
}
