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

static HANDLE open_stream(const encoder *self, const RavenMediaTrack *track, UINT32 profile)
{
	RavenMediaTrack wanted = *track;
	RavenMediaEncoding how = {0};
	how.mode = self->settings[RATE_CONTROL] == 3 ? RAVEN_MEDIA_BY_QUALITY : RAVEN_MEDIA_BY_BITRATE;
	how.quality = self->settings[QUALITY];
	how.care = self->settings[CARE];
	how.distance = self->settings[DISTANCE];
	how.between = self->settings[BETWEEN];
	how.at_once = self->settings[AT_ONCE];
	how.profile = profile;
	if (self->settings[MEAN_RATE])
		wanted.kept.bits_per_second = self->settings[MEAN_RATE];
	return RavenMediaEncode(&wanted, &how, self->news);
}

/* Hands over a picture once the host has room for it. */
static HRESULT put_picture(encoder *self, HANDLE media, const RavenMediaSampleAbout *about, const BYTE *bytes)
{
	DWORD state;
	while ((state = RavenMediaPut(media, 0, about, bytes)) == RAVEN_MEDIA_WAITING)
		WaitForSingleObject(self->news, INFINITE);
	return state == RAVEN_MEDIA_READY ? S_OK : E_FAIL;
}

/* The next sample when there is one, or once there is one. Its bytes are only copied into enough room. */
static DWORD next_sample(encoder *self, HANDLE media, BOOL wait, RavenMediaEncodedAbout *about, BYTE *bytes, DWORD room)
{
	DWORD state;
	while ((state = RavenMediaEncoded(media, about, bytes, room)) == RAVEN_MEDIA_WAITING && wait)
		WaitForSingleObject(self->news, INFINITE);
	return state;
}

/* ---- the parameter sets ---- */

void forget_header(encoder *self)
{
	CoTaskMemFree(self->header);
	self->header = NULL;
	self->header_size = 0;
}

/* Where the next start code is, or the end. */
static UINT32 next_start(const BYTE *bytes, UINT32 size, UINT32 at)
{
	while (at + 3 <= size && (bytes[at] || bytes[at + 1] || bytes[at + 2] != 1))
		++at;
	return at + 3 <= size ? at : size;
}

static BOOL parameter_set(const encoder *self, BYTE first)
{
	const UINT32 kind = self->hevc ? first >> 1 & 63 : first & 31;
	return self->hevc ? kind >= 32 && kind <= 34 : kind == 7 || kind == 8;
}

/* Keeps the parameter sets of a sample, each after a start code of four bytes. */
static void read_header(encoder *self, const BYTE *bytes, UINT32 size)
{
	static const BYTE start[4] = {0, 0, 0, 1};
	UINT32 at = next_start(bytes, size, 0), kept = 0;
	/* Each set is at least four bytes with its start code, which grows by one at most. */
	BYTE *const header = CoTaskMemAlloc(size + size / 4 + 4);
	while (header && at + 3 < size) {
		const UINT32 begin = at + 3, next = next_start(bytes, size, begin);
		UINT32 end = next;
		/* Zeros before a start code belong to it. */
		while (next < size && end > begin && !bytes[end - 1])
			--end;
		if (parameter_set(self, bytes[begin])) {
			CopyMemory(header + kept, start, sizeof start);
			CopyMemory(header + kept + sizeof start, bytes + begin, end - begin);
			kept += sizeof start + end - begin;
		}
		at = next;
	}
	if (!kept) {
		CoTaskMemFree(header);
		return;
	}
	forget_header(self);
	self->header = header;
	self->header_size = kept;
}

/* Programs ask for the parameter sets before the first picture. They only depend on the types and the settings, so those of a stream
 * with a single picture are the same. */
static void learn_header(encoder *self)
{
	const UINT32 size = picture_size(&self->track.given);
	const RavenMediaSampleAbout first = {0, -1, size, TRUE, FALSE, 0};
	HANDLE media;
	BYTE *bytes;
	if (self->header || self->media || !self->types[TAKES] || !self->types[MAKES] || !(bytes = CoTaskMemAlloc(max(size, SMALLEST_ROOM))))
		return;
	ZeroMemory(bytes, size);
	if ((media = open_stream(self, &self->track, self->profile))) {
		RavenMediaEncodedAbout about;
		if (SUCCEEDED(put_picture(self, media, &first, bytes)) && RavenMediaEnd(media, 0) &&
			next_sample(self, media, TRUE, &about, bytes, max(size, SMALLEST_ROOM)) == RAVEN_MEDIA_READY && about.size <= max(size, SMALLEST_ROOM))
			read_header(self, bytes, about.size);
		RavenMediaClose(media);
	}
	CoTaskMemFree(bytes);
}

/* ---- IMFTransform ---- */

static HRESULT WINAPI transform_query(IMFTransform *face, REFIID iid, void **out)
{
	encoder *const self = owner(face);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFTransform))
		*out = &self->transform;
	else if (IsEqualGUID(iid, &IID_ICodecAPI))
		*out = &self->codec;
	else
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG WINAPI transform_reference(IMFTransform *face) { return InterlockedIncrement(&owner(face)->references); }

static ULONG WINAPI transform_release(IMFTransform *face)
{
	encoder *const self = owner(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	close_stream(self);
	forget_header(self);
	drop_type(self, TAKES);
	drop_type(self, MAKES);
	if (self->attributes)
		IMFAttributes_Release(self->attributes);
	if (self->news)
		CloseHandle(self->news);
	DeleteCriticalSection(&self->lock);
	CoTaskMemFree(self);
	InterlockedDecrement(&objects);
	return 0;
}

static HRESULT WINAPI transform_limits(IMFTransform *face, DWORD *least_in, DWORD *most_in, DWORD *least_out, DWORD *most_out)
{
	if (!least_in || !most_in || !least_out || !most_out)
		return E_POINTER;
	*least_in = *most_in = *least_out = *most_out = 1;
	return S_OK;
}

static HRESULT WINAPI transform_count(IMFTransform *face, DWORD *inputs, DWORD *outputs)
{
	if (!inputs || !outputs)
		return E_POINTER;
	*inputs = *outputs = 1;
	return S_OK;
}

/* The streams are numbered from zero, which this answer means. */
static HRESULT WINAPI transform_ids(IMFTransform *face, DWORD inputs, DWORD *in, DWORD outputs, DWORD *out) { return E_NOTIMPL; }

static HRESULT WINAPI transform_input_info(IMFTransform *face, DWORD stream, MFT_INPUT_STREAM_INFO *info)
{
	encoder *const self = owner(face);
	if (!info)
		return E_POINTER;
	if (stream)
		return MF_E_INVALIDSTREAMNUMBER;
	ZeroMemory(info, sizeof *info);
	info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
	EnterCriticalSection(&self->lock);
	info->cbSize = self->types[TAKES] ? picture_size(&self->track.given) : 0;
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

/* An encoded sample is never larger than the picture, but for the smallest ones. */
static HRESULT WINAPI transform_output_info(IMFTransform *face, DWORD stream, MFT_OUTPUT_STREAM_INFO *info)
{
	encoder *const self = owner(face);
	if (!info)
		return E_POINTER;
	if (stream)
		return MF_E_INVALIDSTREAMNUMBER;
	ZeroMemory(info, sizeof *info);
	info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
	EnterCriticalSection(&self->lock);
	info->cbSize = self->types[MAKES] ? max(picture_size(&self->track.kept), SMALLEST_ROOM) : 0;
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT WINAPI transform_attributes(IMFTransform *face, IMFAttributes **out)
{
	if (!out)
		return E_POINTER;
	*out = owner(face)->attributes;
	IMFAttributes_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI transform_stream_attributes(IMFTransform *face, DWORD stream, IMFAttributes **out) { return E_NOTIMPL; }
static HRESULT WINAPI transform_delete_input(IMFTransform *face, DWORD stream) { return E_NOTIMPL; }
static HRESULT WINAPI transform_add_inputs(IMFTransform *face, DWORD count, DWORD *ids) { return E_NOTIMPL; }

/* The pictures the output is made from have its size and its rate. */
static HRESULT WINAPI transform_offer_input(IMFTransform *face, DWORD stream, DWORD index, IMFMediaType **out)
{
	encoder *const self = owner(face);
	IMFMediaType *made = NULL;
	HRESULT status;
	UINT64 both;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (stream)
		return MF_E_INVALIDSTREAMNUMBER;
	EnterCriticalSection(&self->lock);
	status = !self->types[MAKES] ? MF_E_TRANSFORM_TYPE_NOT_SET : index >= OFFERED ? MF_E_NO_MORE_TYPES : MFCreateMediaType(&made);
	if (SUCCEEDED(status) && SUCCEEDED(status = IMFMediaType_SetGUID(made, &MF_MT_MAJOR_TYPE, &MFMediaType_Video)) &&
		SUCCEEDED(status = IMFMediaType_SetGUID(made, &MF_MT_SUBTYPE, pictures[index].subtype)) &&
		SUCCEEDED(status = IMFMediaType_SetUINT32(made, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive))) {
		if (SUCCEEDED(IMFMediaType_GetUINT64(self->types[MAKES], &MF_MT_FRAME_SIZE, &both)))
			IMFMediaType_SetUINT64(made, &MF_MT_FRAME_SIZE, both);
		if (SUCCEEDED(IMFMediaType_GetUINT64(self->types[MAKES], &MF_MT_FRAME_RATE, &both)))
			IMFMediaType_SetUINT64(made, &MF_MT_FRAME_RATE, both);
	}
	LeaveCriticalSection(&self->lock);
	if (SUCCEEDED(status))
		*out = made;
	else if (made)
		IMFMediaType_Release(made);
	return status;
}

/* Size, rate and bitrate are the program's to add. */
static HRESULT WINAPI transform_offer_output(IMFTransform *face, DWORD stream, DWORD index, IMFMediaType **out)
{
	encoder *const self = owner(face);
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (stream)
		return MF_E_INVALIDSTREAMNUMBER;
	if (index)
		return MF_E_NO_MORE_TYPES;
	if (FAILED(status = MFCreateMediaType(out)))
		return status;
	if (FAILED(status = IMFMediaType_SetGUID(*out, &MF_MT_MAJOR_TYPE, &MFMediaType_Video)) ||
		FAILED(status = IMFMediaType_SetGUID(*out, &MF_MT_SUBTYPE, self->hevc ? &MFVideoFormat_HEVC : &MFVideoFormat_H264)) ||
		FAILED(status = IMFMediaType_SetUINT32(*out, &MF_MT_MPEG2_PROFILE, self->hevc ? HEVC_MAIN : H264_MAIN))) {
		IMFMediaType_Release(*out);
		*out = NULL;
	}
	return status;
}

static HRESULT set_input(encoder *self, IMFMediaType *type, BOOL test)
{
	RavenMediaStreamAbout about;
	unsigned index = 0;
	GUID subtype;
	if (!self->types[MAKES])
		return MF_E_TRANSFORM_TYPE_NOT_SET;
	if (!about_picture(type, &about, &subtype))
		return MF_E_INVALIDMEDIATYPE;
	while (index < PICTURES && !IsEqualGUID(pictures[index].subtype, &subtype))
		++index;
	if (index == PICTURES || about.width != self->track.kept.width || about.height != self->track.kept.height)
		return MF_E_INVALIDMEDIATYPE;
	about.format = pictures[index].format;
	if (!about.rate_numerator || !about.rate_denominator) {
		about.rate_numerator = self->track.kept.rate_numerator;
		about.rate_denominator = self->track.kept.rate_denominator;
	}
	if (test)
		return S_OK;
	drop_type(self, TAKES);
	self->track.given = about;
	return copy_type(type, &self->types[TAKES]);
}

static HRESULT set_output(encoder *self, IMFMediaType *type, BOOL test)
{
	RavenMediaTrack track;
	IMFMediaType *made;
	UINT32 profile;
	HRESULT status;
	HANDLE media;
	GUID subtype;
	if (!about_picture(type, &track.kept, &subtype) || !IsEqualGUID(&subtype, self->hevc ? &MFVideoFormat_HEVC : &MFVideoFormat_H264) ||
		!track.kept.width || !track.kept.height || !track.kept.rate_numerator || !track.kept.rate_denominator)
		return MF_E_INVALIDMEDIATYPE;
	if (!track.kept.bits_per_second && !self->settings[MEAN_RATE] && self->settings[RATE_CONTROL] != 3)
		return MF_E_INVALIDMEDIATYPE;
	track.kept.format = self->hevc ? RAVEN_MEDIA_H265 : RAVEN_MEDIA_H264;
	track.given = track.kept;
	track.given.format = RAVEN_MEDIA_NV12;
	if (!(profile = number(type, &MF_MT_MPEG2_PROFILE)))
		profile = self->hevc ? HEVC_MAIN : H264_MAIN;
	/* Only the host knows what its encoder can do. */
	if (!(media = open_stream(self, &track, profile)))
		return MF_E_INVALIDMEDIATYPE;
	RavenMediaClose(media);
	if (test)
		return S_OK;
	if (FAILED(status = copy_type(type, &made)))
		return status;
	IMFMediaType_SetUINT32(made, &MF_MT_MPEG2_PROFILE, profile);
	drop_type(self, MAKES);
	if (track.kept.width != self->track.kept.width || track.kept.height != self->track.kept.height)
		drop_type(self, TAKES);
	self->types[MAKES] = made;
	self->track.kept = track.kept;
	self->profile = profile;
	return S_OK;
}

static HRESULT set_type(IMFTransform *face, DWORD stream, IMFMediaType *type, DWORD flags, unsigned side)
{
	encoder *const self = owner(face);
	const BOOL test = flags & MFT_SET_TYPE_TEST_ONLY;
	HRESULT status = S_OK;
	if (stream)
		return MF_E_INVALIDSTREAMNUMBER;
	if (flags & ~MFT_SET_TYPE_TEST_ONLY)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (self->media && !test)
		status = MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;
	else if (type)
		status = side == TAKES ? set_input(self, type, test) : set_output(self, type, test);
	else if (!test) {
		drop_type(self, TAKES);
		if (side == MAKES)
			drop_type(self, MAKES);
	}
	if (SUCCEEDED(status) && !test)
		forget_header(self);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI transform_set_input(IMFTransform *face, DWORD stream, IMFMediaType *type, DWORD flags)
{
	return set_type(face, stream, type, flags, TAKES);
}

static HRESULT WINAPI transform_set_output(IMFTransform *face, DWORD stream, IMFMediaType *type, DWORD flags)
{
	return set_type(face, stream, type, flags, MAKES);
}

static HRESULT get_type(IMFTransform *face, DWORD stream, IMFMediaType **out, unsigned side)
{
	encoder *const self = owner(face);
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (stream)
		return MF_E_INVALIDSTREAMNUMBER;
	EnterCriticalSection(&self->lock);
	status = self->types[side] ? copy_type(self->types[side], out) : MF_E_TRANSFORM_TYPE_NOT_SET;
	if (SUCCEEDED(status) && side == MAKES) {
		learn_header(self);
		if (self->header)
			IMFMediaType_SetBlob(*out, &MF_MT_MPEG_SEQUENCE_HEADER, self->header, self->header_size);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI transform_get_input(IMFTransform *face, DWORD stream, IMFMediaType **out) { return get_type(face, stream, out, TAKES); }
static HRESULT WINAPI transform_get_output(IMFTransform *face, DWORD stream, IMFMediaType **out) { return get_type(face, stream, out, MAKES); }

static HRESULT WINAPI transform_input_status(IMFTransform *face, DWORD stream, DWORD *flags)
{
	encoder *const self = owner(face);
	HRESULT status;
	if (!flags)
		return E_POINTER;
	if (stream)
		return MF_E_INVALIDSTREAMNUMBER;
	EnterCriticalSection(&self->lock);
	status = self->types[TAKES] && self->types[MAKES] ? S_OK : MF_E_TRANSFORM_TYPE_NOT_SET;
	*flags = SUCCEEDED(status) && !self->draining ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI transform_output_status(IMFTransform *face, DWORD *flags)
{
	encoder *const self = owner(face);
	RavenMediaEncodedAbout about;
	HRESULT status;
	if (!flags)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	status = self->types[TAKES] && self->types[MAKES] ? S_OK : MF_E_TRANSFORM_TYPE_NOT_SET;
	*flags = self->media && next_sample(self, self->media, self->draining, &about, NULL, 0) == RAVEN_MEDIA_READY ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI transform_bounds(IMFTransform *face, LONGLONG lower, LONGLONG upper) { return E_NOTIMPL; }
static HRESULT WINAPI transform_event(IMFTransform *face, DWORD stream, IMFMediaEvent *event) { return E_NOTIMPL; }

static HRESULT WINAPI transform_message(IMFTransform *face, MFT_MESSAGE_TYPE message, ULONG_PTR parameter)
{
	encoder *const self = owner(face);
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (message == MFT_MESSAGE_COMMAND_FLUSH)
		close_stream(self);
	else if (message == MFT_MESSAGE_COMMAND_DRAIN && self->media && !self->draining) {
		RavenMediaEnd(self->media, 0);
		self->draining = TRUE;
	} else if (message == MFT_MESSAGE_SET_D3D_MANAGER)
		status = parameter ? E_NOTIMPL : S_OK;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT take_picture(encoder *self, IMFSample *sample)
{
	const UINT32 size = picture_size(&self->track.given);
	RavenMediaSampleAbout about = {-1, -1, size, TRUE, FALSE, 0};
	IMFMediaBuffer *buffer;
	LONGLONG time;
	BYTE *bytes;
	DWORD length;
	HRESULT status = IMFSample_ConvertToContiguousBuffer(sample, &buffer);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(IMFSample_GetSampleTime(sample, &time)))
		about.time = time;
	if (SUCCEEDED(IMFSample_GetSampleDuration(sample, &time)))
		about.duration = time;
	if (SUCCEEDED(status = IMFMediaBuffer_Lock(buffer, &bytes, NULL, &length))) {
		if (length < size)
			status = MF_E_BUFFERTOOSMALL;
		else if (!self->media && !(self->media = open_stream(self, &self->track, self->profile)))
			status = MF_E_TRANSFORM_TYPE_NOT_SET;
		else if (SUCCEEDED(status = put_picture(self, self->media, &about, bytes)))
			++self->inside;
		IMFMediaBuffer_Unlock(buffer);
	}
	IMFMediaBuffer_Release(buffer);
	return status;
}

static HRESULT WINAPI transform_input(IMFTransform *face, DWORD stream, IMFSample *sample, DWORD flags)
{
	encoder *const self = owner(face);
	HRESULT status;
	if (!sample || flags)
		return E_INVALIDARG;
	if (stream)
		return MF_E_INVALIDSTREAMNUMBER;
	EnterCriticalSection(&self->lock);
	status = !self->types[TAKES] || !self->types[MAKES] ? MF_E_TRANSFORM_TYPE_NOT_SET : self->draining ? MF_E_NOTACCEPTING : take_picture(self, sample);
	LeaveCriticalSection(&self->lock);
	return status;
}

static void describe_sample(IMFSample *sample, const RavenMediaEncodedAbout *about)
{
	IMFSample_SetSampleTime(sample, max(about->time, 0));
	if (about->duration >= 0)
		IMFSample_SetSampleDuration(sample, about->duration);
	if (about->decode_time != INT64_MIN)
		IMFSample_SetUINT64(sample, &MFSampleExtension_DecodeTimestamp, about->decode_time);
	IMFSample_SetUINT32(sample, &MFSampleExtension_CleanPoint, about->key != 0);
}

static HRESULT give_sample(encoder *self, IMFSample *sample)
{
	/* An encoder that keeps no pictures back has one for each that went in, only a moment later. */
	const BOOL wait = self->draining || (self->settings[AT_ONCE] && self->inside);
	RavenMediaEncodedAbout about;
	IMFMediaBuffer *buffer;
	DWORD state, room;
	BYTE *bytes;
	HRESULT status = IMFSample_GetBufferByIndex(sample, 0, &buffer);
	if (FAILED(status))
		return E_INVALIDARG;
	if (SUCCEEDED(status = IMFMediaBuffer_Lock(buffer, &bytes, &room, NULL))) {
		state = next_sample(self, self->media, wait, &about, bytes, room);
		if (state == RAVEN_MEDIA_READY && about.size > room)
			status = MF_E_BUFFERTOOSMALL;
		else if (state == RAVEN_MEDIA_READY && !self->header)
			read_header(self, bytes, about.size);
		IMFMediaBuffer_Unlock(buffer);
		if (state != RAVEN_MEDIA_READY)
			status = state == RAVEN_MEDIA_FAILED ? E_FAIL : MF_E_TRANSFORM_NEED_MORE_INPUT;
		/* All of the stream is out. Another picture begins the next one. */
		if (state == RAVEN_MEDIA_ENDED)
			close_stream(self);
	}
	if (SUCCEEDED(status)) {
		self->inside -= self->inside != 0;
		IMFMediaBuffer_SetCurrentLength(buffer, about.size);
		describe_sample(sample, &about);
	}
	IMFMediaBuffer_Release(buffer);
	return status;
}

static HRESULT WINAPI transform_output(IMFTransform *face, DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER *out, DWORD *happened)
{
	encoder *const self = owner(face);
	HRESULT status;
	if (!out || !happened || count != 1 || flags)
		return E_INVALIDARG;
	if (out->dwStreamID)
		return MF_E_INVALIDSTREAMNUMBER;
	*happened = 0;
	out->dwStatus = 0;
	out->pEvents = NULL;
	EnterCriticalSection(&self->lock);
	status = !self->types[TAKES] || !self->types[MAKES] ? MF_E_TRANSFORM_TYPE_NOT_SET : !self->media ? MF_E_TRANSFORM_NEED_MORE_INPUT :
		out->pSample ? give_sample(self, out->pSample) : E_INVALIDARG;
	LeaveCriticalSection(&self->lock);
	return status;
}

static IMFTransformVtbl transform_table = {transform_query, transform_reference, transform_release, transform_limits, transform_count,
	transform_ids, transform_input_info, transform_output_info, transform_attributes, transform_stream_attributes, transform_stream_attributes,
	transform_delete_input, transform_add_inputs, transform_offer_input, transform_offer_output, transform_set_input, transform_set_output,
	transform_get_input, transform_get_output, transform_input_status, transform_output_status, transform_bounds, transform_event,
	transform_message, transform_input, transform_output};

/* ---- the classes ---- */

static HRESULT make_encoder(BOOL hevc, REFIID iid, void **out)
{
	encoder *const self = CoTaskMemAlloc(sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	ZeroMemory(self, sizeof *self);
	self->transform.lpVtbl = &transform_table;
	self->codec.lpVtbl = &codec_table;
	self->references = 1;
	self->hevc = hevc;
	InitializeCriticalSection(&self->lock);
	InterlockedIncrement(&objects);
	default_settings(self);
	self->news = CreateEventW(NULL, FALSE, FALSE, NULL);
	status = self->news ? MFCreateAttributes(&self->attributes, 1) : E_OUTOFMEMORY;
	if (SUCCEEDED(status))
		status = transform_query(&self->transform, iid, out);
	transform_release(&self->transform);
	return status;
}

static HRESULT WINAPI class_query(IClassFactory *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IClassFactory) ? face : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI class_reference(IClassFactory *face) { return 2; }
static ULONG WINAPI class_release(IClassFactory *face) { return 1; }
static HRESULT WINAPI class_create(IClassFactory *face, IUnknown *outer, REFIID iid, void **out);
static HRESULT WINAPI class_lock(IClassFactory *face, WINBOOL lock)
{
	lock ? InterlockedIncrement(&objects) : InterlockedDecrement(&objects);
	return S_OK;
}
static IClassFactoryVtbl class_table = {class_query, class_reference, class_release, class_create, class_lock};
static IClassFactory classes[2] = {{&class_table}, {&class_table}};

static HRESULT WINAPI class_create(IClassFactory *face, IUnknown *outer, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : make_encoder(face == &classes[1], iid, out);
}

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID wanted, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualGUID(wanted, &CLSID_RavenH264))
		return class_query(&classes[0], iid, out);
	return IsEqualGUID(wanted, &CLSID_RavenHevc) ? class_query(&classes[1], iid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
