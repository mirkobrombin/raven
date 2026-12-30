/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the H.264 and HEVC encoders as transforms, which take pictures one by one and give the encoded
 * samples of a stream with start codes. The host encodes. As on Windows the output type is set first, and the caller brings the memory
 * for what comes out. */
#include <initguid.h>
#include "mfencoder.h"

DEFINE_GUID(CLSID_RavenH264, 0x6ca50344, 0x051a, 0x4ded, 0x97, 0x79, 0xa4, 0x33, 0x05, 0x16, 0x5e, 0x35);
DEFINE_GUID(CLSID_RavenHevc, 0xf2f84074, 0x8bca, 0x40bd, 0x91, 0x59, 0xe8, 0x80, 0xf6, 0x73, 0xdd, 0x3b);

enum { H264_MAIN = 77, HEVC_MAIN = 1, SMALLEST_ROOM = 4096 };

static volatile LONG objects;

static encoder *owner(IMFTransform *face) { return CONTAINING_RECORD(face, encoder, transform); }

/* ---- the types ---- */

/* The pictures that may come in, in the order they are offered. */
static const struct {
	const GUID *subtype;
	UINT32 format;
} pictures[] = {
	{&MFVideoFormat_IYUV, RAVEN_MEDIA_I420}, {&MFVideoFormat_YV12, RAVEN_MEDIA_YV12}, {&MFVideoFormat_NV12, RAVEN_MEDIA_NV12},
	{&MFVideoFormat_YUY2, RAVEN_MEDIA_YUY2}, {&MFVideoFormat_I420, RAVEN_MEDIA_I420},
};
enum { OFFERED = 4, PICTURES = 5 };

static UINT32 number(IMFMediaType *type, REFGUID key)
{
	UINT32 value = 0;
	return FAILED(IMFMediaType_GetUINT32(type, key, &value)) ? 0 : value;
}

static void get_pair(IMFMediaType *type, REFGUID key, UINT32 *first, UINT32 *second)
{
	UINT64 both;
	if (FAILED(IMFMediaType_GetUINT64(type, key, &both)))
		return;
	*first = both >> 32;
	*second = (UINT32)both;
}

static BOOL about_picture(IMFMediaType *type, RavenMediaStreamAbout *about, GUID *subtype)
{
	GUID major;
	ZeroMemory(about, sizeof *about);
	if (FAILED(IMFMediaType_GetGUID(type, &MF_MT_MAJOR_TYPE, &major)) || !IsEqualGUID(&major, &MFMediaType_Video) ||
		FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, subtype)))
		return FALSE;
	about->video = TRUE;
	get_pair(type, &MF_MT_FRAME_SIZE, &about->width, &about->height);
	get_pair(type, &MF_MT_FRAME_RATE, &about->rate_numerator, &about->rate_denominator);
	about->bits_per_second = number(type, &MF_MT_AVG_BITRATE);
	return TRUE;
}

static UINT32 picture_size(const RavenMediaStreamAbout *about)
{
	const UINT32 half_width = (about->width + 1) / 2, half_height = (about->height + 1) / 2;
	return about->format == RAVEN_MEDIA_YUY2 ? half_width * 4 * about->height : about->width * about->height + 2 * half_width * half_height;
}

static HRESULT copy_type(IMFMediaType *type, IMFMediaType **out)
{
	HRESULT status = MFCreateMediaType(out);
	if (SUCCEEDED(status) && FAILED(status = IMFMediaType_CopyAllItems(type, (IMFAttributes *)*out))) {
		IMFMediaType_Release(*out);
		*out = NULL;
	}
	return status;
}

static void drop_type(encoder *self, unsigned side)
{
	if (self->types[side])
		IMFMediaType_Release(self->types[side]);
	self->types[side] = NULL;
}

/* ---- the stream on the host ---- */

static void close_stream(encoder *self)
{
	if (self->media)
		RavenMediaClose(self->media);
	self->media = NULL;
	self->draining = FALSE;
	self->inside = 0;
}
