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
