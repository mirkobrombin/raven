/* A film of one second, 64x48 at 10 pictures a second and with sound, whose path is the last word of the command line, read into surfaces
 * and buffers of the program through amstream.dll. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <ddraw.h>
#include <mmstream.h>
#include <amstream.h>
#include <ddstream.h>
#include <austream.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { TENTH = 1000000 };

static IAMMultiMediaStream *film;
static IDirectDraw *drawing;

static const WCHAR *last_word(void)
{
	const WCHAR *const line = GetCommandLineW();
	const WCHAR *at = line + lstrlenW(line);
	while (at > line && at[-1] != L' ')
		--at;
	return at;
}

static int open_film(BOOL pictures, BOOL sound)
{
	CHECK(CoCreateInstance(&CLSID_AMMultiMediaStream, NULL, CLSCTX_INPROC_SERVER, &IID_IAMMultiMediaStream, (void **)&film) == S_OK);
	CHECK(IAMMultiMediaStream_Initialize(film, STREAMTYPE_READ, AMMSF_NOGRAPHTHREAD, NULL) == S_OK);
	if (pictures)
		CHECK(IAMMultiMediaStream_AddMediaStream(film, (IUnknown *)drawing, &MSPID_PrimaryVideo, 0, NULL) == S_OK);
	if (sound)
		CHECK(IAMMultiMediaStream_AddMediaStream(film, NULL, &MSPID_PrimaryAudio, 0, NULL) == S_OK);
	CHECK(IAMMultiMediaStream_OpenFile(film, last_word(), 0) == S_OK);
	return 0;
}

static IDirectDrawStreamSample *picture_sample(void)
{
	IMediaStream *stream = NULL;
	IDirectDrawMediaStream *pictures = NULL;
	IDirectDrawStreamSample *sample = NULL;
	if (IAMMultiMediaStream_GetMediaStream(film, &MSPID_PrimaryVideo, &stream) == S_OK) {
		IMediaStream_QueryInterface(stream, &IID_IDirectDrawMediaStream, (void **)&pictures);
		IMediaStream_Release(stream);
	}
	if (pictures) {
		IDirectDrawMediaStream_CreateSample(pictures, NULL, NULL, 0, &sample);
		IDirectDrawMediaStream_Release(pictures);
	}
	return sample;
}

/* White is on the left and blue on the right of the upper lines. */
static BOOL bars(IDirectDrawStreamSample *sample)
{
	DDSURFACEDESC about = {.dwSize = sizeof about};
	IDirectDrawSurface *surface = NULL;
	RECT part;
	BOOL right = FALSE;
	if (IDirectDrawStreamSample_GetSurface(sample, &surface, &part) != S_OK || !surface)
		return FALSE;
	if (part.right - part.left == 64 && part.bottom - part.top == 48 && IDirectDrawSurface_Lock(surface, NULL, &about, DDLOCK_WAIT | DDLOCK_READONLY, NULL) == DD_OK) {
		const UINT size = about.ddpfPixelFormat.dwRGBBitCount / 8;
		const BYTE *const line = (const BYTE *)about.lpSurface + 4 * about.lPitch;
		/* Blue is in the low bits of each pixel. */
		if (size >= 3)
			right = line[3 * size] > 0x90 && line[3 * size + 2] > 0x90 && line[61 * size] > 0x60 && line[61 * size + 2] < 0x60;
		else if (size == 2)
			right = (((const WORD *)line)[3] & 0x1f) > 16 && (((const WORD *)line)[3] >> 11 & 0xf) > 8 && (((const WORD *)line)[61] & 0x1f) > 10;
		IDirectDrawSurface_Unlock(surface, NULL);
	}
	IDirectDrawSurface_Release(surface);
	return right;
}

static int pictures(void)
{
	IDirectDrawStreamSample *sample;
	STREAM_TYPE type;
	STREAM_TIME start = -1, end = -1, before = -1, length = 0;
	DWORD flags = 0;
	HANDLE over = NULL;
	int line, count = 0;
	if ((line = open_film(TRUE, FALSE)))
		return line;
	CHECK(IAMMultiMediaStream_GetInformation(film, &flags, &type) == S_OK && type == STREAMTYPE_READ && flags & MMSSF_SUPPORTSEEK);
	CHECK(IAMMultiMediaStream_GetDuration(film, &length) == S_OK && length > 9 * TENTH && length < 11 * TENTH);
	CHECK((sample = picture_sample()));
	CHECK(IDirectDrawStreamSample_Update(sample, 0, NULL, NULL, 0) == MS_E_NOTRUNNING);
	CHECK(IAMMultiMediaStream_GetEndOfStreamEventHandle(film, &over) == S_OK && over);
	CHECK(IAMMultiMediaStream_SetState(film, STREAMSTATE_RUN) == S_OK);
	while (IDirectDrawStreamSample_Update(sample, 0, NULL, NULL, 0) == S_OK) {
		CHECK(IDirectDrawStreamSample_GetSampleTimes(sample, &start, &end, NULL) == S_OK && start > before && end > start);
		CHECK(bars(sample));
		before = start;
		++count;
	}
	CHECK(count == 10 && before > 8 * TENTH && before < 10 * TENTH);
	CHECK(IDirectDrawStreamSample_Update(sample, 0, NULL, NULL, 0) == MS_S_ENDOFSTREAM);
	CHECK(WaitForSingleObject(over, 5000) == WAIT_OBJECT_0);
	/* The second half, without waiting for each picture but asking for it. */
	CHECK(IAMMultiMediaStream_SetState(film, STREAMSTATE_STOP) == S_OK && IAMMultiMediaStream_Seek(film, 5 * TENTH) == S_OK);
	CHECK(IAMMultiMediaStream_SetState(film, STREAMSTATE_RUN) == S_OK);
	for (count = 0;; ++count) {
		const HRESULT status = IDirectDrawStreamSample_Update(sample, SSUPDATE_ASYNC, NULL, NULL, 0);
		if (status == MS_S_ENDOFSTREAM)
			break;
		CHECK(status == MS_S_PENDING || status == S_OK);
		if (IDirectDrawStreamSample_CompletionStatus(sample, COMPSTAT_WAIT, 5000) != S_OK)
			break;
	}
	CHECK(count == 5);
	CHECK(IAMMultiMediaStream_SetState(film, STREAMSTATE_STOP) == S_OK);
	IDirectDrawStreamSample_Release(sample);
	CHECK(IAMMultiMediaStream_Release(film) == 0);
	return 0;
}

static int sound(void)
{
	static BYTE room[8820];
	IMediaStream *stream = NULL;
	IAudioMediaStream *tones = NULL;
	IAudioStreamSample *sample = NULL;
	IAudioData *data = NULL;
	WAVEFORMATEX format = {0};
	DWORD total = 0;
	BOOL loud = FALSE;
	int line;
	if ((line = open_film(FALSE, TRUE)))
		return line;
	CHECK(IAMMultiMediaStream_GetMediaStream(film, &MSPID_PrimaryVideo, &stream) == MS_E_NOSTREAM);
	CHECK(IAMMultiMediaStream_GetMediaStream(film, &MSPID_PrimaryAudio, &stream) == S_OK);
	CHECK(IMediaStream_QueryInterface(stream, &IID_IAudioMediaStream, (void **)&tones) == S_OK);
	IMediaStream_Release(stream);
	CHECK(IAudioMediaStream_GetFormat(tones, &format) == S_OK);
	CHECK(format.wFormatTag == WAVE_FORMAT_PCM && format.nSamplesPerSec == 44100 && format.nChannels == 1 && format.wBitsPerSample == 16);
	CHECK(CoCreateInstance(&CLSID_AMAudioData, NULL, CLSCTX_INPROC_SERVER, &IID_IAudioData, (void **)&data) == S_OK);
	CHECK(IAudioData_SetBuffer(data, sizeof room, room, 0) == S_OK && IAudioData_SetFormat(data, &format) == S_OK);
	CHECK(IAudioMediaStream_CreateSample(tones, data, 0, &sample) == S_OK);
	CHECK(IAMMultiMediaStream_SetState(film, STREAMSTATE_RUN) == S_OK);
	while (IAudioStreamSample_Update(sample, 0, NULL, NULL, 0) == S_OK) {
		DWORD length = 0, used = 0;
		CHECK(IAudioData_GetInfo(data, &length, NULL, &used) == S_OK && length == sizeof room && used && used <= length && total < 200000);
		for (DWORD at = 0; at + 1 < used; at += 2)
			loud |= *(const SHORT *)(room + at) > 1000;
		total += used;
	}
	CHECK(loud && total > 80000 && total < 96000);
	CHECK(IAMMultiMediaStream_SetState(film, STREAMSTATE_STOP) == S_OK);
	IAudioStreamSample_Release(sample);
	IAudioData_Release(data);
	IAudioMediaStream_Release(tones);
	CHECK(IAMMultiMediaStream_Release(film) == 0);
	return 0;
}

int raven_entry(void)
{
	int line;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)));
	CHECK(DirectDrawCreate(NULL, &drawing, NULL) == DD_OK && IDirectDraw_SetCooperativeLevel(drawing, NULL, DDSCL_NORMAL) == DD_OK);
	if ((line = pictures()))
		return line;
	return sound();
}
