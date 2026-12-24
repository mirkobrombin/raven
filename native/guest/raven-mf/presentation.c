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
