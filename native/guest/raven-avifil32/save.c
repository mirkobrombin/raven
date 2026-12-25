/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Saving streams into a file, and the choice of how. */
#include "avi.h"

#define SOUND_AHEAD 750

/* ---- Sound in another format ---- */

HRESULT convert_sound(IAVIStream **out, IAVIStream *source, const AVISTREAMINFOW *info, const AVICOMPRESSOPTIONS *options)
{
	WAVEFORMATEX *const wanted = options->lpFormat;
	const LONG end = info->dwStart + info->dwLength;
	LONG size, position = info->dwStart;
	WAVEFORMATEX *const have = stream_format(source, position, &size);
	AVISTREAMINFOW made = *info;
	ACMSTREAMHEADER header;
	HACMSTREAM converter = NULL;
	IAVIFile *file = NULL;
	IAVIStream *to = NULL;
	DWORD in, room = 0;
	HRESULT status = AVIERR_NOCOMPRESSOR;
	*out = NULL;
	if (!have || !have->nBlockAlign) {
		drop(have);
		return AVIERR_BADFORMAT;
	}
	if ((LONG)options->cbFormat == size && RtlEqualMemory(have, wanted, size)) {
		drop(have);
		*out = source;
		IAVIStream_AddRef(*out);
		return AVIERR_OK;
	}
	ZeroMemory(&header, sizeof header);
	in = max(have->nAvgBytesPerSec / have->nBlockAlign, 1) * have->nBlockAlign;
	if (acmStreamOpen(&converter, NULL, have, wanted, NULL, 0, 0, ACM_STREAMOPENF_NONREALTIME) || acmStreamSize(converter, in, &room, ACM_STREAMSIZEF_SOURCE))
		goto done;
	status = AVIERR_MEMORY;
	header.cbStruct = sizeof header;
	header.cbSrcLength = in;
	header.cbDstLength = room;
	if (!(header.pbSrc = grab(in)) || !(header.pbDst = grab(room)))
		goto done;
	made.dwSampleSize = made.dwScale = wanted->nBlockAlign ? wanted->nBlockAlign : 1;
	made.dwRate = wanted->nAvgBytesPerSec;
	made.dwStart = 0;
	if (FAILED(status = temporary_file(&file)) || FAILED(status = file->lpVtbl->CreateStream(file, &to, &made)) ||
		FAILED(status = to->lpVtbl->SetFormat(to, 0, wanted, options->cbFormat)))
		goto done;
	if (acmStreamPrepareHeader(converter, &header, 0)) {
		status = AVIERR_COMPRESSOR;
		goto done;
	}
	/* What the converter leaves of a piece goes in front of the next one. */
	for (DWORD kept = 0, flags = ACM_STREAMCONVERTF_START | ACM_STREAMCONVERTF_BLOCKALIGN; status == AVIERR_OK;
		flags = ACM_STREAMCONVERTF_BLOCKALIGN) {
		LONG bytes = 0, samples = 0;
		const BOOL last = position >= end;
		if (!last && FAILED(status = source->lpVtbl->Read(source, position, (in - kept) / have->nBlockAlign, header.pbSrc + kept, in - kept, &bytes, &samples)))
			break;
		position += samples;
		header.cbSrcLength = kept + bytes;
		header.cbSrcLengthUsed = header.cbDstLengthUsed = 0;
		if (acmStreamConvert(converter, &header, last || !samples ? ACM_STREAMCONVERTF_END : flags)) {
			status = AVIERR_COMPRESSOR;
			break;
		}
		if (header.cbDstLengthUsed)
			status = to->lpVtbl->Write(to, -1, header.cbDstLengthUsed / made.dwSampleSize, header.pbDst, header.cbDstLengthUsed / made.dwSampleSize *
				made.dwSampleSize, AVIIF_KEYFRAME, NULL, NULL);
		if (last || !samples)
			break;
		kept = header.cbSrcLength - header.cbSrcLengthUsed;
		if (kept == in && !header.cbDstLengthUsed)
			status = AVIERR_COMPRESSOR;
		MoveMemory(header.pbSrc, header.pbSrc + header.cbSrcLengthUsed, kept);
	}
	header.cbSrcLength = in;
	acmStreamUnprepareHeader(converter, &header, 0);
	if (status == AVIERR_OK) {
		*out = to;
		IAVIStream_AddRef(to);
	}
done:
	if (converter)
		acmStreamClose(converter, 0);
	drop(header.pbSrc);
	drop(header.pbDst);
	drop(have);
	AVIStreamRelease(to);
	AVIFileRelease(file);
	return status;
}

/* ---- Copying ---- */

typedef struct {
	IAVIStream *from, *to;
	AVISTREAMINFOW info;
	LONG next, end;
	BYTE *buffer;
	LONG room;
} track;

static HRESULT copy_one(track *self, LONG count)
{
	LONG bytes = 0, samples = 0;
	DWORD flags = AVIIF_KEYFRAME;
	HRESULT status = self->from->lpVtbl->Read(self->from, self->next, count, NULL, 0, &bytes, &samples);
	if (FAILED(status))
		return status;
	if (bytes > self->room) {
		BYTE *const grown = regrab(self->buffer, bytes);
		if (!grown)
			return AVIERR_MEMORY;
		self->buffer = grown;
		self->room = bytes;
	}
	if (bytes && FAILED(status = self->from->lpVtbl->Read(self->from, self->next, count, self->buffer, self->room, &bytes, &samples)))
		return status;
	if (samples <= 0)
		return AVIERR_FILEREAD;
	if (!self->info.dwSampleSize && self->from->lpVtbl->FindSample(self->from, self->next, FIND_PREV | FIND_KEY) != self->next)
		flags = 0;
	if (FAILED(status = self->to->lpVtbl->Write(self->to, self->next, samples, self->buffer, bytes, flags, NULL, NULL)))
		return status;
	self->next += samples;
	return AVIERR_OK;
}

static HRESULT open_track(track *self, IAVIFile *to, IAVIStream *from, AVICOMPRESSOPTIONS *options)
{
	LONG size = 0;
	void *format;
	HRESULT status;
	if (options)
		status = AVIMakeCompressedStream(&self->from, from, options, NULL);
	else
		status = AVIStreamAddRef(self->from = from) ? AVIERR_OK : AVIERR_BADPARAM;
	if (FAILED(status) || FAILED(status = self->from->lpVtbl->Info(self->from, &self->info, sizeof self->info)))
		return status;
	self->next = self->info.dwStart;
	self->end = self->next + self->info.dwLength;
	if (FAILED(status = to->lpVtbl->CreateStream(to, &self->to, &self->info)))
		return status;
	if (!(format = stream_format(self->from, self->next, &size)))
		return AVIERR_BADFORMAT;
	status = self->to->lpVtbl->SetFormat(self->to, 0, format, size);
	drop(format);
	size = 0;
	if (status == AVIERR_OK && self->from->lpVtbl->ReadData(self->from, ckidSTREAMHANDLERDATA, NULL, &size) == AVIERR_OK && size > 0) {
		if ((format = grab(size)) && self->from->lpVtbl->ReadData(self->from, ckidSTREAMHANDLERDATA, format, &size) == AVIERR_OK)
			self->to->lpVtbl->WriteData(self->to, ckidSTREAMHANDLERDATA, format, size);
		drop(format);
	}
	return status;
}

/* The track whose next sample is the earliest, sound being taken ahead of its pictures. */
static track *earliest(track *tracks, int count)
{
	track *best = NULL;
	LONGLONG first = 0;
	for (int index = 0; index < count; ++index) {
		track *const one = &tracks[index];
		LONGLONG time;
		if (one->next >= one->end)
			continue;
		time = (LONGLONG)one->next * one->info.dwScale * 1000 / one->info.dwRate;
		if (one->info.fccType == streamtypeAUDIO)
			time -= SOUND_AHEAD;
		if (!best || time < first) {
			best = one;
			first = time;
		}
	}
	return best;
}

HRESULT copy_streams(IAVIFile *to, int count, IAVIStream **from, AVICOMPRESSOPTIONS *const *options, AVISAVECALLBACK progress)
{
	const AVICOMPRESSOPTIONS *const first = options ? options[0] : NULL;
	const LONG every = first && (first->dwFlags & AVICOMPRESSF_INTERLEAVE) ? max((LONG)first->dwInterleaveEvery, 1) : 1;
	track *const tracks = grab(count * sizeof *tracks);
	LONGLONG total = 0, done = 0;
	HRESULT status = tracks ? AVIERR_OK : AVIERR_MEMORY;
	int said = -1;
	for (int index = 0; index < count && status == AVIERR_OK; ++index) {
		status = open_track(&tracks[index], to, from[index], options ? options[index] : NULL);
		total += tracks[index].info.dwLength;
	}
	while (status == AVIERR_OK) {
		track *const one = earliest(tracks, count);
		int now;
		if (!one)
			break;
		if (one->info.dwSampleSize) {
			/* As much sound as the frames of one turn last, half a second without any. */
			const LONG second = max(one->info.dwRate / one->info.dwScale, 1);
			const LONG before = one->next, left = one->end - one->next;
			const track *picture = NULL;
			for (int index = 0; index < count && !picture; ++index)
				if (tracks[index].info.fccType == streamtypeVIDEO)
					picture = &tracks[index];
			status = copy_one(one, at_most(left, picture ? max((LONG)((LONGLONG)second * every * picture->info.dwScale / picture->info.dwRate), 1) : max(second / 2, 1)));
			done += one->next - before;
		} else
			for (LONG turn = 0; turn < every && one->next < one->end && status == AVIERR_OK; ++turn, ++done)
				status = copy_one(one, 1);
		if (progress && status == AVIERR_OK && (now = total ? (int)(done * 100 / total) : 100) != said && progress(said = now))
			status = AVIERR_USERABORT;
	}
	if (status == AVIERR_OK && first && (first->dwFlags & AVICOMPRESSF_INTERLEAVE))
		to->lpVtbl->EndRecord(to);
	for (int index = 0; tracks && index < count; ++index) {
		AVIStreamRelease(tracks[index].from);
		AVIStreamRelease(tracks[index].to);
		drop(tracks[index].buffer);
	}
	drop(tracks);
	return status;
}

EXPORT HRESULT WINAPI AVISaveVW(LPCWSTR path, CLSID *handler, AVISAVECALLBACK progress, int count, PAVISTREAM *streams, LPAVICOMPRESSOPTIONS *options)
{
	IAVIFile *file;
	HRESULT status;
	if (!path || !streams || count <= 0)
		return AVIERR_BADPARAM;
	if (FAILED(status = AVIFileOpenW(&file, path, OF_CREATE | OF_WRITE, handler)))
		return status;
	status = copy_streams(file, count, streams, options, progress);
	IAVIFile_Release(file);
	return status;
}

EXPORT HRESULT WINAPI AVISaveVA(LPCSTR path, CLSID *handler, AVISAVECALLBACK progress, int count, PAVISTREAM *streams, LPAVICOMPRESSOPTIONS *options)
{
	WCHAR wide[MAX_PATH];
	if (!path || !MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH))
		return AVIERR_BADPARAM;
	return AVISaveVW(wide, handler, progress, count, streams, options);
}

/* A stream and its options follow each other for as many as there are. */
static HRESULT gather(int count, PAVISTREAM stream, LPAVICOMPRESSOPTIONS option, __builtin_va_list rest, PAVISTREAM **streams, LPAVICOMPRESSOPTIONS **options)
{
	*streams = count > 0 ? grab(count * (sizeof **streams + sizeof **options)) : NULL;
	if (!*streams)
		return count > 0 ? AVIERR_MEMORY : AVIERR_BADPARAM;
	*options = (LPAVICOMPRESSOPTIONS *)(*streams + count);
	for (int index = 0; index < count; ++index) {
		(*streams)[index] = index ? __builtin_va_arg(rest, PAVISTREAM) : stream;
		(*options)[index] = index ? __builtin_va_arg(rest, LPAVICOMPRESSOPTIONS) : option;
	}
	return AVIERR_OK;
}

EXPORT HRESULT CDECL AVISaveW(LPCWSTR path, CLSID *handler, AVISAVECALLBACK progress, int count, PAVISTREAM stream, LPAVICOMPRESSOPTIONS option, ...)
{
	__builtin_va_list rest;
	PAVISTREAM *streams;
	LPAVICOMPRESSOPTIONS *options;
	HRESULT status;
	__builtin_va_start(rest, option);
	if ((status = gather(count, stream, option, rest, &streams, &options)) == AVIERR_OK)
		status = AVISaveVW(path, handler, progress, count, streams, options);
	__builtin_va_end(rest);
	drop(streams);
	return status;
}

EXPORT HRESULT CDECL AVISaveA(LPCSTR path, CLSID *handler, AVISAVECALLBACK progress, int count, PAVISTREAM stream, LPAVICOMPRESSOPTIONS option, ...)
{
	__builtin_va_list rest;
	PAVISTREAM *streams;
	LPAVICOMPRESSOPTIONS *options;
	HRESULT status;
	__builtin_va_start(rest, option);
	if ((status = gather(count, stream, option, rest, &streams, &options)) == AVIERR_OK)
		status = AVISaveVA(path, handler, progress, count, streams, options);
	__builtin_va_end(rest);
	drop(streams);
	return status;
}

/* ---- The choice of a compressor for each stream ---- */

enum { STREAMS = 100, CHOOSE, INTERLEAVE, EVERY, FORMAT };

typedef struct {
	int count;
	UINT flags;
	PAVISTREAM *streams;
	LPAVICOMPRESSOPTIONS *options;
} choice;

static void describe(HWND dialog, const choice *self)
{
	const int index = (int)SendDlgItemMessageW(dialog, STREAMS, CB_GETCURSEL, 0, 0);
	AVISTREAMINFOW info;
	WCHAR text[256] = L"";
	if (index < 0 || FAILED(AVIStreamInfoW(self->streams[index], &info, sizeof info)))
		return;
	if (info.fccType == streamtypeVIDEO) {
		const DWORD handler = self->options[index]->fccHandler;
		const HIC codec = handler && handler != comptypeDIB ? ICOpen(ICTYPE_VIDEO, handler, ICMODE_QUERY) : NULL;
		ICINFO about;
		wsprintfW(text, L"%d x %d\n", info.rcFrame.right - info.rcFrame.left, info.rcFrame.bottom - info.rcFrame.top);
		about.dwSize = sizeof about;
		if (codec && ICGetInfo(codec, &about, sizeof about))
			lstrcatW(text, about.szDescription);
		else
			lstrcatW(text, L"Full Frames (Uncompressed)");
		if (codec)
			ICClose(codec);
	} else if (info.fccType == streamtypeAUDIO) {
		LONG size;
		WAVEFORMATEX *const own = self->options[index]->lpFormat ? NULL : stream_format(self->streams[index], info.dwStart, &size);
		const WAVEFORMATEX *const format = own ? own : self->options[index]->lpFormat;
		if (format)
			wsprintfW(text, L"%d Hz, %d bit, %d channels\n%d bytes per second", format->nSamplesPerSec, format->wBitsPerSample, format->nChannels,
				format->nAvgBytesPerSec);
		drop(own);
	}
	EnableWindow(GetDlgItem(dialog, CHOOSE), info.fccType == streamtypeVIDEO || info.fccType == streamtypeAUDIO);
	SetDlgItemTextW(dialog, FORMAT, text);
}

static void choose_picture(HWND dialog, const choice *self, int index)
{
	AVICOMPRESSOPTIONS *const options = self->options[index];
	LONG size;
	void *const format = stream_format(self->streams[index], AVIStreamStart(self->streams[index]), &size);
	COMPVARS chosen;
	ZeroMemory(&chosen, sizeof chosen);
	chosen.cbSize = sizeof chosen;
	chosen.dwFlags = ICMF_COMPVARS_VALID;
	chosen.fccHandler = options->fccHandler;
	chosen.lQ = options->dwQuality;
	chosen.lKey = options->dwFlags & AVICOMPRESSF_KEYFRAMES ? options->dwKeyFrameEvery : 0;
	chosen.lDataRate = options->dwFlags & AVICOMPRESSF_DATARATE ? options->dwBytesPerSecond / 1024 : 0;
	if (ICCompressorChoose(dialog, self->flags & (ICMF_CHOOSE_KEYFRAME | ICMF_CHOOSE_DATARATE | ICMF_CHOOSE_PREVIEW), format, self->streams[index], &chosen, NULL)) {
		options->fccHandler = chosen.fccHandler;
		options->dwQuality = chosen.lQ;
		options->dwKeyFrameEvery = chosen.lKey;
		options->dwBytesPerSecond = chosen.lDataRate * 1024;
		options->dwFlags = (options->dwFlags & ~(DWORD)(AVICOMPRESSF_KEYFRAMES | AVICOMPRESSF_DATARATE)) | AVICOMPRESSF_VALID |
			(chosen.lKey ? AVICOMPRESSF_KEYFRAMES : 0) | (chosen.lDataRate ? AVICOMPRESSF_DATARATE : 0);
		if (chosen.hic && (size = ICGetStateSize(chosen.hic)) > 0) {
			drop(options->lpParms);
			if ((options->lpParms = grab(size)))
				ICGetState(chosen.hic, options->lpParms, size);
			options->cbParms = options->lpParms ? size : 0;
		}
		ICCompressorFree(&chosen);
	}
	drop(format);
}

static void choose_sound(HWND dialog, const choice *self, int index)
{
	AVICOMPRESSOPTIONS *const options = self->options[index];
	ACMFORMATCHOOSEW ask;
	DWORD most = 0;
	LONG size = 0;
	WAVEFORMATEX *const have = stream_format(self->streams[index], AVIStreamStart(self->streams[index]), &size);
	WAVEFORMATEX *format;
	if (acmMetrics(NULL, ACM_METRIC_MAX_SIZE_FORMAT, &most) || most < sizeof *format)
		most = 1024;
	if (!have || !(format = grab(max(most, max(options->cbFormat, (DWORD)size))))) {
		drop(have);
		return;
	}
	if (options->lpFormat)
		CopyMemory(format, options->lpFormat, options->cbFormat);
	else
		CopyMemory(format, have, size);
	ZeroMemory(&ask, sizeof ask);
	ask.cbStruct = sizeof ask;
	ask.fdwStyle = ACMFORMATCHOOSE_STYLEF_INITTOWFXSTRUCT;
	ask.hwndOwner = dialog;
	ask.pwfx = format;
	ask.cbwfx = most;
	ask.fdwEnum = ACM_FORMATENUMF_CONVERT;
	ask.pwfxEnum = have;
	if (!acmFormatChooseW(&ask)) {
		drop(options->lpFormat);
		options->lpFormat = format;
		options->cbFormat = format->wFormatTag == WAVE_FORMAT_PCM ? sizeof(PCMWAVEFORMAT) : sizeof *format + format->cbSize;
		options->dwFlags |= AVICOMPRESSF_VALID;
	} else
		drop(format);
	drop(have);
}

static INT_PTR CALLBACK choose_message(HWND dialog, UINT message, WPARAM wide, LPARAM number)
{
	choice *const self = message == WM_INITDIALOG ? (choice *)number : (choice *)GetWindowLongPtrW(dialog, DWLP_USER);
	AVISTREAMINFOW info;
	int index;
	switch (message) {
	case WM_INITDIALOG:
		SetWindowLongPtrW(dialog, DWLP_USER, number);
		for (index = 0; index < self->count; ++index) {
			WCHAR name[96];
			if (FAILED(AVIStreamInfoW(self->streams[index], &info, sizeof info)))
				*info.szName = info.fccType = 0;
			if (*info.szName)
				lstrcpynW(name, info.szName, ARRAYSIZE(name));
			else
				wsprintfW(name, L"%s %d", info.fccType == streamtypeVIDEO ? L"Video" : info.fccType == streamtypeAUDIO ? L"Audio" : L"Stream", index + 1);
			SendDlgItemMessageW(dialog, STREAMS, CB_ADDSTRING, 0, (LPARAM)name);
		}
		SendDlgItemMessageW(dialog, STREAMS, CB_SETCURSEL, 0, 0);
		CheckDlgButton(dialog, INTERLEAVE, self->options[0]->dwFlags & AVICOMPRESSF_INTERLEAVE ? BST_CHECKED : BST_UNCHECKED);
		SetDlgItemInt(dialog, EVERY, self->options[0]->dwInterleaveEvery, FALSE);
		EnableWindow(GetDlgItem(dialog, EVERY), IsDlgButtonChecked(dialog, INTERLEAVE));
		describe(dialog, self);
		return TRUE;
	case WM_COMMAND:
		index = (int)SendDlgItemMessageW(dialog, STREAMS, CB_GETCURSEL, 0, 0);
		switch (LOWORD(wide)) {
		case STREAMS:
			if (HIWORD(wide) == CBN_SELCHANGE)
				describe(dialog, self);
			return TRUE;
		case CHOOSE:
			if (index >= 0 && SUCCEEDED(AVIStreamInfoW(self->streams[index], &info, sizeof info))) {
				if (info.fccType == streamtypeVIDEO)
					choose_picture(dialog, self, index);
				else if (info.fccType == streamtypeAUDIO)
					choose_sound(dialog, self, index);
				describe(dialog, self);
			}
			return TRUE;
		case INTERLEAVE:
			EnableWindow(GetDlgItem(dialog, EVERY), IsDlgButtonChecked(dialog, INTERLEAVE));
			return TRUE;
		case IDOK:
			self->options[0]->dwInterleaveEvery = GetDlgItemInt(dialog, EVERY, NULL, FALSE);
			if (IsDlgButtonChecked(dialog, INTERLEAVE))
				self->options[0]->dwFlags |= AVICOMPRESSF_INTERLEAVE;
			else
				self->options[0]->dwFlags &= ~(DWORD)AVICOMPRESSF_INTERLEAVE;
			/* fall through */
		case IDCANCEL:
			EndDialog(dialog, LOWORD(wide) == IDOK);
			return TRUE;
		}
	}
	return FALSE;
}

/* A dialog's template, written item after item. */
typedef struct {
	WORD *at;
	DLGTEMPLATE *head;
} form;

static WORD *words(WORD *at, const WCHAR *text)
{
	do
		*at++ = *text;
	while (*text++);
	return at;
}

static void item(form *to, WORD class, const WCHAR *text, WORD id, DWORD style, short x, short y, short width, short height)
{
	DLGITEMTEMPLATE *const made = (DLGITEMTEMPLATE *)(((ULONG_PTR)to->at + 3) & ~(ULONG_PTR)3);
	made->style = WS_CHILD | WS_VISIBLE | style;
	made->dwExtendedStyle = 0;
	made->x = x;
	made->y = y;
	made->cx = width;
	made->cy = height;
	made->id = id;
	to->at = (WORD *)(made + 1);
	*to->at++ = 0xFFFF;
	*to->at++ = class;
	to->at = words(to->at, text);
	*to->at++ = 0;
	++to->head->cdit;
}

EXPORT INT_PTR WINAPI AVISaveOptions(HWND owner, UINT flags, int count, PAVISTREAM *streams, LPAVICOMPRESSOPTIONS *options)
{
	enum { button = 0x80, edit, label, list = 0x85 };
	choice self = {count, flags, streams, options};
	form dialog;
	INT_PTR answer;
	void *room;
	if (count <= 0 || !streams || !options || !(room = grab(2048)))
		return FALSE;
	dialog.head = room;
	dialog.head->style = DS_MODALFRAME | DS_SETFONT | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU;
	dialog.head->cx = 240;
	dialog.head->cy = 98;
	dialog.at = (WORD *)(dialog.head + 1);
	*dialog.at++ = 0;
	*dialog.at++ = 0;
	dialog.at = words(dialog.at, L"Video Compression");
	*dialog.at++ = 8;
	dialog.at = words(dialog.at, L"MS Shell Dlg");
	item(&dialog, label, L"Choose a &stream:", 0xFFFF, 0, 7, 7, 160, 9);
	item(&dialog, list, L"", STREAMS, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 7, 18, 160, 80);
	item(&dialog, button, L"&Options...", CHOOSE, WS_TABSTOP, 180, 17, 53, 14);
	item(&dialog, button, L"&Interleave audio every", INTERLEAVE, BS_AUTOCHECKBOX | WS_TABSTOP, 7, 38, 92, 11);
	item(&dialog, edit, L"", EVERY, ES_NUMBER | WS_BORDER | WS_TABSTOP, 102, 37, 30, 12);
	item(&dialog, label, L"frames", 0xFFFF, 0, 137, 39, 40, 9);
	item(&dialog, label, L"", FORMAT, SS_NOPREFIX, 7, 58, 160, 32);
	item(&dialog, button, L"OK", IDOK, BS_DEFPUSHBUTTON | WS_TABSTOP, 180, 60, 53, 14);
	item(&dialog, button, L"Cancel", IDCANCEL, WS_TABSTOP, 180, 78, 53, 14);
	answer = DialogBoxIndirectParamW(GetModuleHandleW(NULL), dialog.head, owner, choose_message, (LPARAM)&self);
	drop(room);
	return answer == TRUE;
}

EXPORT HRESULT WINAPI AVISaveOptionsFree(int count, LPAVICOMPRESSOPTIONS *options)
{
	if (count < 0 || (count && !options))
		return AVIERR_BADPARAM;
	for (int index = 0; index < count; ++index) {
		if (!options[index])
			continue;
		drop(options[index]->lpFormat);
		drop(options[index]->lpParms);
		options[index]->lpFormat = options[index]->lpParms = NULL;
		options[index]->cbFormat = options[index]->cbParms = 0;
		options[index]->dwFlags &= ~(DWORD)AVICOMPRESSF_VALID;
	}
	return AVIERR_OK;
}

/* ---- The filter of a file dialog ---- */

static const WCHAR filter[] = L"All multimedia files\0*.avi;*.wav\0AVI Files (*.avi)\0*.avi\0Waveform Audio (*.wav)\0*.wav\0All files (*.*)\0*.*\0";

EXPORT HRESULT WINAPI AVIBuildFilterW(LPWSTR text, LONG size, WINBOOL saving)
{
	/* A file is saved as one kind. */
	const LONG skipped = saving ? lstrlenW(filter) + 1 + lstrlenW(filter + lstrlenW(filter) + 1) + 1 : 0;
	const LONG length = ARRAYSIZE(filter) - skipped;
	if (!text || size < 2)
		return AVIERR_BADPARAM;
	if (size < length) {
		text[0] = text[1] = 0;
		return AVIERR_BUFFERTOOSMALL;
	}
	CopyMemory(text, filter + skipped, length * sizeof *text);
	return AVIERR_OK;
}

EXPORT HRESULT WINAPI AVIBuildFilterA(LPSTR text, LONG size, WINBOOL saving)
{
	WCHAR wide[ARRAYSIZE(filter)];
	HRESULT status;
	if (!text || size < 2)
		return AVIERR_BADPARAM;
	if (SUCCEEDED(status = AVIBuildFilterW(wide, at_most(size, ARRAYSIZE(wide)), saving))) {
		LONG index = 0;
		do
			text[index] = (char)wide[index];
		while (wide[index++] || wide[index]);
		text[index] = 0;
	} else
		text[0] = text[1] = 0;
	return status;
}

#undef AVISave
#undef AVISaveV
#undef AVIBuildFilter
EXPORT HRESULT WINAPI AVISaveV(LPCSTR path, CLSID *handler, AVISAVECALLBACK progress, int count, PAVISTREAM *streams, LPAVICOMPRESSOPTIONS *options)
{
	return AVISaveVA(path, handler, progress, count, streams, options);
}
EXPORT HRESULT WINAPI AVIBuildFilter(LPSTR text, LONG size, WINBOOL saving) { return AVIBuildFilterA(text, size, saving); }
EXPORT HRESULT CDECL AVISave(LPCSTR path, CLSID *handler, AVISAVECALLBACK progress, int count, PAVISTREAM stream, LPAVICOMPRESSOPTIONS option, ...)
{
	__builtin_va_list rest;
	PAVISTREAM *streams;
	LPAVICOMPRESSOPTIONS *options;
	HRESULT status;
	__builtin_va_start(rest, option);
	if ((status = gather(count, stream, option, rest, &streams, &options)) == AVIERR_OK)
		status = AVISaveVA(path, handler, progress, count, streams, options);
	__builtin_va_end(rest);
	drop(streams);
	return status;
}
