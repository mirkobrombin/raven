#include <windows.h>
#include <mmsystem.h>
#include <vfw.h>

/* AVI and WAV files: pictures and sound are written to a file, read again through its index and without one, cut and pasted, saved through
 * AVISaveV and carried over the clipboard. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { WIDTH = 16, HEIGHT = 8, FRAMES = 10, RATE = 8000 };

static DWORD picture[WIDTH * HEIGHT], got[WIDTH * HEIGHT];
static short sound[RATE], heard[RATE];
static WCHAR folder[MAX_PATH], movie[MAX_PATH], other[MAX_PATH], wave[MAX_PATH];

static void paint(int number)
{
	for (int index = 0; index < WIDTH * HEIGHT; ++index)
		picture[index] = 0x010203 * (number + 1) + index;
}

static BOOL painted(const void *bytes, int number)
{
	paint(number);
	return RtlEqualMemory(bytes, picture, sizeof picture);
}

static const BITMAPINFOHEADER format = {sizeof format, WIDTH, HEIGHT, 1, 32, BI_RGB, sizeof picture};
static const WAVEFORMATEX pcm = {WAVE_FORMAT_PCM, 1, RATE, 2 * RATE, 2, 16, 0};

static int write_movie(void)
{
	AVISTREAMINFOW info = {streamtypeVIDEO};
	IAVIFile *file;
	IAVIStream *video, *audio;
	LONG samples = 0, bytes = 0;
	CHECK(AVIFileOpenW(&file, movie, OF_CREATE | OF_WRITE, NULL) == AVIERR_OK);
	info.dwScale = 1;
	info.dwRate = 10;
	SetRect(&info.rcFrame, 0, 0, WIDTH, HEIGHT);
	lstrcpyW(info.szName, L"Pictures");
	CHECK(AVIFileCreateStreamW(file, &video, &info) == AVIERR_OK);
	CHECK(AVIStreamWrite(video, 0, 1, picture, sizeof picture, AVIIF_KEYFRAME, NULL, NULL) != AVIERR_OK);
	CHECK(AVIStreamSetFormat(video, 0, (void *)&format, sizeof format) == AVIERR_OK);
	ZeroMemory(&info, sizeof info);
	info.fccType = streamtypeAUDIO;
	info.dwScale = info.dwSampleSize = pcm.nBlockAlign;
	info.dwRate = pcm.nAvgBytesPerSec;
	CHECK(AVIFileCreateStreamW(file, &audio, &info) == AVIERR_OK && AVIStreamSetFormat(audio, 0, (void *)&pcm, sizeof(PCMWAVEFORMAT)) == AVIERR_OK);
	for (int index = 0; index < FRAMES; ++index) {
		paint(index);
		CHECK(AVIStreamWrite(video, index, 1, picture, sizeof picture, AVIIF_KEYFRAME, &samples, &bytes) == AVIERR_OK && samples == 1 && bytes == sizeof picture);
		CHECK(AVIStreamWrite(audio, index * RATE / FRAMES, RATE / FRAMES, sound + index * RATE / FRAMES, 2 * RATE / FRAMES, 0, &samples, NULL) == AVIERR_OK &&
			samples == RATE / FRAMES);
	}
	CHECK(AVIFileWriteData(file, mmioFOURCC('I', 'S', 'F', 'T'), "raven", 6) == AVIERR_OK);
	AVIStreamRelease(video);
	AVIStreamRelease(audio);
	CHECK(!AVIFileRelease(file));
	return 0;
}
