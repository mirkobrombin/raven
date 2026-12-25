/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the DirectX redistributables installed by version: XAudio2 2.0 to 2.7 through COM, with the methods and structures each had, their
 * effects, XAPOFX and X3DAudio, and the shader compilers, whose reflection tells no minimum precision. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <mmreg.h>
#include <d3dcommon.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)
/* A method by its place, its argument types and its arguments. */
#define METHOD(object, place, result, types, ...) ((result (WINAPI *) types)(*(void ***)(object))[place])(object, ##__VA_ARGS__)

static int checks;
static volatile LONG passes, started, stopped, loops;
static HANDLE ended;

/* ---- XAudio2 ---- */

enum { DEVICE_COUNT = 3, DEVICE_DETAILS, INITIALIZE, SOURCE = 8, SUBMIX, MASTERING, PERFORMANCE = 14 };

typedef struct {
	const WCHAR *clsid, *meter, *reverb;
	UINT version;
} audio;

typedef struct {
	WCHAR id[256], name[256];
	UINT role;
	WAVEFORMATEXTENSIBLE format;
} device_details;

typedef struct {
	UINT flags, channels, rate, guard;
} voice_details;

/* XAudio2 packs its structures. */
#pragma pack(push, 1)
typedef struct {
	UINT32 flags, bytes;
	const BYTE *data;
	UINT32 play_begin, play_length, loop_begin, loop_length, loop_count;
	void *context;
} buffer;

typedef struct {
	void *context;
	UINT32 queued;
	UINT64 played;
} state;
#pragma pack(pop)

static void WINAPI pass_counted(void *self, UINT32 bytes) { InterlockedIncrement(&passes); }
static void WINAPI pass_plain(void *self) { InterlockedIncrement(&passes); }
static void WINAPI pass_end(void *self) {}
static void WINAPI stream_end(void *self) { SetEvent(ended); }
static void WINAPI buffer_start(void *self, void *context) { InterlockedIncrement(&started); }
static void WINAPI buffer_end(void *self, void *context) { InterlockedIncrement(&stopped); }
static void WINAPI loop_end(void *self, void *context) { InterlockedIncrement(&loops); }
static void WINAPI voice_error(void *self, void *context, HRESULT error) {}
static void *counted_table[] = {pass_counted, pass_end, stream_end, buffer_start, buffer_end, loop_end, voice_error};
static void *plain_table[] = {pass_plain, pass_end, stream_end, buffer_start, buffer_end, loop_end, voice_error};

static HRESULT create(const WCHAR *text, REFIID iid, void **out)
{
	CLSID clsid;
	CLSIDFromString(text, &clsid);
	return CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, iid, out);
}

static float samples[480 * 2];
