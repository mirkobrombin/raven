/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the formats of the host's media calls as media types. */
#include "mfformats.h"

#define CODE(a, b, c, d) ((DWORD)(a) | (DWORD)(b) << 8 | (DWORD)(c) << 16 | (DWORD)(d) << 24)

/* Nearly every subtype is a four-character code or a wave format tag in the same identifier. */
static const struct {
	uint32_t format;
	DWORD code;
} codes[] = {
	{RAVEN_MEDIA_BGRX, 22}, {RAVEN_MEDIA_BGRA, 21}, {RAVEN_MEDIA_BGR, 20}, {RAVEN_MEDIA_BGR16, 23},
	{RAVEN_MEDIA_NV12, CODE('N', 'V', '1', '2')}, {RAVEN_MEDIA_I420, CODE('I', '4', '2', '0')}, {RAVEN_MEDIA_I420, CODE('I', 'Y', 'U', 'V')},
	{RAVEN_MEDIA_YV12, CODE('Y', 'V', '1', '2')}, {RAVEN_MEDIA_YUY2, CODE('Y', 'U', 'Y', '2')}, {RAVEN_MEDIA_UYVY, CODE('U', 'Y', 'V', 'Y')},
	{RAVEN_MEDIA_P010, CODE('P', '0', '1', '0')},
	{RAVEN_MEDIA_PCM, 1}, {RAVEN_MEDIA_FLOAT, 3},
	{RAVEN_MEDIA_H264, CODE('H', '2', '6', '4')}, {RAVEN_MEDIA_H265, CODE('H', 'E', 'V', 'C')}, {RAVEN_MEDIA_MPEG4, CODE('M', 'P', '4', 'V')},
	{RAVEN_MEDIA_MPEG1, CODE('M', 'P', 'G', '1')}, {RAVEN_MEDIA_WMV1, CODE('W', 'M', 'V', '1')}, {RAVEN_MEDIA_WMV2, CODE('W', 'M', 'V', '2')},
	{RAVEN_MEDIA_WMV3, CODE('W', 'M', 'V', '3')}, {RAVEN_MEDIA_VC1, CODE('W', 'V', 'C', '1')}, {RAVEN_MEDIA_MJPEG, CODE('M', 'J', 'P', 'G')},
	{RAVEN_MEDIA_VP8, CODE('V', 'P', '8', '0')}, {RAVEN_MEDIA_VP9, CODE('V', 'P', '9', '0')}, {RAVEN_MEDIA_AV1, CODE('A', 'V', '0', '1')},
	{RAVEN_MEDIA_THEORA, CODE('t', 'h', 'e', 'o')}, {RAVEN_MEDIA_H263, CODE('H', '2', '6', '3')},
	{RAVEN_MEDIA_AAC, 0x1610}, {RAVEN_MEDIA_MP3, 0x55}, {RAVEN_MEDIA_MP2, 0x50}, {RAVEN_MEDIA_WMA2, 0x161}, {RAVEN_MEDIA_WMA3, 0x162},
	{RAVEN_MEDIA_WMA_LOSSLESS, 0x163}, {RAVEN_MEDIA_DTS, 8}, {RAVEN_MEDIA_FLAC, 0xf1ac}, {RAVEN_MEDIA_ALAC, 0x6c61}, {RAVEN_MEDIA_OPUS, 0x704f},
	{RAVEN_MEDIA_AMR, 0x7361},
};

/* The ones with identifiers of their own. */
static const struct {
	uint32_t format;
	GUID subtype;
} others[] = {
	{RAVEN_MEDIA_MPEG2, {0xe06d8026, 0xdb46, 0x11cf, {0xb4, 0xd1, 0x00, 0x80, 0x5f, 0x6c, 0xbb, 0xea}}},
	{RAVEN_MEDIA_AC3, {0xe06d802c, 0xdb46, 0x11cf, {0xb4, 0xd1, 0x00, 0x80, 0x5f, 0x6c, 0xbb, 0xea}}},
	{RAVEN_MEDIA_EAC3, {0xa7fb87af, 0x2d02, 0x42fb, {0xa4, 0xd4, 0x05, 0xcd, 0x93, 0x84, 0x3b, 0xdd}}},
	{RAVEN_MEDIA_VORBIS, {0x8d2fd10b, 0x5841, 0x4a6b, {0x89, 0x05, 0x58, 0x8f, 0xec, 0x1a, 0xde, 0xd9}}},
};

static const GUID coded_subtype = {0, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

static BOOL subtype_of(uint32_t format, GUID *out)
{
	DWORD index;
	for (index = 0; index < ARRAYSIZE(codes); ++index)
		if (codes[index].format == format) {
			*out = coded_subtype;
			out->Data1 = codes[index].code;
			return TRUE;
		}
	for (index = 0; index < ARRAYSIZE(others); ++index)
		if (others[index].format == format) {
			*out = others[index].subtype;
			return TRUE;
		}
	return FALSE;
}

static uint32_t format_of(const GUID *subtype)
{
	GUID plain = *subtype;
	DWORD index;
	plain.Data1 = 0;
	if (guid_equal(&plain, &coded_subtype))
		for (index = 0; index < ARRAYSIZE(codes); ++index)
			if (codes[index].code == subtype->Data1)
				return codes[index].format;
	for (index = 0; index < ARRAYSIZE(others); ++index)
		if (guid_equal(subtype, &others[index].subtype))
			return others[index].format;
	return RAVEN_MEDIA_UNKNOWN;
}

static UINT64 pair(UINT32 high, UINT32 low) { return (UINT64)high << 32 | low; }

/* What decoded and stored video have in common. */
static void describe_video(IMFMediaType *type, const RavenMediaStreamAbout *about, UINT32 width, UINT32 height)
{
	IMFMediaType_SetUINT64(type, &MF_MT_FRAME_SIZE, pair(width, height));
	if (about->rate_numerator && about->rate_denominator)
		IMFMediaType_SetUINT64(type, &MF_MT_FRAME_RATE, pair(about->rate_numerator, about->rate_denominator));
	IMFMediaType_SetUINT64(type, &MF_MT_PIXEL_ASPECT_RATIO, pair(about->aspect_x ? about->aspect_x : 1, about->aspect_y ? about->aspect_y : 1));
	IMFMediaType_SetUINT32(type, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
}

/* ---- the decoder's own data ---- */
