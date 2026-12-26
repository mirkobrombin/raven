/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A film for the clients that play one. */
#pragma once
#include <windows.h>
#include <vfw.h>

/* Frames of one colour each, ten a second, and none of sound: machines without a sound device play it too. */
static BOOL make_film(const WCHAR *path, int width, int height, int frames)
{
	static BYTE picture[64 * 48 * 3];
	IAVIFile *file;
	IAVIStream *stream;
	AVISTREAMINFOW about;
	BITMAPINFOHEADER format = {sizeof format, width, height, 1, 24, BI_RGB, width * height * 3};
	BOOL good;
	DeleteFileW(path);
	if (AVIFileOpenW(&file, path, OF_CREATE | OF_WRITE, NULL))
		return FALSE;
	memset(&about, 0, sizeof about);
	about.fccType = streamtypeVIDEO, about.dwScale = 1, about.dwRate = 10, about.dwSuggestedBufferSize = sizeof picture;
	SetRect(&about.rcFrame, 0, 0, width, height);
	good = !AVIFileCreateStreamW(file, &stream, &about);
	good = good && !AVIStreamSetFormat(stream, 0, &format, sizeof format);
	for (int frame = 0; good && frame < frames; ++frame) {
		for (int at = 0; at < width * height; ++at)
			picture[at * 3] = 0, picture[at * 3 + 1] = (BYTE)(frame * 12), picture[at * 3 + 2] = 200;
		good = !AVIStreamWrite(stream, frame, 1, picture, width * height * 3, AVIIF_KEYFRAME, NULL, NULL);
	}
	AVIStreamRelease(stream);
	AVIFileRelease(file);
	return good;
}
