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

static int read_movie(const WCHAR *path)
{
	AVIFILEINFOW info;
	AVISTREAMINFOW about;
	IAVIFile *file;
	IAVIStream *video, *audio;
	IGetFrame *frames;
	const BITMAPINFOHEADER *frame;
	BITMAPINFOHEADER head;
	LONG size = 0, samples = 0;
	CHECK(AVIFileOpenW(&file, path, OF_READ | OF_SHARE_DENY_NONE, NULL) == AVIERR_OK);
	CHECK(AVIFileInfoW(file, &info, sizeof info) == AVIERR_OK && info.dwStreams == 2 && info.dwWidth == WIDTH && info.dwHeight == HEIGHT);
	CHECK(info.dwRate / info.dwScale == 10 && info.dwLength == FRAMES);
	CHECK(AVIFileGetStream(file, &video, streamtypeVIDEO, 0) == AVIERR_OK && AVIFileGetStream(file, &audio, streamtypeAUDIO, 0) == AVIERR_OK);
	CHECK(AVIStreamInfoW(video, &about, sizeof about) == AVIERR_OK && about.dwLength == FRAMES && !lstrcmpW(about.szName, L"Pictures"));
	CHECK(AVIStreamLength(audio) == RATE && !AVIStreamStart(audio));
	CHECK(AVIStreamReadFormat(video, 0, NULL, &size) == AVIERR_OK && size == sizeof head);
	CHECK(AVIStreamReadFormat(video, 0, &head, &size) == AVIERR_OK && RtlEqualMemory(&head, &format, sizeof head));
	CHECK(AVIStreamRead(video, 7, 1, NULL, 0, &size, NULL) == AVIERR_OK && size == sizeof picture);
	CHECK(AVIStreamRead(video, 7, 1, got, 4, &size, &samples) == AVIERR_BUFFERTOOSMALL && !samples);
	CHECK(AVIStreamRead(video, 7, 1, got, sizeof got, &size, &samples) == AVIERR_OK && samples == 1 && painted(got, 7));
	/* A read of sound goes over the chunks it was written in. */
	CHECK(AVIStreamRead(audio, 500, 2000, heard, sizeof heard, &size, &samples) == AVIERR_OK && size == 4000 && samples == 2000);
	CHECK(RtlEqualMemory(heard, sound + 500, 4000));
	CHECK(AVIStreamFindSample(video, 4, FIND_PREV | FIND_KEY) == 4 && AVIStreamFindSample(video, FRAMES, FIND_NEXT | FIND_ANY) == -1);
	CHECK(AVIStreamTimeToSample(video, 500) == 5 && AVIStreamSampleToTime(video, 5) == 500 && AVIStreamSampleToTime(audio, RATE / 2) == 500);
	CHECK((frames = AVIStreamGetFrameOpen(video, NULL)) && (frame = AVIStreamGetFrame(frames, 3)) && frame->biBitCount == 32);
	CHECK(painted((const BYTE *)frame + frame->biSize, 3) && !AVIStreamGetFrame(frames, FRAMES));
	CHECK(AVIStreamGetFrameClose(frames) == AVIERR_OK);
	head.biBitCount = 24;
	head.biSizeImage = 0;
	CHECK((frames = AVIStreamGetFrameOpen(video, &head)) && (frame = AVIStreamGetFrame(frames, 2)) && frame->biBitCount == 24);
	paint(2);
	CHECK(RtlEqualMemory((const BYTE *)frame + frame->biSize, picture, 3));
	AVIStreamGetFrameClose(frames);
	AVIStreamRelease(video);
	AVIStreamRelease(audio);
	CHECK(!AVIFileRelease(file));
	return 0;
}

/* Without its index a file is read chunk after chunk. */
static int read_cut_off(void)
{
	const HANDLE file = CreateFileW(movie, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	DWORD size;
	static BYTE all[65536];
	CHECK(file != INVALID_HANDLE_VALUE && ReadFile(file, all, sizeof all, &size, NULL) && size < sizeof all);
	for (DWORD at = 0; at + 4 < size; ++at)
		if (RtlEqualMemory(all + at, "idx1", 4)) {
			SetFilePointer(file, at, NULL, FILE_BEGIN);
			CHECK(SetEndOfFile(file));
			CloseHandle(file);
			return read_movie(movie);
		}
	return __LINE__;
}

static int edit_movie(void)
{
	IAVIStream *video, *edited, *part, *streams[1];
	IAVIFile *made;
	AVICOMPRESSOPTIONS options, *all[1] = {&options};
	LONG start = 2, length = 3, size;
	ZeroMemory(&options, sizeof options);
	CHECK(AVIStreamOpenFromFileW(&video, movie, streamtypeVIDEO, 0, OF_READ, NULL) == AVIERR_OK);
	CHECK(CreateEditableStream(&edited, video) == AVIERR_OK && AVIStreamLength(edited) == FRAMES);
	CHECK(EditStreamCut(edited, &start, &length, &part) == AVIERR_OK && start == 2 && length == 3);
	CHECK(AVIStreamLength(edited) == FRAMES - 3 && AVIStreamLength(part) == 3);
	CHECK(AVIStreamRead(edited, 2, 1, got, sizeof got, &size, NULL) == AVIERR_OK && painted(got, 5));
	CHECK(AVIStreamRead(part, 0, 1, got, sizeof got, &size, NULL) == AVIERR_OK && painted(got, 2));
	start = 0;
	CHECK(EditStreamPaste(edited, &start, &length, part, 1, 2) == AVIERR_OK && !start && length == 2 && AVIStreamLength(edited) == FRAMES - 1);
	CHECK(AVIStreamRead(edited, 1, 1, got, sizeof got, &size, NULL) == AVIERR_OK && painted(got, 4));
	CHECK(AVIStreamRead(edited, 2, 1, got, sizeof got, &size, NULL) == AVIERR_OK && painted(got, 0));
	CHECK(EditStreamSetNameW(edited, L"Cut") == AVIERR_OK);
	streams[0] = edited;
	CHECK(AVISaveVW(other, NULL, NULL, 1, streams, all) == AVIERR_OK);
	AVIStreamRelease(part);
	CHECK(AVIStreamOpenFromFileW(&part, other, 0, 0, OF_READ, NULL) == AVIERR_OK && AVIStreamLength(part) == FRAMES - 1);
	CHECK(AVIStreamRead(part, 1, 1, got, sizeof got, &size, NULL) == AVIERR_OK && painted(got, 4));
	AVIStreamRelease(part);
	/* The clipboard keeps a file and its first picture. */
	CHECK(AVIMakeFileFromStreams(&made, 1, streams) == AVIERR_OK && AVIPutFileOnClipboard(made) == AVIERR_OK);
	AVIFileRelease(made);
	CHECK(IsClipboardFormatAvailable(CF_RIFF) && IsClipboardFormatAvailable(CF_DIB) && !IsClipboardFormatAvailable(CF_WAVE));
	CHECK(AVIGetFromClipboard(&made) == AVIERR_OK && made && AVIFileGetStream(made, &part, streamtypeVIDEO, 0) == AVIERR_OK);
	CHECK(AVIStreamLength(part) == FRAMES - 1 && AVIStreamRead(part, 2, 1, got, sizeof got, &size, NULL) == AVIERR_OK && painted(got, 0));
	AVIStreamRelease(part);
	AVIFileRelease(made);
	CHECK(AVIClearClipboard() == AVIERR_OK && !IsClipboardFormatAvailable(CF_RIFF));
	AVIStreamRelease(edited);
	AVIStreamRelease(video);
	return 0;
}

static int check_wave(void)
{
	IAVIStream *audio, *copy, *smaller;
	AVICOMPRESSOPTIONS options, *all[1] = {&options};
	WAVEFORMATEX half = {WAVE_FORMAT_PCM, 1, RATE, RATE, 1, 8, 0};
	DWORD head[3], done;
	LONG size = 0, samples = 0;
	HANDLE file;
	ZeroMemory(&options, sizeof options);
	CHECK(AVIStreamOpenFromFileW(&audio, movie, streamtypeAUDIO, 0, OF_READ, NULL) == AVIERR_OK);
	CHECK(AVISaveVW(wave, NULL, NULL, 1, &audio, all) == AVIERR_OK);
	file = CreateFileW(wave, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
	CHECK(file != INVALID_HANDLE_VALUE && ReadFile(file, head, sizeof head, &done, NULL) && head[2] == mmioFOURCC('W', 'A', 'V', 'E'));
	CHECK(head[1] + 8 == GetFileSize(file, NULL) && CloseHandle(file));
	CHECK(AVIStreamOpenFromFileW(&copy, wave, streamtypeAUDIO, 0, OF_READ, NULL) == AVIERR_OK && AVIStreamLength(copy) == RATE);
	CHECK(AVIStreamRead(copy, 0, RATE, heard, sizeof heard, &size, &samples) == AVIERR_OK && samples == RATE && RtlEqualMemory(heard, sound, sizeof sound));
	/* The same sound in bytes. */
	options.fccType = streamtypeAUDIO;
	options.lpFormat = &half;
	options.cbFormat = sizeof half;
	CHECK(AVIMakeCompressedStream(&smaller, copy, &options, NULL) == AVIERR_OK && AVIStreamLength(smaller) == RATE);
	CHECK(AVIStreamRead(smaller, 100, 10, heard, sizeof heard, &size, &samples) == AVIERR_OK && size == 10 && samples == 10);
	AVIStreamRelease(smaller);
	AVIStreamRelease(copy);
	AVIStreamRelease(audio);
	return 0;
}

static int check_filter(void)
{
	WCHAR text[400];
	char few[4];
	int parts = 0;
	CHECK(AVIBuildFilterW(text, ARRAYSIZE(text), FALSE) == AVIERR_OK);
	for (const WCHAR *at = text; *at; at += lstrlenW(at) + 1)
		++parts;
	CHECK(parts >= 4 && !(parts & 1) && AVIBuildFilterA(few, sizeof few, FALSE) == AVIERR_BUFFERTOOSMALL);
	return 0;
}

int raven_entry(void)
{
	IAVIFile *file;
	int failed;
	AVIFileInit();
	for (int index = 0; index < RATE; ++index)
		sound[index] = (short)(index * 37);
	GetTempPathW(MAX_PATH - 32, folder);
	wsprintfW(movie, L"%sraven-%x.avi", folder, GetCurrentProcessId());
	wsprintfW(other, L"%sraven-%x-cut.avi", folder, GetCurrentProcessId());
	wsprintfW(wave, L"%sraven-%x.wav", folder, GetCurrentProcessId());
	CHECK(AVIFileOpenW(&file, movie, OF_READ, NULL) == AVIERR_FILEOPEN && !file);
	if ((failed = write_movie()) || (failed = read_movie(movie)) || (failed = edit_movie()) || (failed = check_wave()) || (failed = read_cut_off()) ||
		(failed = check_filter()))
		return failed;
	DeleteFileW(movie);
	DeleteFileW(other);
	DeleteFileW(wave);
	AVIFileExit();
	return 0;
}
