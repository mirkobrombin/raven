#pragma once

/*
 * ravenhost.dll's media calls, on which the guest's Media Foundation stands: a media file is split into its streams and decoded on the
 * host. The guest reads the file, as the program could, and hands over the parts the host asks for. No call waits. The event given when the
 * file is opened, one that resets itself, is set whenever a call may answer something else than before.
 */

#include <stdint.h>

/* What RavenMediaDescribe and RavenMediaTake answer. */
enum { RAVEN_MEDIA_WAITING, RAVEN_MEDIA_READY, RAVEN_MEDIA_ENDED, RAVEN_MEDIA_FAILED };

/* What a stream holds. The raw formats are also what it can be decoded into. */
enum {
	RAVEN_MEDIA_UNKNOWN,
	RAVEN_MEDIA_BGRX, RAVEN_MEDIA_BGRA, RAVEN_MEDIA_BGR, RAVEN_MEDIA_BGR16, RAVEN_MEDIA_NV12, RAVEN_MEDIA_I420, RAVEN_MEDIA_YV12, RAVEN_MEDIA_YUY2,
	RAVEN_MEDIA_UYVY, RAVEN_MEDIA_P010,
	RAVEN_MEDIA_PCM = 32, RAVEN_MEDIA_FLOAT,
	RAVEN_MEDIA_H264 = 64, RAVEN_MEDIA_H265, RAVEN_MEDIA_MPEG4, RAVEN_MEDIA_MPEG1, RAVEN_MEDIA_MPEG2, RAVEN_MEDIA_WMV1, RAVEN_MEDIA_WMV2, RAVEN_MEDIA_WMV3,
	RAVEN_MEDIA_VC1, RAVEN_MEDIA_MJPEG, RAVEN_MEDIA_VP8, RAVEN_MEDIA_VP9, RAVEN_MEDIA_AV1, RAVEN_MEDIA_THEORA, RAVEN_MEDIA_H263,
	RAVEN_MEDIA_AAC = 96, RAVEN_MEDIA_MP3, RAVEN_MEDIA_MP2, RAVEN_MEDIA_WMA2, RAVEN_MEDIA_WMA3, RAVEN_MEDIA_WMA_LOSSLESS, RAVEN_MEDIA_AC3, RAVEN_MEDIA_EAC3,
	RAVEN_MEDIA_DTS, RAVEN_MEDIA_FLAC, RAVEN_MEDIA_ALAC, RAVEN_MEDIA_OPUS, RAVEN_MEDIA_VORBIS, RAVEN_MEDIA_AMR
};

/* How a stream is wanted: not at all, as the file has it, or decoded. */
enum { RAVEN_MEDIA_SKIPPED, RAVEN_MEDIA_STORED, RAVEN_MEDIA_DECODED };

typedef struct RavenMediaRange {
	uint64_t offset;
	uint32_t length, unused;
} RavenMediaRange;

/* Times are in units of 100 nanoseconds; -1 for one the file does not say. */
typedef struct RavenMediaAbout {
	int64_t duration;
	uint32_t stream_count, unused;
} RavenMediaAbout;

typedef struct RavenMediaStreamAbout {
	uint32_t video, format;
	uint32_t width, height, rate_numerator, rate_denominator, aspect_x, aspect_y;
	uint32_t rate, channels, bits, block, bits_per_second;
	/* The size of the decoder's own data. */
	uint32_t extra;
	/* AAC that a program hands over: how its blocks are laid out, 0 for bare ones and 1 for ADTS, and the first four bytes of the decoder's
	 * configuration, the first one lowest; zero when the program does not say. */
	uint32_t aac_payload, aac_configuration;
} RavenMediaStreamAbout;

/* Zero leaves the member as the stream has it. */
typedef struct RavenMediaChoice {
	uint32_t kind, format;
	uint32_t width, height;
	uint32_t rate, channels, bits, unused;
} RavenMediaChoice;

/* What RavenMediaMake puts streams together into. */
enum {
	RAVEN_MEDIA_FILE_MP4 = 1, RAVEN_MEDIA_FILE_FRAGMENTED_MP4, RAVEN_MEDIA_FILE_3GP, RAVEN_MEDIA_FILE_ASF, RAVEN_MEDIA_FILE_AVI, RAVEN_MEDIA_FILE_WAVE,
	RAVEN_MEDIA_FILE_MP3, RAVEN_MEDIA_FILE_ADTS, RAVEN_MEDIA_FILE_AC3
};

/* A stream of a file that is made: what the program hands over, and what the file keeps. */
typedef struct RavenMediaTrack {
	RavenMediaStreamAbout given, kept;
} RavenMediaTrack;

/* How pictures are encoded: at a bitrate or for a quality up to 100, with a whole picture at least every so many, so many pictures between two
 * others that need both, for players of a profile, which has the number of the format's own, and with so much care up to 100. Zero leaves
 * the distance and the profile to the encoder. */
enum { RAVEN_MEDIA_BY_BITRATE, RAVEN_MEDIA_BY_QUALITY };
typedef struct RavenMediaEncoding {
	uint32_t mode, quality, distance, between, profile, at_once, care, unused;
} RavenMediaEncoding;

/* An encoded sample. One that others need is decoded before it is shown, the first even before zero; INT64_MIN when that is not known. */
typedef struct RavenMediaEncodedAbout {
	int64_t time, duration, decode_time;
	uint32_t size, key;
} RavenMediaEncodedAbout;

typedef struct RavenMediaSampleAbout {
	int64_t time, duration;
	uint32_t size, key, gap, unused;
} RavenMediaSampleAbout;

#ifdef __cplusplus
static_assert(sizeof(RavenMediaRange) == 16 && sizeof(RavenMediaAbout) == 16 && sizeof(RavenMediaStreamAbout) == 64 && sizeof(RavenMediaChoice) == 32 &&
	sizeof(RavenMediaSampleAbout) == 32 && sizeof(RavenMediaTrack) == 128 && sizeof(RavenMediaEncoding) == 32 && sizeof(RavenMediaEncodedAbout) == 32,
	"the media structures have one layout for every guest");
#endif

#ifdef _WIN32
/* NULL when the host has no GStreamer. */
__declspec(dllimport) HANDLE WINAPI RavenMediaOpen(const UINT64 *size, HANDLE event);
__declspec(dllimport) BOOL WINAPI RavenMediaClose(HANDLE media);
/* Whether the host waits for bytes, and which; and their arrival. A length of zero says that the file ends there. */
__declspec(dllimport) BOOL WINAPI RavenMediaWanted(HANDLE media, RavenMediaRange *range);
__declspec(dllimport) BOOL WINAPI RavenMediaFeed(HANDLE media, const RavenMediaRange *range, const BYTE *bytes);
__declspec(dllimport) DWORD WINAPI RavenMediaDescribe(HANDLE media, RavenMediaAbout *about);
/* One of the streams; the decoder's own data is copied when there is room for all of it. */
__declspec(dllimport) BOOL WINAPI RavenMediaStream(HANDLE media, DWORD index, RavenMediaStreamAbout *about, BYTE *extra, DWORD room);
/* Delivers the streams from a time on, with a choice for each. */
__declspec(dllimport) BOOL WINAPI RavenMediaStart(HANDLE media, const INT64 *time, const RavenMediaChoice *choices, DWORD count);
/* The next sample of a stream. It stays the next one until its bytes are taken, which needs room for all of them. */
__declspec(dllimport) DWORD WINAPI RavenMediaTake(HANDLE media, DWORD stream, RavenMediaSampleAbout *about, BYTE *bytes, DWORD room);

/* A file made from samples, over a handle that RavenMediaClose closes too; NULL when the host cannot make such a file. The event is set as
 * for a file that is read. */
__declspec(dllimport) HANDLE WINAPI RavenMediaMake(DWORD file, const RavenMediaTrack *tracks, DWORD count, HANDLE event);
/* RAVEN_MEDIA_WAITING while too many samples wait for the encoder, RAVEN_MEDIA_READY once this one was taken. */
__declspec(dllimport) DWORD WINAPI RavenMediaPut(HANDLE media, DWORD track, const RavenMediaSampleAbout *about, const BYTE *bytes);
/* Nothing more comes on a track. */
__declspec(dllimport) BOOL WINAPI RavenMediaEnd(HANDLE media, DWORD track);
/* The next bytes of the file and where they belong, which may be over earlier ones. They stay the next ones until they are taken, which
 * needs room for all of them. RAVEN_MEDIA_ENDED when the file is whole. */
__declspec(dllimport) DWORD WINAPI RavenMediaMade(HANDLE media, RavenMediaRange *range, BYTE *bytes, DWORD room);

/* A stream of pictures encoded without a file around it: the samples go in as track 0 of a file that is made, and come out one by one. */
__declspec(dllimport) HANDLE WINAPI RavenMediaEncode(const RavenMediaTrack *track, const RavenMediaEncoding *how, HANDLE event);
/* The next encoded sample, which stays the next one until its bytes are taken. */
__declspec(dllimport) DWORD WINAPI RavenMediaEncoded(HANDLE media, RavenMediaEncodedAbout *about, BYTE *bytes, DWORD room);
#endif
