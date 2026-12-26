/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what quartz.dll exports. */
#include "classes.h"

HRESULT make_mapper(IUnknown *outer, REFIID iid, void **out);

/* ---- classes ---- */

static HRESULT new_graph(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_graph(outer, iid, out); }
static HRESULT new_reader(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_reader(outer, iid, out); }
static HRESULT new_splitter(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return make_splitter(identity, outer, iid, out); }
static HRESULT new_sound(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_sound_renderer(outer, iid, out); }
static HRESULT new_video(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return make_video_renderer(identity, outer, iid, out); }
static HRESULT new_clock(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_system_clock(outer, iid, out); }
static HRESULT new_mapper(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_mapper(outer, iid, out); }
static HRESULT new_sounds(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_sounds(outer, iid, out); }
static HRESULT new_pictures(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_pictures(outer, iid, out); }
static HRESULT new_colours(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_colours(outer, iid, out); }
static HRESULT new_passer(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_passer(outer, iid, out); }
static HRESULT new_allocator(REFCLSID identity, IUnknown *outer, REFIID iid, void **out) { return (void)identity, make_joined_allocator(outer, iid, out); }

static const class_entry classes[] = {
	{&CLSID_FilterGraph, new_graph, JOINS}, {&CLSID_FilterGraphNoThread, new_graph, JOINS}, {&CLSID_AsyncReader, new_reader, JOINS},
	{&CLSID_AviSplitter, new_splitter, JOINS}, {&CLSID_MPEG1Splitter, new_splitter, JOINS}, {&CLSID_DSoundRender, new_sound, JOINS},
	{&CLSID_AudioRender, new_sound, JOINS}, {&CLSID_VideoRenderer, new_video, JOINS}, {&CLSID_VideoRendererDefault, new_video, JOINS},
	{&CLSID_VideoMixingRenderer, new_video, JOINS}, {&CLSID_VideoMixingRenderer9, new_video, JOINS}, {&CLSID_SystemClock, new_clock, JOINS},
	{&CLSID_MemoryAllocator, new_allocator, JOINS}, {&CLSID_FilterMapper2, new_mapper, JOINS},
	{&CLSID_FilterMapper, new_mapper, JOINS}, {&CLSID_SeekingPassThru, new_passer, JOINS}, {&CLSID_ACMWrapper, new_sounds, JOINS},
	{&CLSID_AVIDec, new_pictures, JOINS}, {&CLSID_Colour, new_colours, JOINS}
};

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID identity, REFIID iid, void **out) { return give_class(classes, ARRAYSIZE(classes), identity, iid, out); }
EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }
/* The runtime registers the classes itself. */
EXPORT HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
EXPORT HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}

/* ---- errors ---- */

static const struct {
	HRESULT code;
	const char *text;
} errors[] = {
	{VFW_E_INVALIDMEDIATYPE, "An invalid media type was specified."},
	{VFW_E_INVALIDSUBTYPE, "An invalid media subtype was specified."},
	{VFW_E_NEED_OWNER, "This object can only be created as an aggregated object."},
	{VFW_E_ENUM_OUT_OF_SYNC, "The state of the enumerated object has changed, so the enumerator is out of date."},
	{VFW_E_ALREADY_CONNECTED, "At least one of the pins is already connected."},
	{VFW_E_FILTER_ACTIVE, "The filter is active, so this cannot be done."},
	{VFW_E_NO_TYPES, "One of the pins supports no media types."},
	{VFW_E_NO_ACCEPTABLE_TYPES, "The pins have no media type in common."},
	{VFW_E_INVALID_DIRECTION, "Two pins of the same direction cannot be connected."},
	{VFW_E_NOT_CONNECTED, "The pins are not connected."},
	{VFW_E_NO_ALLOCATOR, "No sample buffer allocator is available."},
	{VFW_E_RUNTIME_ERROR, "A run-time error occurred."},
	{VFW_E_BUFFER_NOTSET, "No buffer space has been set."},
	{VFW_E_BUFFER_OVERFLOW, "The buffer is not big enough."},
	{VFW_E_BADALIGN, "An invalid alignment was specified."},
	{VFW_E_ALREADY_COMMITTED, "The allocator was not committed."},
	{VFW_E_BUFFERS_OUTSTANDING, "One or more buffers are still active."},
	{VFW_E_NOT_COMMITTED, "No sample can be allocated while the allocator is not active."},
	{VFW_E_SIZENOTSET, "No sample can be allocated because no size has been set."},
	{VFW_E_NO_CLOCK, "No clock was found to synchronize with."},
	{VFW_E_NO_SINK, "No sample sink was found to notify."},
	{VFW_E_NO_INTERFACE, "No interface was found for this pin."},
	{VFW_E_NOT_FOUND, "An object or name was not found."},
	{VFW_E_CANNOT_CONNECT, "No combination of intermediate filters could be found to make the connection."},
	{VFW_E_CANNOT_RENDER, "No combination of filters could be found to render the stream."},
	{VFW_E_CHANGING_FORMAT, "The format cannot be changed now."},
	{VFW_E_NO_COLOR_KEY_SET, "No color key has been set."},
	{VFW_E_NO_DISPLAY_PALETTE, "The display does not use a palette."},
	{VFW_E_STATE_CHANGED, "The state of the filter changed while this was waited for."},
	{VFW_E_NOT_STOPPED, "The filter is not stopped, so this cannot be done."},
	{VFW_E_NOT_PAUSED, "The filter is not paused, so this cannot be done."},
	{VFW_E_NOT_RUNNING, "The filter is not running, so this cannot be done."},
	{VFW_E_WRONG_STATE, "The filter is in the wrong state for this."},
	{VFW_E_START_TIME_AFTER_END, "The sample's start time is after its end time."},
	{VFW_E_INVALID_RECT, "The rectangle given is not valid."},
	{VFW_E_TYPE_NOT_ACCEPTED, "The pin does not accept this media type."},
	{VFW_E_CIRCULAR_GRAPH, "The filter graph is circular."},
	{VFW_E_NOT_ALLOWED_TO_SAVE, "Updates are not saved in this state."},
	{VFW_E_TIME_ALREADY_PASSED, "The time has already passed."},
	{VFW_E_ALREADY_CANCELLED, "This was already cancelled."},
	{VFW_E_CORRUPT_GRAPH_FILE, "The file is corrupt or not a filter graph file."},
	{VFW_E_ADVISE_ALREADY_SET, "The advise link is already set."},
	{VFW_E_NO_MODEX_AVAILABLE, "No full screen modes are available."},
	{VFW_E_NO_ADVISE_SET, "This advise link cannot be removed because it was not set."},
	{VFW_E_NO_FULLSCREEN, "No full screen mode is active."},
	{VFW_E_IN_FULLSCREEN_MODE, "This cannot be done in full screen mode."},
	{VFW_E_UNKNOWN_FILE_TYPE, "The media type of this file is not recognized."},
	{VFW_E_CANNOT_LOAD_SOURCE_FILTER, "The source filter for this file could not be loaded."},
	{VFW_E_FILE_TOO_SHORT, "The file is incomplete."},
	{VFW_E_INVALID_FILE_VERSION, "The version number of the file is not valid."},
	{VFW_E_INVALID_CLSID, "The class identifier of the file is not valid."},
	{VFW_E_INVALID_FILE_FORMAT, "The file format is not valid."},
	{VFW_E_SAMPLE_TIME_NOT_SET, "The sample has no time."},
	{VFW_E_NO_TIME_FORMAT, "No time format has been set."},
	{VFW_E_NO_TIME_FORMAT_SET, "No time format is set on this object."},
	{VFW_E_NO_AUDIO_HARDWARE, "The audio stream cannot be played because no audio hardware is available."},
	{VFW_E_NO_DECOMPRESSOR, "The video cannot be played because no suitable decompressor was found."},
	{VFW_E_UNSUPPORTED_STREAM, "The file has a stream of an unsupported kind."},
	{VFW_E_UNSUPPORTED_AUDIO, "The sound is in an unsupported format."},
	{VFW_E_UNSUPPORTED_VIDEO, "The video is in an unsupported format."},
	{VFW_S_NO_MORE_ITEMS, "The end of the list has been reached."},
	{VFW_S_DUPLICATE_NAME, "A filter with this name exists, so it was given another one."},
	{VFW_S_STATE_INTERMEDIATE, "The change of state is not complete."},
	{VFW_S_PARTIAL_RENDER, "Some of the streams are in an unsupported format."},
	{VFW_S_AUDIO_NOT_RENDERED, "The sound cannot be played because no audio hardware is available."},
	{VFW_S_CANT_CUE, "The filter has no data to show while it is paused."}
};

EXPORT DWORD WINAPI AMGetErrorTextA(HRESULT code, CHAR *out, DWORD size)
{
	ULONG index;
	DWORD length;
	if (!out)
		return 0;
	for (index = 0; index < ARRAYSIZE(errors); ++index)
		if (errors[index].code == code) {
			length = lstrlenA(errors[index].text);
			return length < size ? (lstrcpyA(out, errors[index].text), length) : 0;
		}
	return FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, out, size, NULL);
}

EXPORT DWORD WINAPI AMGetErrorTextW(HRESULT code, WCHAR *out, DWORD size)
{
	CHAR text[MAX_ERROR_TEXT_LEN];
	const DWORD length = out ? AMGetErrorTextA(code, text, ARRAYSIZE(text)) : 0;
	return length && length < size ? (DWORD)MultiByteToWideChar(CP_ACP, 0, text, -1, out, size) - 1 : 0;
}

/* ---- volume ---- */

/* Hundredths of a decibel for each part of 65536, as filters that mix sound count, and back. */
EXPORT LONG WINAPI AmpFactorToDB(DWORD factor)
{
	/* The logarithm to the base 2, bit by bit; 602.06 hundredths of a decibel are one doubling. */
	ULONGLONG value = (ULONGLONG)factor << 15;
	LONG whole = 0, fraction = 0, bit;
	if (!factor)
		return -10000;
	for (; value >= 1ull << 32; value >>= 1)
		++whole;
	for (; value < 1ull << 31; value <<= 1)
		--whole;
	for (bit = 1 << 15; bit; bit >>= 1) {
		value = value * value >> 31;
		if (value >= 1ull << 32) {
			value >>= 1;
			fraction += bit;
		}
	}
	return max((LONG)(((LONGLONG)whole * 65536 + fraction) * 60206 / 6553600), -10000);
}

EXPORT DWORD WINAPI DBToAmpFactor(LONG decibels)
{
	/* Halved for each 602.06, and the rest by steps of a hundredth: 10^(-1/2000) of 2^32. */
	ULONGLONG value = 1ull << 32;
	LONG index;
	if (decibels <= -10000)
		return 0;
	if (decibels > 0)
		return ~0u;
	for (index = 0; index > decibels; --index)
		value = value * 4290025378ull >> 32;
	return (DWORD)(value >> 16);
}
