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

/* The parameter sets of an MP4 file, each with its length before it, as a stream has them, each after a start code. */
static void set_h264_header(IMFMediaType *type, const BYTE *extra, UINT32 size)
{
	static const BYTE start[] = {0, 0, 0, 1};
	BYTE *header;
	UINT32 at = 5, written = 0, round;
	if (size < 7 || extra[0] != 1 || !(header = LocalAlloc(LPTR, 2 * (SIZE_T)size)))
		return;
	for (round = 0; round < 2 && at < size; ++round) {
		UINT32 count = round ? extra[at] : extra[at] & 31;
		for (++at; count && at + 2 <= size; --count) {
			const UINT32 length = extra[at] << 8 | extra[at + 1];
			at += 2;
			if (length > size - at)
				break;
			memcpy(header + written, start, sizeof start);
			memcpy(header + written + sizeof start, extra + at, length);
			written += sizeof start + length;
			at += length;
		}
	}
	if (written)
		IMFMediaType_SetBlob(type, &MF_MT_MPEG_SEQUENCE_HEADER, header, written);
	LocalFree(header);
}

/* What HEAACWAVEINFO has after its wave format, then the configuration of the decoder. */
static void set_aac_data(IMFMediaType *type, const BYTE *extra, UINT32 size)
{
	BYTE data[12 + 64] = {0};
	if (size > 64)
		return;
	data[2] = 0xfe;
	memcpy(data + 12, extra, size);
	IMFMediaType_SetUINT32(type, &MF_MT_AAC_PAYLOAD_TYPE, 0);
	IMFMediaType_SetUINT32(type, &MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0xfe);
	IMFMediaType_SetBlob(type, &MF_MT_USER_DATA, data, 12 + size);
}

HRESULT stored_type(const RavenMediaStreamAbout *about, const BYTE *extra, IMFMediaType **out)
{
	GUID subtype;
	IMFMediaType *type;
	HRESULT status;
	if (!subtype_of(about->format, &subtype))
		return MF_E_UNSUPPORTED_FORMAT;
	/* Raw streams are the same decoded. */
	if (about->format < RAVEN_MEDIA_H264) {
		RavenMediaChoice choice;
		if (FAILED(status = MFCreateMediaType(&type)))
			return status;
		IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, about->video ? &MFMediaType_Video : &MFMediaType_Audio);
		IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &subtype);
		status = decoded_type(about, type, &choice, out);
		IMFMediaType_Release(type);
		return status;
	}
	if (FAILED(status = MFCreateMediaType(&type)))
		return status;
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, about->video ? &MFMediaType_Video : &MFMediaType_Audio);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &subtype);
	if (about->video) {
		describe_video(type, about, about->width, about->height);
		if (about->bits_per_second)
			IMFMediaType_SetUINT32(type, &MF_MT_AVG_BITRATE, about->bits_per_second);
	} else {
		IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, about->rate);
		IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_NUM_CHANNELS, about->channels);
		IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BITS_PER_SAMPLE, about->bits ? about->bits : 16);
		IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BLOCK_ALIGNMENT, about->block ? about->block : 1);
		if (about->bits_per_second)
			IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, about->bits_per_second / 8);
	}
	if (extra && about->extra) {
		if (about->format == RAVEN_MEDIA_H264)
			set_h264_header(type, extra, about->extra);
		else if (about->format == RAVEN_MEDIA_AAC)
			set_aac_data(type, extra, about->extra);
		else
			IMFMediaType_SetBlob(type, about->video ? &MF_MT_MPEG_SEQUENCE_HEADER : &MF_MT_USER_DATA, extra, about->extra);
	}
	*out = type;
	return S_OK;
}

/* ---- decoded ---- */

static UINT32 number(IMFMediaType *type, REFGUID key, UINT32 otherwise)
{
	UINT32 value;
	return SUCCEEDED(IMFMediaType_GetUINT32(type, key, &value)) && value ? value : otherwise;
}

static HRESULT decoded_video(const RavenMediaStreamAbout *about, RavenMediaChoice *choice, IMFMediaType *wanted, IMFMediaType *type, const GUID *subtype)
{
	UINT64 size;
	UINT32 bytes;
	LONG stride;
	if (choice->format < RAVEN_MEDIA_BGRX || choice->format > RAVEN_MEDIA_P010)
		return MF_E_INVALIDMEDIATYPE;
	choice->width = about->width;
	choice->height = about->height;
	if (SUCCEEDED(IMFMediaType_GetUINT64(wanted, &MF_MT_FRAME_SIZE, &size)) && size >> 32 && (UINT32)size) {
		choice->width = (UINT32)(size >> 32);
		choice->height = (UINT32)size;
	}
	describe_video(type, about, choice->width, choice->height);
	IMFMediaType_SetUINT32(type, &MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
	/* The first line of a picture is always the first in memory here, also for the formats whose pictures usually start with the last. */
	if (SUCCEEDED(MFGetStrideForBitmapInfoHeader(subtype->Data1, choice->width, &stride)))
		IMFMediaType_SetUINT32(type, &MF_MT_DEFAULT_STRIDE, (UINT32)((stride < 0 ? -stride : stride) + 3) & ~3u);
	/* Lines are filled up to four bytes, so a narrower picture has a size the calculation does not know. */
	if (choice->width % 8 == 0 && choice->height % 2 == 0 && SUCCEEDED(MFCalculateImageSize(subtype, choice->width, choice->height, &bytes))) {
		IMFMediaType_SetUINT32(type, &MF_MT_SAMPLE_SIZE, bytes);
		IMFMediaType_SetUINT32(type, &MF_MT_FIXED_SIZE_SAMPLES, TRUE);
	}
	return S_OK;
}

static HRESULT decoded_audio(const RavenMediaStreamAbout *about, RavenMediaChoice *choice, IMFMediaType *wanted, IMFMediaType *type)
{
	const BOOL real = choice->format == RAVEN_MEDIA_FLOAT;
	const UINT32 stored = !real && about->format == RAVEN_MEDIA_PCM && about->bits ? about->bits : 16;
	UINT32 block;
	if (choice->format != RAVEN_MEDIA_PCM && !real)
		return MF_E_INVALIDMEDIATYPE;
	choice->rate = number(wanted, &MF_MT_AUDIO_SAMPLES_PER_SECOND, about->rate);
	choice->channels = number(wanted, &MF_MT_AUDIO_NUM_CHANNELS, about->channels);
	choice->bits = number(wanted, &MF_MT_AUDIO_BITS_PER_SAMPLE, real ? 32 : stored);
	if ((real && choice->bits != 32) || choice->bits % 8 || choice->bits < 8 || choice->bits > 32 || choice->channels > 8 || !choice->rate)
		return MF_E_INVALIDMEDIATYPE;
	block = choice->channels * choice->bits / 8;
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, choice->rate);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_NUM_CHANNELS, choice->channels);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BITS_PER_SAMPLE, choice->bits);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BLOCK_ALIGNMENT, block);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, block * choice->rate);
	IMFMediaType_SetUINT32(type, &MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
	return S_OK;
}

HRESULT decoded_type(const RavenMediaStreamAbout *about, IMFMediaType *wanted, RavenMediaChoice *choice, IMFMediaType **whole)
{
	GUID major, subtype;
	IMFMediaType *type;
	HRESULT status;
	memset(choice, 0, sizeof *choice);
	if (FAILED(IMFMediaType_GetMajorType(wanted, &major)) || !guid_equal(&major, about->video ? &MFMediaType_Video : &MFMediaType_Audio) ||
		FAILED(IMFMediaType_GetGUID(wanted, &MF_MT_SUBTYPE, &subtype)))
		return MF_E_INVALIDMEDIATYPE;
	choice->kind = RAVEN_MEDIA_DECODED;
	choice->format = format_of(&subtype);
	if (FAILED(status = MFCreateMediaType(&type)))
		return status;
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &major);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &subtype);
	status = about->video ? decoded_video(about, choice, wanted, type, &subtype) : decoded_audio(about, choice, wanted, type);
	if (FAILED(status)) {
		IMFMediaType_Release(type);
		return status;
	}
	*whole = type;
	return S_OK;
}

/* ---- what a program gives ---- */

static void get_pair(IMFMediaType *type, REFGUID key, uint32_t *high, uint32_t *low)
{
	UINT64 value;
	if (FAILED(IMFMediaType_GetUINT64(type, key, &value)))
		return;
	*high = (UINT32)(value >> 32);
	*low = (UINT32)value;
}

BOOL about_type(IMFMediaType *type, RavenMediaStreamAbout *about)
{
	GUID major, subtype;
	memset(about, 0, sizeof *about);
	if (FAILED(IMFMediaType_GetMajorType(type, &major)) || FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype)))
		return FALSE;
	about->video = guid_equal(&major, &MFMediaType_Video);
	about->format = format_of(&subtype);
	if (!about->format || (!about->video && !guid_equal(&major, &MFMediaType_Audio)))
		return FALSE;
	if (about->video) {
		get_pair(type, &MF_MT_FRAME_SIZE, &about->width, &about->height);
		get_pair(type, &MF_MT_FRAME_RATE, &about->rate_numerator, &about->rate_denominator);
		get_pair(type, &MF_MT_PIXEL_ASPECT_RATIO, &about->aspect_x, &about->aspect_y);
		about->bits_per_second = number(type, &MF_MT_AVG_BITRATE, 0);
		return TRUE;
	}
	about->rate = number(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
	about->channels = number(type, &MF_MT_AUDIO_NUM_CHANNELS, 0);
	about->bits = number(type, &MF_MT_AUDIO_BITS_PER_SAMPLE, about->format == RAVEN_MEDIA_FLOAT ? 32 : 16);
	about->block = number(type, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 0);
	about->bits_per_second = number(type, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 0) * 8;
	if (about->format == RAVEN_MEDIA_AAC) {
		BYTE data[12 + 64];
		UINT32 size = 0;
		about->aac_payload = number(type, &MF_MT_AAC_PAYLOAD_TYPE, 0);
		if (SUCCEEDED(IMFMediaType_GetBlob(type, &MF_MT_USER_DATA, data, sizeof data, &size)) && size > 12)
			memcpy(&about->aac_configuration, data + 12, size < 16 ? size - 12 : 4);
	}
	return TRUE;
}
